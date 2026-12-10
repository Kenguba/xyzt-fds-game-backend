#include "ActionLedger.h"

#include "Crc32c.h"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <unistd.h>
#include <zstd.h>

namespace xyzt {
namespace core {

namespace {

constexpr uint32_t kMaxBatchRawBytes = 64U * 1024U * 1024U;   // 64 MiB safety cap
constexpr uint32_t kMaxBatchCompBytes = 64U * 1024U * 1024U;  // 64 MiB safety cap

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
    if (out.row_count == 0U || out.raw_len == 0U || out.comp_len == 0U) {
        return false;
    }
    if (out.raw_len > kMaxBatchRawBytes || out.comp_len > kMaxBatchCompBytes) {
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
    SetErr(err, "unsupported batch codec");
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
        SetErr(err, "encoded columnar batch exceeds safety limit");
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
    if (raw == nullptr || raw_len < 2U || expected_rows == 0U) {
        SetErr(err, "invalid batch payload input");
        return false;
    }

    size_t pos = 0;
    const uint16_t actor_count = ReadU16LE(raw + pos);
    pos += 2U;
    if (pos + static_cast<size_t>(actor_count) * 8U > raw_len) {
        SetErr(err, "truncated actor_table");
        return false;
    }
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
            SetErr(err, "corrupt op_id_delta stream");
            return false;
        }
        cur_op_id = cur_op_id + static_cast<uint64_t>(dop);
        out_rows[i].op_id = cur_op_id;
    }

    // 4. local_actor_idx column
    if (pos + static_cast<size_t>(expected_rows) * 2U > raw_len) {
        SetErr(err, "truncated local_actor_idx column");
        return false;
    }
    for (uint32_t i = 0; i < expected_rows; ++i) {
        const uint16_t idx = ReadU16LE(raw + pos);
        pos += 2U;
        if (idx >= actor_count) {
            SetErr(err, "local_actor_idx out of bounds");
            return false;
        }
        out_rows[i].actor_id = actor_table[idx];
    }

    // 5. action_type column
    if (pos + static_cast<size_t>(expected_rows) * 2U > raw_len) {
        SetErr(err, "truncated action_type column");
        return false;
    }
    for (uint32_t i = 0; i < expected_rows; ++i) {
        out_rows[i].action_type = ReadU16LE(raw + pos);
        pos += 2U;
    }

    // 6. flags column
    if (pos + static_cast<size_t>(expected_rows) > raw_len) {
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
            SetErr(err, "corrupt params_len column");
            return false;
        }
    }

    // 8. params_bytes column
    for (uint32_t i = 0; i < expected_rows; ++i) {
        const uint64_t plen = param_lens[i];
        if (plen > raw_len - pos) {
            SetErr(err, "truncated params_bytes column");
            return false;
        }
        if (plen > 0U) {
            out_rows[i].params.assign(raw + pos, raw + pos + plen);
            pos += static_cast<size_t>(plen);
        }
    }

    if (pos != raw_len) {
        SetErr(err, "trailing unconsumed bytes in columnar batch payload");
        return false;
    }
    return true;
}

// ---- ActionLedger lifecycle ----

ActionLedger::~ActionLedger() {
    Close(true, nullptr);
}

