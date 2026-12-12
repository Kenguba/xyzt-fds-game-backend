#include "ActionLedger.h"

#include "Crc32c.h"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <limits>
#include <new>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zstd.h>

namespace xyzt {
namespace core {

namespace {

constexpr uint32_t kMaxBatchRawBytes = 64U * 1024U * 1024U;   // 64 MiB safety cap
constexpr uint32_t kMaxBatchCompBytes = 64U * 1024U * 1024U;  // 64 MiB safety cap
// Minimum encoded bytes per row in columnar layout:
// delta_tick(>=1) + op_id_delta(>=1) + local_actor_idx(2) + action_type(2) + flags(1) + params_len(>=1) = 8 B
constexpr uint64_t kMinEncodedBytesPerRow = 8ULL;
constexpr uint64_t kMaxEncodedOverheadPerRow = 43ULL;         // conservative upper bound incl. 8B new actor
constexpr uint64_t kMaxSingleRecordParamsBytes = kMaxBatchRawBytes - 64U;

inline void SetErr(std::string* err, const std::string& msg) {
    if (err != nullptr) {
        *err = msg;
    }
}

inline std::string ErrnoMsg(const std::string& prefix, int errnum) {
    return prefix + ": " + std::strerror(errnum);
}

template <typename T>
inline T ToLittleEndian(T v) noexcept {
    if constexpr (std::endian::native == std::endian::big) {
        return std::byteswap(v);
    } else {
        return v;
    }
}

inline void WriteU16LE(uint8_t* dst, uint16_t v) noexcept {
    const uint16_t le = ToLittleEndian(v);
    std::memcpy(dst, &le, sizeof(le));
}

inline void WriteU32LE(uint8_t* dst, uint32_t v) noexcept {
    const uint32_t le = ToLittleEndian(v);
    std::memcpy(dst, &le, sizeof(le));
}

inline void WriteU64LE(uint8_t* dst, uint64_t v) noexcept {
    const uint64_t le = ToLittleEndian(v);
    std::memcpy(dst, &le, sizeof(le));
}

inline uint16_t ReadU16LE(const uint8_t* src) noexcept {
    uint16_t le = 0;
    std::memcpy(&le, src, sizeof(le));
    return ToLittleEndian(le);
}

inline uint32_t ReadU32LE(const uint8_t* src) noexcept {
    uint32_t le = 0;
    std::memcpy(&le, src, sizeof(le));
    return ToLittleEndian(le);
}

inline uint64_t ReadU64LE(const uint8_t* src) noexcept {
    uint64_t le = 0;
    std::memcpy(&le, src, sizeof(le));
    return ToLittleEndian(le);
}

// Strict ISO-8601 "YYYY-MM-DD" validation with exact Gregorian calendar bounds and
// Howard Hinnant's civil-to-days conversion for cross-volume day_index consistency.
bool IsLeapYear(int y) noexcept {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

int DaysInMonth(int y, int m) noexcept {
    static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && IsLeapYear(y)) {
        return 29;
    }
    return kDays[m - 1];
}

int64_t DaysFromCivil(int y, unsigned m, unsigned d) noexcept {
    y -= (m <= 2U) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153U * (m + (m > 2U ? -3U : 9U)) + 2U) / 5U + d - 1U;
    const unsigned doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    return static_cast<int64_t>(era) * 146097LL + static_cast<int64_t>(doe) - 719468LL;
}

bool ParseDateTag(const std::string& tag, int64_t& out_civil_days) noexcept {
    if (tag.size() != 10U || tag[4] != '-' || tag[7] != '-') {
        return false;
    }
    auto is_digit = [](char c) noexcept { return c >= '0' && c <= '9'; };
    for (size_t i = 0; i < 10U; ++i) {
        if (i == 4U || i == 7U) continue;
        if (!is_digit(tag[i])) return false;
    }
    const int year = (tag[0] - '0') * 1000 + (tag[1] - '0') * 100 +
                     (tag[2] - '0') * 10 + (tag[3] - '0');
    const int month = (tag[5] - '0') * 10 + (tag[6] - '0');
    const int day = (tag[8] - '0') * 10 + (tag[9] - '0');
    if (year < 1970 || year > 9999 || month < 1 || month > 12) {
        return false;
    }
    if (day < 1 || day > DaysInMonth(year, month)) {
        return false;
    }
    out_civil_days = DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    return true;
}

void SerializeVolumeHeader(const LedgerVolumeHeader& h, uint8_t out[kLedgerVolumeHeaderSize]) noexcept {
    std::memcpy(out + 0, h.magic, 4);
    WriteU16LE(out + 4, h.version);
    WriteU16LE(out + 6, h.flags);
    WriteU16LE(out + 8, h.day_index);
    WriteU16LE(out + 10, h.epoch_id);
    WriteU32LE(out + 12, h.formula_version);
    WriteU64LE(out + 16, h.start_tick);
    WriteU32LE(out + 24, h.reserved);
    const uint32_t crc = Crc32c(out, 28);
    WriteU32LE(out + 28, crc);
}

bool DeserializeVolumeHeader(const uint8_t in[kLedgerVolumeHeaderSize],
                             LedgerVolumeHeader& out,
                             std::string* err) {
    if (std::memcmp(in, "XLGR", 4) != 0) {
        SetErr(err, "invalid LedgerVolumeHeader magic");
        return false;
    }
    const uint32_t stored_crc = ReadU32LE(in + 28);
    const uint32_t calc_crc = Crc32c(in, 28);
    if (stored_crc != calc_crc) {
        SetErr(err, "LedgerVolumeHeader CRC-32C mismatch");
        return false;
    }
    std::memcpy(out.magic, in, 4);
    out.version = ReadU16LE(in + 4);
    out.flags = ReadU16LE(in + 6);
    out.day_index = ReadU16LE(in + 8);
    out.epoch_id = ReadU16LE(in + 10);
    out.formula_version = ReadU32LE(in + 12);
    out.start_tick = ReadU64LE(in + 16);
    out.reserved = ReadU32LE(in + 24);
    out.header_crc32 = stored_crc;
    if (out.version != kLedgerFormatVersion) {
        SetErr(err, "unsupported LedgerVolumeHeader version");
        return false;
    }
    if (out.flags != 0U) {
        SetErr(err, "non-zero LedgerVolumeHeader flags not supported in v1");
        return false;
    }
    if (out.reserved != 0U) {
        SetErr(err, "non-zero LedgerVolumeHeader reserved field not supported in v1");
        return false;
    }
    return true;
}

void SerializeBatchHeader(const LedgerBatchHeader& h,
                          const uint8_t* comp_payload,
                          uint8_t out[kLedgerBatchHeaderSize]) noexcept {
    WriteU16LE(out + 0, h.magic_flags);
    out[2] = h.codec;
    out[3] = h.dict_id;
    WriteU32LE(out + 4, h.row_count);
    WriteU64LE(out + 8, h.first_tick);
    WriteU32LE(out + 16, h.raw_len);
    WriteU32LE(out + 20, h.comp_len);
    uint32_t crc = Crc32cInit();
    crc = Crc32cUpdate(crc, out, 24);
    crc = Crc32cUpdate(crc, comp_payload, h.comp_len);
    const uint32_t final_crc = Crc32cFinal(crc);
    WriteU32LE(out + 24, final_crc);
    WriteU32LE(out + 28, h.reserved);
}

bool DeserializeBatchHeader(const uint8_t in[kLedgerBatchHeaderSize],
                            LedgerBatchHeader& out) noexcept {
    out.magic_flags = ReadU16LE(in + 0);
    if (static_cast<uint8_t>(out.magic_flags >> 8U) != kLedgerBatchMagicByte) {
        return false;
    }
    if ((out.magic_flags & 0x00FFU) != 0U) {
        return false;  // v1 batch flags must be 0
    }
    out.codec = in[2];
    out.dict_id = in[3];
    out.row_count = ReadU32LE(in + 4);
    out.first_tick = ReadU64LE(in + 8);
    out.raw_len = ReadU32LE(in + 16);
    out.comp_len = ReadU32LE(in + 20);
    out.crc32 = ReadU32LE(in + 24);
    out.reserved = ReadU32LE(in + 28);
    if (out.codec != kLedgerCodecRaw && out.codec != kLedgerCodecZstdL3) {
        return false;
    }
    if (out.dict_id != 0U || out.reserved != 0U) {
        return false;
    }
    if (out.row_count == 0U || out.raw_len == 0U || out.comp_len == 0U) {
        return false;
    }
    if (out.raw_len > kMaxBatchRawBytes || out.comp_len > kMaxBatchCompBytes) {
        return false;
    }
    // Every valid non-empty batch has at least 2B actor_table_count + 8B (1 actor) + 8B * row_count.
    const uint64_t min_raw_needed = 10ULL + static_cast<uint64_t>(out.row_count) * kMinEncodedBytesPerRow;
    if (static_cast<uint64_t>(out.raw_len) < min_raw_needed) {
        return false;
    }
    if (out.codec == kLedgerCodecRaw && out.raw_len != out.comp_len) {
        return false;
    }
    return true;
}

void SerializeIdxEntry(const LedgerBatchIndexEntry& e,
                       uint8_t out[kLedgerBatchIndexEntrySize]) noexcept {
    WriteU64LE(out + 0, e.first_tick);
    WriteU64LE(out + 8, e.last_tick);
    WriteU64LE(out + 16, e.offset);
    WriteU32LE(out + 24, e.batch_len);
    WriteU32LE(out + 28, e.row_count);
}

void DeserializeIdxEntry(const uint8_t in[kLedgerBatchIndexEntrySize],
                         LedgerBatchIndexEntry& out) noexcept {
    out.first_tick = ReadU64LE(in + 0);
    out.last_tick = ReadU64LE(in + 8);
    out.offset = ReadU64LE(in + 16);
    out.batch_len = ReadU32LE(in + 24);
    out.row_count = ReadU32LE(in + 28);
}

bool WriteAll(int fd, const uint8_t* buf, size_t len, std::string* err) {
    size_t written = 0;
    while (written < len) {
        const ssize_t n = ::write(fd, buf + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            SetErr(err, ErrnoMsg("write failed", errno));
            return false;
        }
        if (n == 0) {
            SetErr(err, "write returned 0 bytes (short write)");
            return false;
        }
        written += static_cast<size_t>(n);
    }
    return true;
}

bool PwriteAll(int fd, const uint8_t* buf, size_t len, uint64_t offset, std::string* err) {
    size_t written = 0;
    while (written < len) {
        const ssize_t n = ::pwrite(fd, buf + written, len - written,
                                   static_cast<off_t>(offset + written));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            SetErr(err, ErrnoMsg("pwrite failed", errno));
            return false;
        }
        if (n == 0) {
            SetErr(err, "pwrite returned 0 bytes (short write)");
            return false;
        }
        written += static_cast<size_t>(n);
    }
    return true;
}

bool PreadExact(int fd, uint8_t* buf, size_t len, uint64_t offset, std::string* err) {
    size_t done = 0;
    while (done < len) {
        const ssize_t n = ::pread(fd, buf + done, len - done, static_cast<off_t>(offset + done));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            SetErr(err, ErrnoMsg("pread failed", errno));
            return false;
        }
        if (n == 0) {
            SetErr(err, "pread unexpected EOF");
            return false;
        }
        done += static_cast<size_t>(n);
    }
    return true;
}

bool FsyncDirectory(const std::string& dir_path, std::string* err) {
    const int dfd = ::open(dir_path.c_str(), O_RDONLY | O_DIRECTORY);
    if (dfd < 0) {
        SetErr(err, ErrnoMsg("open dir for fsync failed", errno));
        return false;
    }
    const int rc = ::fsync(dfd);
    const int saved = errno;
    ::close(dfd);
    if (rc != 0) {
        SetErr(err, ErrnoMsg("fsync dir failed", saved));
        return false;
    }
    return true;
}

bool FsyncFilePath(const std::string& path, std::string* err) {
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        SetErr(err, ErrnoMsg("open file for fsync failed: " + path, errno));
        return false;
    }
    const int rc = ::fsync(fd);
    const int saved = errno;
    ::close(fd);
    if (rc != 0) {
        SetErr(err, ErrnoMsg("fsync file failed: " + path, saved));
        return false;
    }
    return true;
}

bool EnsureDirectory(const std::string& path, std::string* err) {
    struct stat st{};
    if (::stat(path.c_str(), &st) == 0) {
        if (S_ISDIR(st.st_mode)) {
            return true;
        }
        SetErr(err, "path exists and is not a directory: " + path);
        return false;
    }
    if (::mkdir(path.c_str(), 0755) != 0 && errno != EEXIST) {
        SetErr(err, ErrnoMsg("mkdir failed: " + path, errno));
        return false;
    }
    return true;
}

bool EndsWith(const std::string& s, const std::string& suffix) noexcept {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool IsTempFileName(const std::string& name) noexcept {
    return EndsWith(name, ".tmp") || name.find(".tmp.") != std::string::npos;
}

uint32_t CombineVolumeCrc(uint32_t current_agg, uint32_t batch_crc) noexcept {
    uint8_t buf[8];
    WriteU32LE(buf, current_agg);
    WriteU32LE(buf + 4, batch_crc);
    return Crc32c(buf, sizeof(buf));
}

bool DecompressBatch(const LedgerBatchHeader& hdr,
                     const uint8_t* comp_data,
                     std::vector<uint8_t>& out_raw,
                     std::string* err) {
    try {
        if (hdr.codec == kLedgerCodecRaw) {
            out_raw.assign(comp_data, comp_data + hdr.comp_len);
            return true;
        }
        if (hdr.codec == kLedgerCodecZstdL3) {
            out_raw.resize(hdr.raw_len);
            const size_t rc = ZSTD_decompress(out_raw.data(), out_raw.size(), comp_data, hdr.comp_len);
            if (ZSTD_isError(rc)) {
                SetErr(err, std::string("ZSTD_decompress failed: ") + ZSTD_getErrorName(rc));
                return false;
            }
            if (rc != hdr.raw_len) {
                SetErr(err, "ZSTD_decompress output size mismatch");
                return false;
            }
            return true;
        }
    } catch (const std::bad_alloc&) {
        SetErr(err, "out of memory decompressing batch");
        return false;
    }
    SetErr(err, "unsupported batch codec");
    return false;
}

// Scans [scan_start, file_size) to detect whether a valid CRC-verified batch frame exists
// after a corrupted header. Used to distinguish mid-volume header corruption from genuine
// trailing garbage at EOF (DATABASE.md Clause 30).
bool HasValidBatchAfter(int fd, uint64_t scan_start, uint64_t file_size) {
    if (file_size < kLedgerBatchHeaderSize || scan_start > file_size - kLedgerBatchHeaderSize) {
        return false;
    }
    constexpr size_t kChunkBytes = 64U * 1024U;
    std::vector<uint8_t> window;
    std::vector<uint8_t> comp_buf;
    uint64_t pos = scan_start;

    while (pos <= file_size - kLedgerBatchHeaderSize) {
        const uint64_t rem = file_size - pos;
        const size_t to_read = static_cast<size_t>(std::min<uint64_t>(rem, kChunkBytes));
        window.resize(to_read);
        if (!PreadExact(fd, window.data(), to_read, pos, nullptr)) {
            return false;
        }
        const size_t limit = (to_read >= kLedgerBatchHeaderSize)
                                 ? (to_read - kLedgerBatchHeaderSize + 1U)
                                 : 0U;
        for (size_t i = 0; i < limit; ++i) {
            if (window[i + 1U] != kLedgerBatchMagicByte || window[i] != 0U) {
                continue;
            }
            LedgerBatchHeader cand{};
            if (!DeserializeBatchHeader(window.data() + i, cand)) {
                continue;
            }
            const uint64_t cand_off = pos + i;
            const uint64_t cand_total = static_cast<uint64_t>(kLedgerBatchHeaderSize) + cand.comp_len;
            if (cand_off + cand_total > file_size) {
                continue;
            }
            try {
                comp_buf.resize(cand.comp_len);
            } catch (const std::bad_alloc&) {
                return false;
            }
            if (!PreadExact(fd, comp_buf.data(), cand.comp_len,
                            cand_off + kLedgerBatchHeaderSize, nullptr)) {
                continue;
            }
            uint32_t crc = Crc32cInit();
            crc = Crc32cUpdate(crc, window.data() + i, 24);
            crc = Crc32cUpdate(crc, comp_buf.data(), comp_buf.size());
            if (Crc32cFinal(crc) == cand.crc32) {
                return true;
            }
        }
        if (to_read < kChunkBytes) {
            break;
        }
        pos += (to_read - kLedgerBatchHeaderSize + 1U);
    }
    return false;
}

}  // namespace

// ---- LEB128 helpers ----

void EncodeULEB128(uint64_t value, std::vector<uint8_t>& out) {
    do {
        uint8_t byte = static_cast<uint8_t>(value & 0x7FU);
        value >>= 7U;
        if (value != 0ULL) {
            byte |= 0x80U;
        }
        out.push_back(byte);
    } while (value != 0ULL);
}

bool DecodeULEB128(const uint8_t* data, size_t len, size_t& pos, uint64_t& out) noexcept {
    uint64_t result = 0;
    unsigned shift = 0;
    while (pos < len) {
        const uint8_t byte = data[pos++];
        if (shift == 63U && byte > 1U) {
            return false;  // uint64 overflow
        }
        result |= static_cast<uint64_t>(byte & 0x7FU) << shift;
        if ((byte & 0x80U) == 0U) {
            out = result;
            return true;
        }
        shift += 7U;
        if (shift > 63U) {
            return false;
        }
    }
    return false;
}

// ---- VolumeHandle ----

ActionLedger::VolumeHandle::~VolumeHandle() {
    if (read_fd >= 0) {
        ::close(read_fd);
        read_fd = -1;
    }
}

// ---- Static filename & columnar batch codec ----

bool ActionLedger::IsValidDateTag(const std::string& date_tag) noexcept {
    int64_t unused = 0;
    return ParseDateTag(date_tag, unused);
}