bool ActionLedger::Open(const std::string& ledger_dir,
                        const ActionLedgerOptions& opts,
                        std::string* err) {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    std::unique_lock<std::shared_mutex> rwlock(rw_mutex_);

    if (is_open_) {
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

    ledger_dir_ = ledger_dir;
    opts_ = opts;
    if (opts_.batch_flush_rows == 0U) {
        opts_.batch_flush_rows = kDefaultLedgerBatchFlushRows;
    }
    recovery_stats_ = {};
    volume_order_.clear();
    volumes_.clear();
    active_date_tag_.clear();
    pending_rows_.clear();
    pending_actors_.clear();

    // Enumerate all *.seg files in chronological (lexicographical YYYY-MM-DD) order.
    DIR* dir = ::opendir(ledger_dir_.c_str());
    if (dir == nullptr) {
        SetErr(err, ErrnoMsg("opendir failed", errno));
        return false;
    }
    std::vector<std::string> date_tags;
    while (struct dirent* ent = ::readdir(dir)) {
        std::string name(ent->d_name);
        if (EndsWith(name, ".seg") && name.size() > 4U) {
            date_tags.push_back(name.substr(0, name.size() - 4U));
        }
    }
    ::closedir(dir);

    std::sort(date_tags.begin(), date_tags.end());
    for (const auto& tag : date_tags) {
        if (!LoadAndRecoverVolumeLocked(tag, err)) {
            volumes_.clear();
            volume_order_.clear();
            return false;
        }
    }

    is_open_ = true;
    return true;
}

bool ActionLedger::Close(bool flush_pending, std::string* err) {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    bool ok = true;
    if (is_open_ && flush_pending && !pending_rows_.empty()) {
        ok = FlushPendingLocked(true, err);
    }

    std::unique_lock<std::shared_mutex> rwlock(rw_mutex_);
    if (active_seg_write_fd_ >= 0) {
        ::close(active_seg_write_fd_);
        active_seg_write_fd_ = -1;
    }
    if (active_idx_write_fd_ >= 0) {
        ::close(active_idx_write_fd_);
        active_idx_write_fd_ = -1;
    }
    active_date_tag_.clear();
    pending_rows_.clear();
    pending_actors_.clear();
    volumes_.clear();
    volume_order_.clear();
    is_open_ = false;
    return ok;
}

bool ActionLedger::LoadAndRecoverVolumeLocked(const std::string& date_tag, std::string* err) {
    auto vol = std::make_shared<VolumeHandle>();
    vol->date_tag = date_tag;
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

    uint64_t offset = kLedgerVolumeHeaderSize;
    bool need_truncate = false;
    std::vector<uint8_t> comp_buf;
    std::vector<uint8_t> raw_buf;
    std::vector<ActionRecord> decoded_rows;

    while (offset < file_size) {
        if (file_size - offset < kLedgerBatchHeaderSize) {
            need_truncate = true;
            break;
        }
        uint8_t bhdr_buf[kLedgerBatchHeaderSize];
        if (!PreadExact(rw_fd, bhdr_buf, kLedgerBatchHeaderSize, offset, err)) {
            need_truncate = true;
            break;
        }
        LedgerBatchHeader bhdr{};
        if (!DeserializeBatchHeader(bhdr_buf, bhdr)) {
            need_truncate = true;
            break;
        }
        const uint64_t batch_total = static_cast<uint64_t>(kLedgerBatchHeaderSize) + bhdr.comp_len;
        if (offset + batch_total > file_size) {
            need_truncate = true;
            break;
        }

        comp_buf.resize(bhdr.comp_len);
        if (!PreadExact(rw_fd, comp_buf.data(), bhdr.comp_len, offset + kLedgerBatchHeaderSize, err)) {
            need_truncate = true;
            break;
        }

        // Verify CRC-32C of header[0..23] + payload
        uint32_t crc = Crc32cInit();
        crc = Crc32cUpdate(crc, bhdr_buf, 24);
        crc = Crc32cUpdate(crc, comp_buf.data(), comp_buf.size());
        if (Crc32cFinal(crc) != bhdr.crc32) {
            need_truncate = true;
            break;
        }

        // Decompress & structurally validate batch to reconstruct exact tick bounds & max_actor_id
        std::string dec_err;
        if (!DecompressBatch(bhdr, comp_buf.data(), raw_buf, &dec_err) ||
            !DecodeBatchPayload(raw_buf.data(), raw_buf.size(), bhdr.row_count,
                                bhdr.first_tick, decoded_rows, &dec_err)) {
            need_truncate = true;
            break;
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
        ::fdatasync(rw_fd);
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
        if (!RebuildIdxAtomicLocked(vol->idx_path, vol->batches, err)) {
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
                                          std::string* err) {
    const std::string tmp_path = idx_path + ".tmp";
    const int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        SetErr(err, ErrnoMsg("create idx.tmp failed", errno));
        return false;
    }
    std::vector<uint8_t> buf(entries.size() * kLedgerBatchIndexEntrySize);
    for (size_t i = 0; i < entries.size(); ++i) {
        SerializeIdxEntry(entries[i], buf.data() + i * kLedgerBatchIndexEntrySize);
    }
    bool ok = buf.empty() ? true : WriteAll(fd, buf.data(), buf.size(), err);
    if (ok && ::fdatasync(fd) != 0) {
        SetErr(err, ErrnoMsg("fdatasync idx.tmp failed", errno));
        ok = false;
    }
    ::close(fd);
    if (!ok) {
        ::unlink(tmp_path.c_str());
        return false;
    }
    if (::rename(tmp_path.c_str(), idx_path.c_str()) != 0) {
        SetErr(err, ErrnoMsg("rename idx.tmp failed", errno));
        ::unlink(tmp_path.c_str());
        return false;
    }
    return FsyncDirectory(ledger_dir_, err);
}

bool ActionLedger::EnsureActiveVolumeLocked(const std::string& date_tag,
                                            uint16_t day_index,
                                            uint64_t start_tick,
                                            std::string* err) {
    if (active_date_tag_ == date_tag && active_seg_write_fd_ >= 0 && active_idx_write_fd_ >= 0) {
        return true;
    }

    if (!pending_rows_.empty()) {
        if (!FlushPendingLocked(true, err)) {
            return false;
        }
    }

    if (active_seg_write_fd_ >= 0) {
        ::close(active_seg_write_fd_);
        active_seg_write_fd_ = -1;
    }
    if (active_idx_write_fd_ >= 0) {
        ::close(active_idx_write_fd_);
        active_idx_write_fd_ = -1;
    }

    std::shared_ptr<VolumeHandle> vol;
    {
        std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
        auto it = volumes_.find(date_tag);
        if (it != volumes_.end()) {
            vol = it->second;
        }
    }

    if (!vol) {
        vol = std::make_shared<VolumeHandle>();
        vol->date_tag = date_tag;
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

        const int sfd = ::open(vol->seg_path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (sfd < 0) {
            SetErr(err, ErrnoMsg("create seg failed: " + vol->seg_path, errno));
            return false;
        }
        if (!WriteAll(sfd, vhdr_buf, kLedgerVolumeHeaderSize, err) || ::fdatasync(sfd) != 0) {
            const int saved = errno;
            ::close(sfd);
            ::unlink(vol->seg_path.c_str());
            if (err != nullptr && err->empty()) {
                SetErr(err, ErrnoMsg("fdatasync new seg failed", saved));
            }
            return false;
        }
        ::close(sfd);

        const int ifd = ::open(vol->idx_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (ifd < 0) {
            SetErr(err, ErrnoMsg("create idx failed: " + vol->idx_path, errno));
            return false;
        }
        ::fdatasync(ifd);
        ::close(ifd);

        if (!FsyncDirectory(ledger_dir_, err)) {
            return false;
        }

        vol->seg_size = kLedgerVolumeHeaderSize;
        vol->read_fd = ::open(vol->seg_path.c_str(), O_RDONLY);
        if (vol->read_fd < 0) {
            SetErr(err, ErrnoMsg("open new seg read_fd failed", errno));
            return false;
        }

        std::unique_lock<std::shared_mutex> rwlock(rw_mutex_);
        volumes_.emplace(date_tag, vol);
        volume_order_.push_back(date_tag);
        std::sort(volume_order_.begin(), volume_order_.end());
    }

    active_seg_write_fd_ = ::open(vol->seg_path.c_str(), O_WRONLY | O_APPEND);
    if (active_seg_write_fd_ < 0) {
        SetErr(err, ErrnoMsg("open seg append fd failed", errno));
        return false;
    }
    active_idx_write_fd_ = ::open(vol->idx_path.c_str(), O_WRONLY | O_APPEND);
    if (active_idx_write_fd_ < 0) {
        ::close(active_seg_write_fd_);
        active_seg_write_fd_ = -1;
        SetErr(err, ErrnoMsg("open idx append fd failed", errno));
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
    if (!is_open_) {
        SetErr(err, "ActionLedger is not open");
        return false;
    }
    if (date_tag.empty()) {
        SetErr(err, "date_tag must not be empty");
        return false;
    }

    if (!EnsureActiveVolumeLocked(date_tag, day_index, rec.tick, err)) {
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
        return FlushPendingLocked(false, err);
    }
    return true;
}

bool ActionLedger::Flush(bool sync, std::string* err) {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    if (!is_open_) {
        SetErr(err, "ActionLedger is not open");
        return false;
    }
    return FlushPendingLocked(sync, err);
}

bool ActionLedger::FlushPendingLocked(bool sync, std::string* err) {
    if (pending_rows_.empty()) {
        if (sync && active_seg_write_fd_ >= 0 && active_idx_write_fd_ >= 0) {
            if (::fdatasync(active_seg_write_fd_) != 0 || ::fdatasync(active_idx_write_fd_) != 0) {
                SetErr(err, ErrnoMsg("fdatasync failed", errno));
                return false;
            }
        }
        return true;
    }

    std::vector<uint8_t> raw_payload;
    uint64_t first_tick = 0;
    uint64_t min_tick = 0;
    uint64_t max_tick = 0;
    if (!EncodeBatchPayload(pending_rows_, raw_payload, first_tick, min_tick, max_tick, err)) {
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
    bhdr.row_count = static_cast<uint32_t>(pending_rows_.size());
    bhdr.first_tick = first_tick;
    bhdr.raw_len = raw_len;
    bhdr.comp_len = comp_len;
    bhdr.reserved = 0U;

    uint8_t bhdr_buf[kLedgerBatchHeaderSize];
    SerializeBatchHeader(bhdr, disk_payload.data(), bhdr_buf);
    bhdr.crc32 = ReadU32LE(bhdr_buf + 24);

    // Combine header + payload into a single write buffer for atomic append.
    std::vector<uint8_t> frame;
    frame.reserve(kLedgerBatchHeaderSize + disk_payload.size());
    frame.insert(frame.end(), bhdr_buf, bhdr_buf + kLedgerBatchHeaderSize);
    frame.insert(frame.end(), disk_payload.begin(), disk_payload.end());

    std::shared_ptr<VolumeHandle> vol;
    {
        std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
        auto it = volumes_.find(active_date_tag_);
        if (it == volumes_.end()) {
            SetErr(err, "active volume handle missing");
            return false;
        }
        vol = it->second;
    }

    const uint64_t batch_offset = vol->seg_size;
    if (!WriteAll(active_seg_write_fd_, frame.data(), frame.size(), err)) {
        return false;
    }
    if (sync && ::fdatasync(active_seg_write_fd_) != 0) {
        SetErr(err, ErrnoMsg("fdatasync seg failed", errno));
        return false;
    }

    LedgerBatchIndexEntry ie{};
    ie.first_tick = min_tick;
    ie.last_tick = max_tick;
    ie.offset = batch_offset;
    ie.batch_len = static_cast<uint32_t>(frame.size());
    ie.row_count = bhdr.row_count;

    uint8_t ibuf[kLedgerBatchIndexEntrySize];
    SerializeIdxEntry(ie, ibuf);
    if (!WriteAll(active_idx_write_fd_, ibuf, kLedgerBatchIndexEntrySize, err)) {
        return false;
    }
    if (sync && ::fdatasync(active_idx_write_fd_) != 0) {
        SetErr(err, ErrnoMsg("fdatasync idx failed", errno));
        return false;
    }

    uint64_t batch_max_actor = 0;
    for (uint64_t aid : pending_actors_) {
        if (aid > batch_max_actor) batch_max_actor = aid;
    }

    {
        std::unique_lock<std::shared_mutex> rwlock(rw_mutex_);
        vol->seg_size += frame.size();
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

    pending_rows_.clear();
    pending_actors_.clear();
    return true;
}

// ---- Read / Replay paths (pread, CRC-32C verified) ----

bool ActionLedger::ReadBatchRawLocked(const VolumeHandle& vol,
                                      const LedgerBatchIndexEntry& entry,
                                      LedgerBatchHeader& out_hdr,
                                      std::vector<uint8_t>& out_raw,
                                      std::string* err) const {
    if (entry.batch_len <= kLedgerBatchHeaderSize) {
        SetErr(err, "invalid batch_len in index");
        return false;
    }
    std::vector<uint8_t> frame(entry.batch_len);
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
        if (!is_open_) {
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
    if (actor_ids.empty()) {
        return true;
    }

    std::vector<std::shared_ptr<VolumeHandle>> vols;
    {
        std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
        if (!is_open_) {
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
            // Fast batch-level actor_table pruning before decoding all N rows.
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
    std::shared_lock<std::shared_mutex> rlock(rw_mutex_);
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
    out_summary.action_count = vol.action_count;
    out_summary.batch_count = static_cast<uint32_t>(vol.batches.size());
    out_summary.ledger_crc32 = vol.agg_crc32;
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

}  // namespace core
}  // namespace xyzt