std::string ActionLedger::VolumeSegName(const std::string& date_tag) {
    return date_tag + ".seg";
}

std::string ActionLedger::VolumeIdxName(const std::string& date_tag) {
    return date_tag + ".idx";
}

bool ActionLedger::EncodeBatchPayload(const std::vector<ActionRecord>& rows,
                                      std::vector<uint8_t>& out_raw,
                                      uint64_t& out_first_tick,
                                      uint64_t& out_min_tick,
                                      uint64_t& out_max_tick,
                                      std::string* err) {
    if (rows.empty()) {
        SetErr(err, "cannot encode empty micro-batch");
        return false;
    }

    // Build deduplicated local actor table (uint16_t index, max 65,535 distinct actors).
    std::vector<uint64_t> actor_table;
    std::unordered_map<uint64_t, uint16_t> actor_to_idx;
    actor_to_idx.reserve(std::min<size_t>(rows.size(), 4096U));

    std::vector<uint16_t> local_actor_indices;
    local_actor_indices.reserve(rows.size());

    for (const auto& r : rows) {
        auto it = actor_to_idx.find(r.actor_id);
        if (it == actor_to_idx.end()) {
            if (actor_table.size() >= kMaxActorsPerLedgerBatch) {
                SetErr(err, "distinct actor count exceeds 65535 per micro-batch");
                return false;
            }
            const uint16_t idx = static_cast<uint16_t>(actor_table.size());
            actor_table.push_back(r.actor_id);
            actor_to_idx.emplace(r.actor_id, idx);
            local_actor_indices.push_back(idx);
        } else {
            local_actor_indices.push_back(it->second);
        }
    }

    out_raw.clear();
    out_raw.reserve(2U + actor_table.size() * 8U + rows.size() * 12U);

    // 1. actor_table_count (uint16 LE) + actor_table[K] (uint64 LE)
    uint8_t tmp8[8];
    WriteU16LE(tmp8, static_cast<uint16_t>(actor_table.size()));
    out_raw.insert(out_raw.end(), tmp8, tmp8 + 2);
    for (uint64_t aid : actor_table) {
        WriteU64LE(tmp8, aid);
        out_raw.insert(out_raw.end(), tmp8, tmp8 + 8);
    }

    // 2. delta_tick column (ZigZag + LEB128; row 0 delta is 0 relative to first_tick)
    out_first_tick = rows[0].tick;
    out_min_tick = rows[0].tick;
    out_max_tick = rows[0].tick;
    uint64_t prev_tick = rows[0].tick;
    for (size_t i = 0; i < rows.size(); ++i) {
        const uint64_t t = rows[i].tick;
        if (t < out_min_tick) out_min_tick = t;
        if (t > out_max_tick) out_max_tick = t;
        const int64_t dt = (i == 0U) ? 0LL : static_cast<int64_t>(t - prev_tick);
        EncodeZigZagLEB128(dt, out_raw);
        prev_tick = t;
    }

    // 3. op_id_delta column (ZigZag + LEB128; row 0 relative to 0)
    uint64_t prev_op_id = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
        const int64_t dop = static_cast<int64_t>(rows[i].op_id - prev_op_id);
        EncodeZigZagLEB128(dop, out_raw);
        prev_op_id = rows[i].op_id;
    }

    // 4. local_actor_idx column (uint16 LE * N)
    for (uint16_t idx : local_actor_indices) {
        WriteU16LE(tmp8, idx);
        out_raw.insert(out_raw.end(), tmp8, tmp8 + 2);
    }

    // 5. action_type column (uint16 LE * N)
    for (const auto& r : rows) {
        WriteU16LE(tmp8, r.action_type);
        out_raw.insert(out_raw.end(), tmp8, tmp8 + 2);
    }

    // 6. flags column (uint8 * N)
    for (const auto& r : rows) {
        out_raw.push_back(r.flags);
    }

    // 7. params_len column (ULEB128 * N)
    for (const auto& r : rows) {
        EncodeULEB128(static_cast<uint64_t>(r.params.size()), out_raw);
    }

    // 8. params_bytes column (concatenated raw bytes)
    for (const auto& r : rows) {
        if (!r.params.empty()) {
            out_raw.insert(out_raw.end(), r.params.begin(), r.params.end());
        }
    }

    if (out_raw.size() > kMaxBatchRawBytes) {
        SetErr(err, "encoded columnar batch exceeds 64 MiB safety limit");
        return false;
    }
    return true;
}

bool ActionLedger::BatchPayloadContainsAnyActor(const uint8_t* raw,
                                                size_t raw_len,
                                                const std::unordered_set<uint64_t>& actor_ids,
                                                bool& out_match,
                                                std::string* err) {
    out_match = false;
    if (raw == nullptr || raw_len < 2U) {
        SetErr(err, "truncated columnar batch payload (actor_table_count)");
        return false;
    }
    const uint16_t actor_count = ReadU16LE(raw);
    const size_t table_bytes = static_cast<size_t>(actor_count) * 8U;
    if (2U + table_bytes > raw_len) {
        SetErr(err, "truncated columnar batch payload (actor_table)");
        return false;
    }
    for (uint16_t i = 0; i < actor_count; ++i) {
        const uint64_t aid = ReadU64LE(raw + 2U + static_cast<size_t>(i) * 8U);
        if (actor_ids.find(aid) != actor_ids.end()) {
            out_match = true;
            return true;
        }
    }
    return true;
}

bool ActionLedger::DecodeBatchPayload(const uint8_t* raw,
                                      size_t raw_len,
                                      uint32_t expected_rows,
                                      uint64_t first_tick,
                                      std::vector<ActionRecord>& out_rows,
                                      std::string* err) {
    out_rows.clear();
    if (raw == nullptr || raw_len < 2U || expected_rows == 0U || raw_len > kMaxBatchRawBytes) {
        SetErr(err, "invalid batch payload input");
        return false;
    }

    // Guard against forged huge expected_rows causing std::bad_alloc before decoding.
    const uint64_t min_required = 10ULL + static_cast<uint64_t>(expected_rows) * kMinEncodedBytesPerRow;
    if (static_cast<uint64_t>(raw_len) < min_required) {
        SetErr(err, "expected_rows exceeds payload capacity");
        return false;
    }

    size_t pos = 0;
    const uint16_t actor_count = ReadU16LE(raw + pos);
    pos += 2U;
    if (actor_count == 0U || pos + static_cast<size_t>(actor_count) * 8U > raw_len) {
        SetErr(err, "invalid or truncated actor_table");
        return false;
    }

    const size_t remaining_after_actors = raw_len - (pos + static_cast<size_t>(actor_count) * 8U);
    if (static_cast<uint64_t>(remaining_after_actors) <
        static_cast<uint64_t>(expected_rows) * kMinEncodedBytesPerRow) {
        SetErr(err, "expected_rows exceeds remaining payload after actor_table");
        return false;
    }

    try {
        std::vector<uint64_t> actor_table(actor_count);
        for (uint16_t i = 0; i < actor_count; ++i) {
            actor_table[i] = ReadU64LE(raw + pos);
            pos += 8U;
        }

        out_rows.resize(expected_rows);

        // 2. delta_tick column
        uint64_t cur_tick = first_tick;
        for (uint32_t i = 0; i < expected_rows; ++i) {
            int64_t dt = 0;
            if (!DecodeZigZagLEB128(raw, raw_len, pos, dt)) {
                out_rows.clear();
                SetErr(err, "corrupt delta_tick stream");
                return false;
            }
            cur_tick = (i == 0U) ? (first_tick + static_cast<uint64_t>(dt))
                                 : (cur_tick + static_cast<uint64_t>(dt));
            out_rows[i].tick = cur_tick;
        }

        // 3. op_id_delta column
        uint64_t cur_op_id = 0;
        for (uint32_t i = 0; i < expected_rows; ++i) {
            int64_t dop = 0;
            if (!DecodeZigZagLEB128(raw, raw_len, pos, dop)) {
                out_rows.clear();
                SetErr(err, "corrupt op_id_delta stream");
                return false;
            }
            cur_op_id = cur_op_id + static_cast<uint64_t>(dop);
            out_rows[i].op_id = cur_op_id;
        }

        // 4. local_actor_idx column
        if (pos + static_cast<size_t>(expected_rows) * 2U > raw_len) {
            out_rows.clear();
            SetErr(err, "truncated local_actor_idx column");
            return false;
        }
        for (uint32_t i = 0; i < expected_rows; ++i) {
            const uint16_t idx = ReadU16LE(raw + pos);
            pos += 2U;
            if (idx >= actor_count) {
                out_rows.clear();
                SetErr(err, "local_actor_idx out of bounds");
                return false;
            }
            out_rows[i].actor_id = actor_table[idx];
        }

        // 5. action_type column
        if (pos + static_cast<size_t>(expected_rows) * 2U > raw_len) {
            out_rows.clear();
            SetErr(err, "truncated action_type column");
            return false;
        }
        for (uint32_t i = 0; i < expected_rows; ++i) {
            out_rows[i].action_type = ReadU16LE(raw + pos);
            pos += 2U;
        }

        // 6. flags column
        if (pos + static_cast<size_t>(expected_rows) > raw_len) {
            out_rows.clear();
            SetErr(err, "truncated flags column");
            return false;
        }
        for (uint32_t i = 0; i < expected_rows; ++i) {
            out_rows[i].flags = raw[pos++];
        }

        // 7. params_len column
        std::vector<uint64_t> param_lens(expected_rows);
        for (uint32_t i = 0; i < expected_rows; ++i) {
            if (!DecodeULEB128(raw, raw_len, pos, param_lens[i])) {
                out_rows.clear();
                SetErr(err, "corrupt params_len column");
                return false;
            }
        }

        // 8. params_bytes column
        for (uint32_t i = 0; i < expected_rows; ++i) {
            const uint64_t plen = param_lens[i];
            if (plen > raw_len - pos) {
                out_rows.clear();
                SetErr(err, "truncated params_bytes column");
                return false;
            }
            if (plen > 0U) {
                out_rows[i].params.assign(raw + pos, raw + pos + plen);
                pos += static_cast<size_t>(plen);
            }
        }
    } catch (const std::bad_alloc&) {
        out_rows.clear();
        SetErr(err, "out of memory decoding columnar batch payload");
        return false;
    }

    if (pos != raw_len) {
        out_rows.clear();
        SetErr(err, "trailing unconsumed bytes in columnar batch payload");
        return false;
    }
    return true;
}

// ---- ActionLedger lifecycle ----

ActionLedger::~ActionLedger() {
    Close(true, nullptr);
}

void ActionLedger::ReleaseLockFdLocked() noexcept {
    if (lock_fd_ >= 0) {
        (void)::flock(lock_fd_, LOCK_UN);
        ::close(lock_fd_);
        lock_fd_ = -1;
    }
}

void ActionLedger::MarkPoisonedLocked(const std::string& reason) {
    poison_reason_ = reason;
    poisoned_.store(true, std::memory_order_release);
}

void ActionLedger::RebuildPendingActorsLocked() {
    pending_actors_.clear();
    for (const auto& r : pending_rows_) {
        pending_actors_.insert(r.actor_id);
    }
}

bool ActionLedger::Open(const std::string& ledger_dir,
                        const ActionLedgerOptions& opts,
                        std::string* err) {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    std::unique_lock<std::shared_mutex> rwlock(rw_mutex_);

    if (is_open_.load(std::memory_order_acquire)) {
        SetErr(err, "ActionLedger already open");
        return false;
    }
    if (ledger_dir.empty()) {
        SetErr(err, "ledger_dir must not be empty");
        return false;
    }
    if (!EnsureDirectory(ledger_dir, err)) {
        return false;
    }

    // Acquire exclusive non-blocking single-writer flock on <ledger_dir>/.ledger.lock.
    const std::string lock_path = ledger_dir + "/.ledger.lock";
    const int lfd = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (lfd < 0) {
        SetErr(err, ErrnoMsg("open ledger lock file failed", errno));
        return false;
    }
    if (::flock(lfd, LOCK_EX | LOCK_NB) != 0) {
        const int saved = errno;
        ::close(lfd);
        if (saved == EWOULDBLOCK || saved == EAGAIN) {
            SetErr(err, "ActionLedger directory is already locked by another instance");
        } else {
            SetErr(err, ErrnoMsg("flock ledger lock file failed", saved));
        }
        return false;
    }
    lock_fd_ = lfd;

    ledger_dir_ = ledger_dir;
    opts_ = opts;
    // Clamp batch_flush_rows to DATABASE.md Clause 28 range [4000, 16000].
    if (opts_.batch_flush_rows == 0U) {
        opts_.batch_flush_rows = kDefaultLedgerBatchFlushRows;
    } else if (opts_.batch_flush_rows < kDefaultLedgerBatchMinRows) {
        opts_.batch_flush_rows = kDefaultLedgerBatchMinRows;
    } else if (opts_.batch_flush_rows > kDefaultLedgerBatchMaxRows) {
        opts_.batch_flush_rows = kDefaultLedgerBatchMaxRows;
    }
    if (opts_.zstd_level < kLedgerMinZstdLevel || opts_.zstd_level > kLedgerMaxZstdLevel) {
        opts_.zstd_level = kLedgerDefaultZstdLevel;
    }

    recovery_stats_ = {};
    volume_order_.clear();
    volumes_.clear();
    active_date_tag_.clear();
    dirty_unsynced_ = false;
    poisoned_.store(false, std::memory_order_release);
    poison_reason_.clear();
    pending_rows_.clear();
    pending_actors_.clear();

    // Scan ledger_dir: clean orphan .tmp* files and collect YYYY-MM-DD.seg volumes.
    DIR* dir = ::opendir(ledger_dir_.c_str());
    if (dir == nullptr) {
        const int saved = errno;
        ReleaseLockFdLocked();
        SetErr(err, ErrnoMsg("opendir failed", saved));
        return false;
    }

    std::vector<std::pair<std::string, int64_t>> date_entries;
    std::vector<std::string> temp_files;
    std::string invalid_seg_name;

    while (struct dirent* ent = ::readdir(dir)) {
        const std::string name(ent->d_name);
        if (name == "." || name == ".." || name == ".ledger.lock") {
            continue;
        }
        if (IsTempFileName(name)) {
            temp_files.push_back(name);
            continue;
        }
        if (EndsWith(name, ".seg") && name.size() > 4U) {
            const std::string tag = name.substr(0, name.size() - 4U);
            int64_t civil_days = 0;
            if (!ParseDateTag(tag, civil_days)) {
                invalid_seg_name = name;
                break;
            }
            date_entries.emplace_back(tag, civil_days);
        }
    }
    ::closedir(dir);

    if (!invalid_seg_name.empty()) {
        ReleaseLockFdLocked();
        SetErr(err, "invalid volume filename (expected YYYY-MM-DD.seg): " + invalid_seg_name);
        return false;
    }

    bool dir_modified = false;
    for (const auto& tname : temp_files) {
        const std::string full = ledger_dir_ + "/" + tname;
        if (::unlink(full.c_str()) == 0) {
            ++recovery_stats_.cleaned_temp_files;
            dir_modified = true;
        }
    }

    std::sort(date_entries.begin(), date_entries.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });

    for (const auto& [tag, civil_days] : date_entries) {
        const std::string seg_path = ledger_dir_ + "/" + VolumeSegName(tag);
        struct stat st{};
        if (::stat(seg_path.c_str(), &st) != 0) {
            const int saved = errno;
            volumes_.clear();
            volume_order_.clear();
            ReleaseLockFdLocked();
            SetErr(err, ErrnoMsg("stat seg failed: " + seg_path, saved));
            return false;
        }
        const uint64_t fsize = static_cast<uint64_t>(st.st_size);
        if (fsize < kLedgerVolumeHeaderSize) {
            // Crash-leftover partial volume (<32 B header, zero committed batches): clean up
            // so Open() succeeds and same-day Append() can cleanly recreate the volume.
            if (::unlink(seg_path.c_str()) != 0) {
                const int saved = errno;
                volumes_.clear();
                volume_order_.clear();
                ReleaseLockFdLocked();
                SetErr(err, ErrnoMsg("unlink partial seg failed: " + seg_path, saved));
                return false;
            }
            const std::string idx_path = ledger_dir_ + "/" + VolumeIdxName(tag);
            (void)::unlink(idx_path.c_str());
            recovery_stats_.truncated_bytes += fsize;
            ++recovery_stats_.cleaned_partial_volumes;
            dir_modified = true;
            continue;
        }

        if (!LoadAndRecoverVolumeLocked(tag, civil_days, err)) {
            volumes_.clear();
            volume_order_.clear();
            ReleaseLockFdLocked();
            return false;
        }
    }

    if (dir_modified) {
        if (!FsyncDirectory(ledger_dir_, err)) {
            volumes_.clear();
            volume_order_.clear();
            ReleaseLockFdLocked();
            return false;
        }
    }

    is_open_.store(true, std::memory_order_release);
    return true;
}

bool ActionLedger::Close(bool flush_pending, std::string* err) {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    bool ok = true;
    if (is_open_.load(std::memory_order_acquire)) {
        if (flush_pending && !pending_rows_.empty()) {
            ok = FlushPendingLocked(true, err);
        } else if (dirty_unsynced_) {
            ok = SyncActiveVolumeLocked(err);
        }
    }

    std::unique_lock<std::shared_mutex> rwlock(rw_mutex_);
    if (active_seg_write_fd_ >= 0) {
        ::close(active_seg_write_fd_);
        active_seg_write_fd_ = -1;
    }
    active_date_tag_.clear();
    dirty_unsynced_ = false;
    pending_rows_.clear();
    pending_actors_.clear();
    volumes_.clear();
    volume_order_.clear();
    poisoned_.store(false, std::memory_order_release);
    poison_reason_.clear();
    is_open_.store(false, std::memory_order_release);
    ReleaseLockFdLocked();
    return ok;
}

bool ActionLedger::LoadAndRecoverVolumeLocked(const std::string& date_tag,
                                              int64_t civil_days,
                                              std::string* err) {
    auto vol = std::make_shared<VolumeHandle>();
    vol->date_tag = date_tag;
    vol->civil_days = civil_days;
    vol->seg_path = ledger_dir_ + "/" + VolumeSegName(date_tag);
    vol->idx_path = ledger_dir_ + "/" + VolumeIdxName(date_tag);

    const int rw_fd = ::open(vol->seg_path.c_str(), O_RDWR);
    if (rw_fd < 0) {
        SetErr(err, ErrnoMsg("open seg failed: " + vol->seg_path, errno));
        return false;
    }

    struct stat st{};
    if (::fstat(rw_fd, &st) != 0) {
        const int saved = errno;
        ::close(rw_fd);
        SetErr(err, ErrnoMsg("fstat seg failed", saved));
        return false;
    }
    const uint64_t file_size = static_cast<uint64_t>(st.st_size);
    if (file_size < kLedgerVolumeHeaderSize) {
        ::close(rw_fd);
        SetErr(err, "corrupt seg file smaller than 32-byte volume header: " + vol->seg_path);
        return false;
    }

    uint8_t vhdr_buf[kLedgerVolumeHeaderSize];
    if (!PreadExact(rw_fd, vhdr_buf, kLedgerVolumeHeaderSize, 0, err) ||
        !DeserializeVolumeHeader(vhdr_buf, vol->header, err)) {
        ::close(rw_fd);
        return false;
    }

    // Cross-volume date_tag <-> day_index consistency check.
    if (!volume_order_.empty()) {
        const auto& prev = *volumes_.at(volume_order_.back());
        const int64_t expected_day_diff = civil_days - prev.civil_days;
        const int64_t actual_day_diff =
            static_cast<int64_t>(vol->header.day_index) - static_cast<int64_t>(prev.header.day_index);
        if (actual_day_diff != expected_day_diff) {
            ::close(rw_fd);
            SetErr(err, "volume day_index inconsistent with date_tag order: " + date_tag);
            return false;
        }
    }

    uint64_t offset = kLedgerVolumeHeaderSize;
    bool need_truncate = false;
    std::vector<uint8_t> comp_buf;
    std::vector<uint8_t> raw_buf;
    std::vector<ActionRecord> decoded_rows;

    while (offset < file_size) {
        // 1. Trailing partial header (< 32 B at EOF) -> Clause 30 authorizes truncation.
        if (file_size - offset < kLedgerBatchHeaderSize) {
            need_truncate = true;
            break;
        }
        uint8_t bhdr_buf[kLedgerBatchHeaderSize];
        if (!PreadExact(rw_fd, bhdr_buf, kLedgerBatchHeaderSize, offset, err)) {
            ::close(rw_fd);
            return false;
        }
        LedgerBatchHeader bhdr{};
        if (!DeserializeBatchHeader(bhdr_buf, bhdr)) {
            // Distinguish mid-volume corrupted header from genuine trailing garbage at EOF.
            if (HasValidBatchAfter(rw_fd, offset + 1U, file_size)) {
                ::close(rw_fd);
                SetErr(err, "mid-volume corrupt batch header at offset " +
                                std::to_string(offset) + " in " + vol->seg_path +
                                " (subsequent intact batch detected; refusing to truncate)");
                return false;
            }
            need_truncate = true;
            break;
        }

        // 2. Partial payload (header complete, declared end exceeds EOF):
        // Distinguish mid-volume inflated comp_len (valid batch exists after) from genuine torn tail.
        const uint64_t batch_total = static_cast<uint64_t>(kLedgerBatchHeaderSize) + bhdr.comp_len;
        if (offset + batch_total > file_size) {
            if (HasValidBatchAfter(rw_fd, offset + 1U, file_size)) {
                ::close(rw_fd);
                SetErr(err, "mid-volume corrupt batch length at offset " +
                                std::to_string(offset) + " in " + vol->seg_path +
                                " (subsequent intact batch detected; refusing to truncate)");
                return false;
            }
            need_truncate = true;
            break;
        }

        // 3. Complete-length frame on disk: CRC or decode failure is data corruption (NOT a torn tail).
        // Must fail Open() and NEVER silently ftruncate this or subsequent intact batches.
        try {
            comp_buf.resize(bhdr.comp_len);
        } catch (const std::bad_alloc&) {
            ::close(rw_fd);
            SetErr(err, "out of memory reading batch payload");
            return false;
        }
        if (!PreadExact(rw_fd, comp_buf.data(), bhdr.comp_len, offset + kLedgerBatchHeaderSize, err)) {
            ::close(rw_fd);
            return false;
        }

        uint32_t crc = Crc32cInit();
        crc = Crc32cUpdate(crc, bhdr_buf, 24);
        crc = Crc32cUpdate(crc, comp_buf.data(), comp_buf.size());
        if (Crc32cFinal(crc) != bhdr.crc32) {
            ::close(rw_fd);
            SetErr(err, "batch CRC-32C mismatch at offset " + std::to_string(offset) +
                            " in " + vol->seg_path +
                            " (complete-length frame; refusing to truncate)");
            return false;
        }

        std::string dec_err;
        if (!DecompressBatch(bhdr, comp_buf.data(), raw_buf, &dec_err) ||
            !DecodeBatchPayload(raw_buf.data(), raw_buf.size(), bhdr.row_count,
                                bhdr.first_tick, decoded_rows, &dec_err)) {
            ::close(rw_fd);
            SetErr(err, "batch decode failed at offset " + std::to_string(offset) +
                            " in " + vol->seg_path +
                            " (complete-length frame; refusing to truncate): " + dec_err);
            return false;
        }

        uint64_t bmin = decoded_rows[0].tick;
        uint64_t bmax = decoded_rows[0].tick;
        for (const auto& r : decoded_rows) {
            if (r.tick < bmin) bmin = r.tick;
            if (r.tick > bmax) bmax = r.tick;
            if (r.tick > recovery_stats_.max_tick) recovery_stats_.max_tick = r.tick;
            if (r.actor_id > recovery_stats_.max_actor_id) recovery_stats_.max_actor_id = r.actor_id;
        }

        LedgerBatchIndexEntry ie{};
        ie.first_tick = bmin;
        ie.last_tick = bmax;
        ie.offset = offset;
        ie.batch_len = static_cast<uint32_t>(batch_total);
        ie.row_count = bhdr.row_count;
        vol->batches.push_back(ie);

        if (vol->action_count == 0U) {
            vol->min_tick = bmin;
            vol->max_tick = bmax;
        } else {
            if (bmin < vol->min_tick) vol->min_tick = bmin;
            if (bmax > vol->max_tick) vol->max_tick = bmax;
        }
        vol->action_count += bhdr.row_count;
        vol->agg_crc32 = CombineVolumeCrc(vol->agg_crc32, bhdr.crc32);

        offset += batch_total;
        ++recovery_stats_.loaded_batches;
        recovery_stats_.loaded_rows += bhdr.row_count;
    }

    if (need_truncate) {
        if (::ftruncate(rw_fd, static_cast<off_t>(offset)) != 0) {
            const int saved = errno;
            ::close(rw_fd);
            SetErr(err, ErrnoMsg("ftruncate trailing garbage failed", saved));
            return false;
        }
        if (::fdatasync(rw_fd) != 0) {
            const int saved = errno;
            ::close(rw_fd);
            SetErr(err, ErrnoMsg("fdatasync after trailing truncate failed", saved));
            return false;
        }
        recovery_stats_.truncated_bytes += (file_size - offset);
    }
    ::close(rw_fd);
    vol->seg_size = offset;

    // Validate .idx against .seg (sole source of truth); atomically rebuild on any mismatch.
    bool idx_valid = false;
    if (!need_truncate) {
        const int ifd = ::open(vol->idx_path.c_str(), O_RDONLY);
        if (ifd >= 0) {
            struct stat ist{};
            if (::fstat(ifd, &ist) == 0 &&
                static_cast<uint64_t>(ist.st_size) ==
                    static_cast<uint64_t>(vol->batches.size()) * kLedgerBatchIndexEntrySize) {
                idx_valid = true;
                uint8_t ibuf[kLedgerBatchIndexEntrySize];
                for (size_t i = 0; i < vol->batches.size(); ++i) {
                    if (!PreadExact(ifd, ibuf, kLedgerBatchIndexEntrySize,
                                    static_cast<uint64_t>(i) * kLedgerBatchIndexEntrySize, nullptr)) {
                        idx_valid = false;
                        break;
                    }
                    LedgerBatchIndexEntry disk_e{};
                    DeserializeIdxEntry(ibuf, disk_e);
                    const auto& exp = vol->batches[i];
                    if (disk_e.first_tick != exp.first_tick ||
                        disk_e.last_tick != exp.last_tick ||
                        disk_e.offset != exp.offset ||
                        disk_e.batch_len != exp.batch_len ||
                        disk_e.row_count != exp.row_count) {
                        idx_valid = false;
                        break;
                    }
                }
            }
            ::close(ifd);
        }
    }

    if (!idx_valid) {
        if (!RebuildIdxAtomicLocked(vol->idx_path, vol->batches, true, err)) {
            return false;
        }
        ++recovery_stats_.rebuilt_indexes;
    }

    vol->read_fd = ::open(vol->seg_path.c_str(), O_RDONLY);
    if (vol->read_fd < 0) {
        SetErr(err, ErrnoMsg("open seg read_fd failed", errno));
        return false;
    }

    volume_order_.push_back(date_tag);
    volumes_.emplace(date_tag, std::move(vol));
    ++recovery_stats_.loaded_volumes;
    return true;
}

bool ActionLedger::RebuildIdxAtomicLocked(const std::string& idx_path,
                                          const std::vector<LedgerBatchIndexEntry>& entries,
                                          bool sync,
                                          std::string* err) {
    const std::string tmp_path = idx_path + ".tmp." + std::to_string(static_cast<long>(::getpid())) +
                                 "." + std::to_string(++tmp_seq_);
    const int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        SetErr(err, ErrnoMsg("create idx.tmp failed", errno));
        return false;
    }
    std::vector<uint8_t> buf(entries.size() * kLedgerBatchIndexEntrySize);
    for (size_t i = 0; i < entries.size(); ++i) {
        SerializeIdxEntry(entries[i], buf.data() + i * kLedgerBatchIndexEntrySize);
    }
    bool ok = buf.empty() ? true : WriteAll(fd, buf.data(), buf.size(), err);
    if (ok && sync && ::fdatasync(fd) != 0) {
        SetErr(err, ErrnoMsg("fdatasync idx.tmp failed", errno));
        ok = false;
    }
    if (::close(fd) != 0 && ok) {
        SetErr(err, ErrnoMsg("close idx.tmp failed", errno));
        ok = false;
    }
    if (!ok) {
        (void)::unlink(tmp_path.c_str());
        return false;
    }
    if (::rename(tmp_path.c_str(), idx_path.c_str()) != 0) {
        SetErr(err, ErrnoMsg("rename idx.tmp failed", errno));
        (void)::unlink(tmp_path.c_str());
        return false;
    }
    if (sync) {
        return FsyncDirectory(ledger_dir_, err);
    }
    return true;
}

bool ActionLedger::SyncActiveVolumeLocked(std::string* err) {
    if (active_seg_write_fd_ >= 0) {
        if (::fdatasync(active_seg_write_fd_) != 0) {
            SetErr(err, ErrnoMsg("fdatasync active seg failed", errno));
            return false;
        }
    }
    std::string idx_path;
    {
        std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
        auto it = volumes_.find(active_date_tag_);
        if (it != volumes_.end()) {
            idx_path = it->second->idx_path;
        }
    }
    if (!idx_path.empty()) {
        if (!FsyncFilePath(idx_path, err)) {
            return false;
        }
        if (!FsyncDirectory(ledger_dir_, err)) {
            return false;
        }
    }
    dirty_unsynced_ = false;
    return true;
}

bool ActionLedger::EnsureActiveVolumeLocked(const std::string& date_tag,
                                            int64_t civil_days,
                                            uint16_t day_index,
                                            uint64_t start_tick,
                                            bool is_compensation,
                                            std::string* err) {
    if (active_date_tag_ == date_tag && active_seg_write_fd_ >= 0) {
        std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
        auto it = volumes_.find(date_tag);
        if (it != volumes_.end()) {
            const auto& hdr = it->second->header;
            if (hdr.day_index != day_index) {
                SetErr(err, "day_index mismatch with active volume header");
                return false;
            }
            if (hdr.formula_version != opts_.formula_version) {
                SetErr(err, "formula_version mismatch with active volume header");
                return false;
            }
            if (hdr.epoch_id != opts_.epoch_id) {
                SetErr(err, "epoch_id mismatch with active volume header");
                return false;
            }
            return true;
        }
    }

    // Before switching/creating volume, validate compatibility with existing volumes
    // so a rejected Append never triggers an unwanted rollover flush.
    std::shared_ptr<VolumeHandle> existing_vol;
    {
        std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
        auto it = volumes_.find(date_tag);
        if (it != volumes_.end()) {
            existing_vol = it->second;
            if (existing_vol->header.day_index != day_index) {
                SetErr(err, "day_index mismatch with existing volume " + date_tag);
                return false;
            }
            if (existing_vol->header.formula_version != opts_.formula_version) {
                SetErr(err, "formula_version mismatch with existing volume " + date_tag +
                                " (refusing to mix formula versions in the same volume)");
                return false;
            }
            if (existing_vol->header.epoch_id != opts_.epoch_id) {
                SetErr(err, "epoch_id mismatch with existing volume " + date_tag);
                return false;
            }
        } else if (!volume_order_.empty()) {
            const auto& ref = *volumes_.at(volume_order_.back());
            const int64_t expected_day_diff = civil_days - ref.civil_days;
            const int64_t actual_day_diff =
                static_cast<int64_t>(day_index) - static_cast<int64_t>(ref.header.day_index);
            if (actual_day_diff != expected_day_diff) {
                SetErr(err, "day_index inconsistent with date_tag calendar delta for " + date_tag);
                return false;
            }
            if (!is_compensation && date_tag > ref.date_tag && ref.action_count > 0U &&
                start_tick < ref.max_tick) {
                SetErr(err, "non-compensation tick regresses below prior volume max_tick");
                return false;
            }
        }
    }

    if (!pending_rows_.empty()) {
        if (!FlushPendingLocked(true, err)) {
            return false;
        }
    } else if (dirty_unsynced_) {
        if (!SyncActiveVolumeLocked(err)) {
            return false;
        }
    }

    if (active_seg_write_fd_ >= 0) {
        ::close(active_seg_write_fd_);
        active_seg_write_fd_ = -1;
    }

    std::shared_ptr<VolumeHandle> vol = existing_vol;
    if (!vol) {
        vol = std::make_shared<VolumeHandle>();
        vol->date_tag = date_tag;
        vol->civil_days = civil_days;
        vol->seg_path = ledger_dir_ + "/" + VolumeSegName(date_tag);
        vol->idx_path = ledger_dir_ + "/" + VolumeIdxName(date_tag);

        std::memcpy(vol->header.magic, "XLGR", 4);
        vol->header.version = kLedgerFormatVersion;
        vol->header.flags = 0U;
        vol->header.day_index = day_index;
        vol->header.epoch_id = opts_.epoch_id;
        vol->header.formula_version = opts_.formula_version;
        vol->header.start_tick = start_tick;
        vol->header.reserved = 0U;

        uint8_t vhdr_buf[kLedgerVolumeHeaderSize];
        SerializeVolumeHeader(vol->header, vhdr_buf);
        vol->header.header_crc32 = ReadU32LE(vhdr_buf + 28);

        // Atomic volume creation: write 32B header to .seg.tmp.<pid>.<seq>, fdatasync,
        // then link/rename into final .seg path (eliminates <32 B crash window & EEXIST).
        const std::string seg_tmp = vol->seg_path + ".tmp." +
                                    std::to_string(static_cast<long>(::getpid())) + "." +
                                    std::to_string(++tmp_seq_);
        const int sfd = ::open(seg_tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (sfd < 0) {
            SetErr(err, ErrnoMsg("create seg.tmp failed: " + seg_tmp, errno));
            return false;
        }
        bool ok = WriteAll(sfd, vhdr_buf, kLedgerVolumeHeaderSize, err);
        if (ok && ::fdatasync(sfd) != 0) {
            SetErr(err, ErrnoMsg("fdatasync seg.tmp failed", errno));
            ok = false;
        }
        if (::close(sfd) != 0 && ok) {
            SetErr(err, ErrnoMsg("close seg.tmp failed", errno));
            ok = false;
        }
        if (!ok) {
            (void)::unlink(seg_tmp.c_str());
            return false;
        }

        if (::link(seg_tmp.c_str(), vol->seg_path.c_str()) != 0) {
            const int link_err = errno;
            if (link_err == EPERM || link_err == EOPNOTSUPP || link_err == EXDEV) {
                if (::rename(seg_tmp.c_str(), vol->seg_path.c_str()) != 0) {
                    SetErr(err, ErrnoMsg("rename seg.tmp failed: " + vol->seg_path, errno));
                    (void)::unlink(seg_tmp.c_str());
                    return false;
                }
            } else {
                SetErr(err, ErrnoMsg("link seg.tmp failed: " + vol->seg_path, link_err));
                (void)::unlink(seg_tmp.c_str());
                return false;
            }
        } else {
            (void)::unlink(seg_tmp.c_str());
        }

        if (!RebuildIdxAtomicLocked(vol->idx_path, {}, true, err)) {
            (void)::unlink(vol->seg_path.c_str());
            return false;
        }

        vol->seg_size = kLedgerVolumeHeaderSize;
        vol->read_fd = ::open(vol->seg_path.c_str(), O_RDONLY);
        if (vol->read_fd < 0) {
            const int saved = errno;
            (void)::unlink(vol->seg_path.c_str());
            (void)::unlink(vol->idx_path.c_str());
            SetErr(err, ErrnoMsg("open new seg read_fd failed", saved));
            return false;
        }

        active_seg_write_fd_ = ::open(vol->seg_path.c_str(), O_RDWR);
        if (active_seg_write_fd_ < 0) {
            const int saved = errno;
            ::close(vol->read_fd);
            vol->read_fd = -1;
            (void)::unlink(vol->seg_path.c_str());
            (void)::unlink(vol->idx_path.c_str());
            SetErr(err, ErrnoMsg("open new seg write_fd failed", saved));
            return false;
        }

        std::unique_lock<std::shared_mutex> rwlock(rw_mutex_);
        volumes_.emplace(date_tag, vol);
        volume_order_.push_back(date_tag);
        std::sort(volume_order_.begin(), volume_order_.end());
        active_date_tag_ = date_tag;
        return true;
    }

    active_seg_write_fd_ = ::open(vol->seg_path.c_str(), O_RDWR);
    if (active_seg_write_fd_ < 0) {
        SetErr(err, ErrnoMsg("open seg write fd failed", errno));
        return false;
    }
    active_date_tag_ = date_tag;
    return true;
}

bool ActionLedger::Append(const ActionRecord& rec,
                          const std::string& date_tag,
                          uint16_t day_index,
                          std::string* err) {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    if (!is_open_.load(std::memory_order_acquire)) {
        SetErr(err, "ActionLedger is not open");
        return false;
    }
    if (poisoned_.load(std::memory_order_acquire)) {
        SetErr(err, "ActionLedger is poisoned: " + poison_reason_);
        return false;
    }
    int64_t civil_days = 0;
    if (!ParseDateTag(date_tag, civil_days)) {
        SetErr(err, "invalid ISO date_tag (expected YYYY-MM-DD): " + date_tag);
        return false;
    }
    if (rec.params.size() > kMaxSingleRecordParamsBytes) {
        SetErr(err, "single ActionRecord params exceeds 64 MiB batch frame limit");
        return false;
    }

    const bool is_comp = (rec.flags & kActionFlagIsCompensation) != 0U;
    if (!EnsureActiveVolumeLocked(date_tag, civil_days, day_index, rec.tick, is_comp, err)) {
        return false;
    }

    // Respect uint16_t local_actor_idx cap (max 65,535 distinct actors per micro-batch).
    if (pending_actors_.size() >= kMaxActorsPerLedgerBatch &&
        pending_actors_.find(rec.actor_id) == pending_actors_.end()) {
        if (!FlushPendingLocked(false, err)) {
            return false;
        }
    }

    pending_rows_.push_back(rec);
    pending_actors_.insert(rec.actor_id);

    if (pending_rows_.size() >= opts_.batch_flush_rows) {
        if (!FlushPendingLocked(false, err)) {
            // Failure atomicity for Append: never leave rec queued when auto-flush fails.
            if (!pending_rows_.empty()) {
                pending_rows_.pop_back();
                RebuildPendingActorsLocked();
            }
            return false;
        }
    }
    return true;
}

bool ActionLedger::Flush(bool sync, std::string* err) {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    if (!is_open_.load(std::memory_order_acquire)) {
        SetErr(err, "ActionLedger is not open");
        return false;
    }
    if (poisoned_.load(std::memory_order_acquire)) {
        SetErr(err, "ActionLedger is poisoned: " + poison_reason_);
        return false;
    }
    return FlushPendingLocked(sync, err);
}

bool ActionLedger::FlushSingleChunkLocked(const std::vector<ActionRecord>& chunk,
                                          bool sync,
                                          std::string* err) {
    std::vector<uint8_t> raw_payload;
    uint64_t first_tick = 0;
    uint64_t min_tick = 0;
    uint64_t max_tick = 0;
    if (!EncodeBatchPayload(chunk, raw_payload, first_tick, min_tick, max_tick, err)) {
        return false;
    }

    const uint32_t raw_len = static_cast<uint32_t>(raw_payload.size());
    uint8_t codec = kLedgerCodecRaw;
    std::vector<uint8_t> disk_payload;
    if (opts_.enable_zstd) {
        const size_t bound = ZSTD_compressBound(raw_payload.size());
        std::vector<uint8_t> comp(bound);
        const size_t csize = ZSTD_compress(comp.data(), comp.size(),
                                           raw_payload.data(), raw_payload.size(),
                                           opts_.zstd_level);
        if (!ZSTD_isError(csize) && csize < raw_payload.size()) {
            comp.resize(csize);
            disk_payload = std::move(comp);
            codec = kLedgerCodecZstdL3;
        } else {
            disk_payload = std::move(raw_payload);
            codec = kLedgerCodecRaw;
        }
    } else {
        disk_payload = std::move(raw_payload);
        codec = kLedgerCodecRaw;
    }

    const uint32_t comp_len = static_cast<uint32_t>(disk_payload.size());

    LedgerBatchHeader bhdr{};
    bhdr.magic_flags = static_cast<uint16_t>(static_cast<uint16_t>(kLedgerBatchMagicByte) << 8U);
    bhdr.codec = codec;
    bhdr.dict_id = 0U;  // v1 always 0
    bhdr.row_count = static_cast<uint32_t>(chunk.size());
    bhdr.first_tick = first_tick;
    bhdr.raw_len = raw_len;
    bhdr.comp_len = comp_len;
    bhdr.reserved = 0U;

    uint8_t bhdr_buf[kLedgerBatchHeaderSize];
    SerializeBatchHeader(bhdr, disk_payload.data(), bhdr_buf);
    bhdr.crc32 = ReadU32LE(bhdr_buf + 24);

    std::vector<uint8_t> frame;
    frame.reserve(kLedgerBatchHeaderSize + disk_payload.size());
    frame.insert(frame.end(), bhdr_buf, bhdr_buf + kLedgerBatchHeaderSize);
    frame.insert(frame.end(), disk_payload.begin(), disk_payload.end());

    std::shared_ptr<VolumeHandle> vol;
    std::vector<LedgerBatchIndexEntry> next_batches;
    uint64_t pre_seg_offset = 0;
    {
        std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
        auto it = volumes_.find(active_date_tag_);
        if (it == volumes_.end()) {
            SetErr(err, "active volume handle missing");
            return false;
        }
        vol = it->second;
        pre_seg_offset = vol->seg_size;
        next_batches = vol->batches;
    }

    LedgerBatchIndexEntry ie{};
    ie.first_tick = min_tick;
    ie.last_tick = max_tick;
    ie.offset = pre_seg_offset;
    ie.batch_len = static_cast<uint32_t>(frame.size());
    ie.row_count = bhdr.row_count;
    next_batches.push_back(ie);

    auto rollback_seg = [&]() {
        if (::ftruncate(active_seg_write_fd_, static_cast<off_t>(pre_seg_offset)) != 0 ||
            ::fsync(active_seg_write_fd_) != 0) {
            MarkPoisonedLocked(ErrnoMsg("rollback ftruncate/fsync on .seg failed", errno));
        }
    };

    if (!PwriteAll(active_seg_write_fd_, frame.data(), frame.size(), pre_seg_offset, err)) {
        rollback_seg();
        return false;
    }
    if (sync && ::fdatasync(active_seg_write_fd_) != 0) {
        SetErr(err, ErrnoMsg("fdatasync seg failed", errno));
        rollback_seg();
        return false;
    }
    if (!RebuildIdxAtomicLocked(vol->idx_path, next_batches, sync, err)) {
        rollback_seg();
        return false;
    }

    uint64_t batch_max_actor = 0;
    for (const auto& r : chunk) {
        if (r.actor_id > batch_max_actor) batch_max_actor = r.actor_id;
    }

    {
        std::unique_lock<std::shared_mutex> rwlock(rw_mutex_);
        vol->seg_size = pre_seg_offset + frame.size();
        if (vol->action_count == 0U) {
            vol->min_tick = min_tick;
            vol->max_tick = max_tick;
        } else {
            if (min_tick < vol->min_tick) vol->min_tick = min_tick;
            if (max_tick > vol->max_tick) vol->max_tick = max_tick;
        }
        vol->action_count += bhdr.row_count;
        vol->agg_crc32 = CombineVolumeCrc(vol->agg_crc32, bhdr.crc32);
        vol->batches.push_back(ie);
        if (max_tick > recovery_stats_.max_tick) recovery_stats_.max_tick = max_tick;
        if (batch_max_actor > recovery_stats_.max_actor_id) recovery_stats_.max_actor_id = batch_max_actor;
    }

    if (sync) {
        dirty_unsynced_ = false;
    } else {
        dirty_unsynced_ = true;
    }
    return true;
}

bool ActionLedger::FlushPendingLocked(bool sync, std::string* err) {
    if (pending_rows_.empty()) {
        if (sync && (dirty_unsynced_ || active_seg_write_fd_ >= 0)) {
            return SyncActiveVolumeLocked(err);
        }
        return true;
    }

    // Automatically split pending_rows_ into sub-batches whenever serialized size would
    // exceed kMaxBatchRawBytes (64 MiB), so large params never permanently jam Flush().
    while (!pending_rows_.empty()) {
        size_t chunk_count = 0;
        uint64_t est_bytes = 2ULL;  // actor_table_count
        for (size_t i = 0; i < pending_rows_.size(); ++i) {
            const uint64_t row_est = kMaxEncodedOverheadPerRow + pending_rows_[i].params.size();
            if (chunk_count > 0U && est_bytes + row_est > kMaxBatchRawBytes) {
                break;
            }
            est_bytes += row_est;
            ++chunk_count;
        }

        const bool is_last_chunk = (chunk_count == pending_rows_.size());
        const bool sync_chunk = sync && is_last_chunk;

        if (is_last_chunk) {
            if (!FlushSingleChunkLocked(pending_rows_, sync_chunk, err)) {
                return false;
            }
            pending_rows_.clear();
            pending_actors_.clear();
        } else {
            std::vector<ActionRecord> chunk(pending_rows_.begin(),
                                            pending_rows_.begin() + static_cast<std::ptrdiff_t>(chunk_count));
            if (!FlushSingleChunkLocked(chunk, sync_chunk, err)) {
                return false;
            }
            pending_rows_.erase(pending_rows_.begin(),
                                pending_rows_.begin() + static_cast<std::ptrdiff_t>(chunk_count));
            RebuildPendingActorsLocked();
        }
    }

    return true;
}

// ---- Read / Replay paths (pread, CRC-32C verified) ----

bool ActionLedger::ReadBatchRawLocked(const VolumeHandle& vol,
                                      const LedgerBatchIndexEntry& entry,
                                      LedgerBatchHeader& out_hdr,
                                      std::vector<uint8_t>& out_raw,
                                      std::string* err) const {
    if (entry.batch_len <= kLedgerBatchHeaderSize ||
        entry.batch_len > kLedgerBatchHeaderSize + kMaxBatchCompBytes) {
        SetErr(err, "invalid batch_len in index");
        return false;
    }
    std::vector<uint8_t> frame;
    try {
        frame.resize(entry.batch_len);
    } catch (const std::bad_alloc&) {
        SetErr(err, "out of memory allocating batch frame");
        return false;
    }
    if (!PreadExact(vol.read_fd, frame.data(), frame.size(), entry.offset, err)) {
        return false;
    }
    if (!DeserializeBatchHeader(frame.data(), out_hdr)) {
        SetErr(err, "corrupt LedgerBatchHeader on read");
        return false;
    }
    if (kLedgerBatchHeaderSize + out_hdr.comp_len != entry.batch_len ||
        out_hdr.row_count != entry.row_count) {
        SetErr(err, "batch header metadata mismatch with index entry");
        return false;
    }
    uint32_t crc = Crc32cInit();
    crc = Crc32cUpdate(crc, frame.data(), 24);
    crc = Crc32cUpdate(crc, frame.data() + kLedgerBatchHeaderSize, out_hdr.comp_len);
    if (Crc32cFinal(crc) != out_hdr.crc32) {
        SetErr(err, "batch CRC-32C verification failed on read");
        return false;
    }
    return DecompressBatch(out_hdr, frame.data() + kLedgerBatchHeaderSize, out_raw, err);
}

bool ActionLedger::ReplayRange(uint64_t from_tick,
                               uint64_t to_tick,
                               const std::function<bool(const ActionRecord&)>& cb,
                               std::string* err) const {
    if (!cb) {
        SetErr(err, "replay callback must not be null");
        return false;
    }

    std::vector<std::shared_ptr<VolumeHandle>> vols;
    {
        std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
        if (!is_open_.load(std::memory_order_acquire)) {
            SetErr(err, "ActionLedger is not open");
            return false;
        }
        vols.reserve(volume_order_.size());
        for (const auto& tag : volume_order_) {
            auto it = volumes_.find(tag);
            if (it != volumes_.end()) {
                vols.push_back(it->second);
            }
        }
    }

    std::vector<uint8_t> raw_buf;
    std::vector<ActionRecord> rows;

    for (const auto& vol : vols) {
        std::vector<LedgerBatchIndexEntry> entries;
        {
            std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
            if (vol->action_count == 0U || vol->max_tick < from_tick || vol->min_tick > to_tick) {
                continue;
            }
            entries = vol->batches;
        }
        for (const auto& ie : entries) {
            if (ie.last_tick < from_tick || ie.first_tick > to_tick) {
                continue;
            }
            LedgerBatchHeader bhdr{};
            if (!ReadBatchRawLocked(*vol, ie, bhdr, raw_buf, err)) {
                return false;
            }
            if (!DecodeBatchPayload(raw_buf.data(), raw_buf.size(), bhdr.row_count,
                                    bhdr.first_tick, rows, err)) {
                return false;
            }
            for (const auto& r : rows) {
                if (r.tick >= from_tick && r.tick <= to_tick) {
                    if (!cb(r)) {
                        return true;
                    }
                }
            }
        }
    }
    return true;
}

bool ActionLedger::ReplayForActors(uint64_t from_tick,
                                   uint64_t to_tick,
                                   const std::unordered_set<uint64_t>& actor_ids,
                                   const std::function<bool(const ActionRecord&)>& cb,
                                   std::string* err) const {
    if (!cb) {
        SetErr(err, "replay callback must not be null");
        return false;
    }

    std::vector<std::shared_ptr<VolumeHandle>> vols;
    {
        std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
        if (!is_open_.load(std::memory_order_acquire)) {
            SetErr(err, "ActionLedger is not open");
            return false;
        }
        if (actor_ids.empty()) {
            return true;
        }
        vols.reserve(volume_order_.size());
        for (const auto& tag : volume_order_) {
            auto it = volumes_.find(tag);
            if (it != volumes_.end()) {
                vols.push_back(it->second);
            }
        }
    }

    std::vector<uint8_t> raw_buf;
    std::vector<ActionRecord> rows;

    for (const auto& vol : vols) {
        std::vector<LedgerBatchIndexEntry> entries;
        {
            std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
            if (vol->action_count == 0U || vol->max_tick < from_tick || vol->min_tick > to_tick) {
                continue;
            }
            entries = vol->batches;
        }
        for (const auto& ie : entries) {
            if (ie.last_tick < from_tick || ie.first_tick > to_tick) {
                continue;
            }
            LedgerBatchHeader bhdr{};
            if (!ReadBatchRawLocked(*vol, ie, bhdr, raw_buf, err)) {
                return false;
            }
            // Post-decompression, pre-row-decode actor_table pruning.
            bool has_actor = false;
            if (!BatchPayloadContainsAnyActor(raw_buf.data(), raw_buf.size(),
                                              actor_ids, has_actor, err)) {
                return false;
            }
            if (!has_actor) {
                continue;
            }
            if (!DecodeBatchPayload(raw_buf.data(), raw_buf.size(), bhdr.row_count,
                                    bhdr.first_tick, rows, err)) {
                return false;
            }
            for (const auto& r : rows) {
                if (r.tick >= from_tick && r.tick <= to_tick &&
                    actor_ids.find(r.actor_id) != actor_ids.end()) {
                    if (!cb(r)) {
                        return true;
                    }
                }
            }
        }
    }
    return true;
}

bool ActionLedger::GetDailySummary(const std::string& date_tag,
                                   DailyVolumeSummary& out_summary,
                                   std::string* err) const {
    if (!IsValidDateTag(date_tag)) {
        SetErr(err, "invalid ISO date_tag: " + date_tag);
        return false;
    }
    std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
    if (!is_open_.load(std::memory_order_acquire)) {
        SetErr(err, "ActionLedger is not open");
        return false;
    }
    auto it = volumes_.find(date_tag);
    if (it == volumes_.end()) {
        SetErr(err, "volume not found: " + date_tag);
        return false;
    }
    const auto& vol = *it->second;
    out_summary.day_index = vol.header.day_index;
    out_summary.epoch_id = vol.header.epoch_id;
    out_summary.formula_version = vol.header.formula_version;
    out_summary.date_tag = vol.date_tag;
    out_summary.start_tick = (vol.action_count > 0U) ? vol.min_tick : vol.header.start_tick;
    out_summary.end_tick = (vol.action_count > 0U) ? vol.max_tick : vol.header.start_tick;
    out_summary.tick_count = (vol.action_count > 0U && out_summary.end_tick >= out_summary.start_tick)
                                 ? (out_summary.end_tick - out_summary.start_tick + 1ULL)
                                 : 0ULL;
    out_summary.action_count = vol.action_count;
    out_summary.batch_count = static_cast<uint32_t>(vol.batches.size());
    out_summary.ledger_crc32 = vol.agg_crc32;
    out_summary.snapshot_tick = 0ULL;
    out_summary.snapshot_hash64 = 0ULL;
    out_summary.seg_bytes = vol.seg_size;
    out_summary.idx_bytes = static_cast<uint64_t>(vol.batches.size()) * kLedgerBatchIndexEntrySize;
    return true;
}

std::vector<std::string> ActionLedger::ListVolumes() const {
    std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
    return volume_order_;
}

LedgerRecoveryStats ActionLedger::RecoveryStats() const {
    std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
    return recovery_stats_;
}

size_t ActionLedger::PendingRowCount() const {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    return pending_rows_.size();
}

uint32_t ActionLedger::EffectiveBatchFlushRows() const noexcept {
    std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
    return opts_.batch_flush_rows;
}

}  // namespace core
}  // namespace xyzt
