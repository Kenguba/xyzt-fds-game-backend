#include "ChunkStore.h"

#include "Crc32c.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>

namespace xyzt {
namespace core {

namespace {

constexpr uint32_t kManifestFooterMagic = 0x464E4D45U;          // "EMNF" in LE
constexpr uint32_t kMaxChunkPayloadBytes = 64U * 1024U * 1024U; // 64 MiB safety cap

inline void SetErr(std::string* err, const std::string& msg) {
    if (err != nullptr) {
        *err = msg;
    }
}

inline std::string ErrnoMsg(const std::string& prefix, int errnum) {
    return prefix + ": " + std::strerror(errnum);
}

inline void WriteU16LE(uint8_t* dst, uint16_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFU);
    dst[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
}

inline void WriteU32LE(uint8_t* dst, uint32_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFU);
    dst[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    dst[2] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    dst[3] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
}

inline void WriteU64LE(uint8_t* dst, uint64_t v) noexcept {
    WriteU32LE(dst, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    WriteU32LE(dst + 4, static_cast<uint32_t>(v >> 32U));
}

inline uint16_t ReadU16LE(const uint8_t* src) noexcept {
    return static_cast<uint16_t>(src[0]) |
           (static_cast<uint16_t>(src[1]) << 8U);
}

inline uint32_t ReadU32LE(const uint8_t* src) noexcept {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8U) |
           (static_cast<uint32_t>(src[2]) << 16U) |
           (static_cast<uint32_t>(src[3]) << 24U);
}

inline uint64_t ReadU64LE(const uint8_t* src) noexcept {
    return static_cast<uint64_t>(ReadU32LE(src)) |
           (static_cast<uint64_t>(ReadU32LE(src + 4)) << 32U);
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
            SetErr(err, "pread unexpected EOF (short read)");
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

bool GetFileSize(int fd, uint64_t& out_size, std::string* err) {
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        SetErr(err, ErrnoMsg("fstat failed", errno));
        return false;
    }
    out_size = static_cast<uint64_t>(st.st_size);
    return true;
}

void EncodeSegmentHeader(const SegmentHeader& hdr, uint8_t out[kSegmentHeaderSize]) noexcept {
    std::memcpy(out, hdr.magic, 4);
    WriteU16LE(out + 4, hdr.version);
    WriteU16LE(out + 6, hdr.flags);
    WriteU32LE(out + 8, hdr.map_id);
    WriteU32LE(out + 12, hdr.file_id);
    WriteU64LE(out + 16, hdr.created_tick);
    WriteU32LE(out + 24, hdr.reserved);
    const uint32_t crc = Crc32c(out, 28);
    WriteU32LE(out + 28, crc);
}

bool DecodeAndVerifySegmentHeader(const uint8_t buf[kSegmentHeaderSize],
                                  uint32_t expected_map_id,
                                  uint32_t expected_file_id,
                                  SegmentHeader& out,
                                  std::string* err) {
    std::memcpy(out.magic, buf, 4);
    out.version = ReadU16LE(buf + 4);
    out.flags = ReadU16LE(buf + 6);
    out.map_id = ReadU32LE(buf + 8);
    out.file_id = ReadU32LE(buf + 12);
    out.created_tick = ReadU64LE(buf + 16);
    out.reserved = ReadU32LE(buf + 24);
    out.header_crc32 = ReadU32LE(buf + 28);

    if (std::memcmp(out.magic, "XCHK", 4) != 0) {
        SetErr(err, "SegmentHeader bad magic");
        return false;
    }
    if (out.version != kChunkStoreFormatVersion) {
        SetErr(err, "SegmentHeader unsupported version");
        return false;
    }
    if (out.map_id != expected_map_id || out.file_id != expected_file_id) {
        SetErr(err, "SegmentHeader map_id/file_id mismatch");
        return false;
    }
    const uint32_t computed = Crc32c(buf, 28);
    if (computed != out.header_crc32) {
        SetErr(err, "SegmentHeader CRC-32C mismatch");
        return false;
    }
    return true;
}

void EncodeRecordHeader(const ChunkRecordHeader& hdr, uint8_t out[kChunkRecordHeaderSize]) noexcept {
    WriteU16LE(out + 0, hdr.magic_flags);
    WriteU16LE(out + 2, hdr.codec);
    WriteU32LE(out + 4, hdr.payload_len);
    WriteU64LE(out + 8, hdr.chunk_key);
    WriteU64LE(out + 16, hdr.base_t);
    WriteU32LE(out + 24, hdr.crc32);
    WriteU32LE(out + 28, hdr.reserved);
}

void DecodeRecordHeader(const uint8_t buf[kChunkRecordHeaderSize], ChunkRecordHeader& out) noexcept {
    out.magic_flags = ReadU16LE(buf + 0);
    out.codec = ReadU16LE(buf + 2);
    out.payload_len = ReadU32LE(buf + 4);
    out.chunk_key = ReadU64LE(buf + 8);
    out.base_t = ReadU64LE(buf + 16);
    out.crc32 = ReadU32LE(buf + 24);
    out.reserved = ReadU32LE(buf + 28);
}

void EncodeHintEntry(const HintEntry& e, uint8_t out[kHintEntrySize]) noexcept {
    WriteU64LE(out + 0, e.chunk_key);
    WriteU64LE(out + 8, e.offset);
    WriteU32LE(out + 16, e.record_len);
    WriteU32LE(out + 20, e.payload_len);
    WriteU64LE(out + 24, e.base_t);
}

void DecodeHintEntry(const uint8_t buf[kHintEntrySize], HintEntry& out) noexcept {
    out.chunk_key = ReadU64LE(buf + 0);
    out.offset = ReadU64LE(buf + 8);
    out.record_len = ReadU32LE(buf + 16);
    out.payload_len = ReadU32LE(buf + 20);
    out.base_t = ReadU64LE(buf + 24);
}

bool HintEntryEqual(const HintEntry& a, const HintEntry& b) noexcept {
    return a.chunk_key == b.chunk_key &&
           a.offset == b.offset &&
           a.record_len == b.record_len &&
           a.payload_len == b.payload_len &&
           a.base_t == b.base_t;
}

bool AtomicWriteFile(const std::string& target_path,
                     const std::string& dir_path,
                     const uint8_t* data,
                     size_t len,
                     std::string* err) {
    const std::string tmp_path = target_path + ".tmp";
    const int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        SetErr(err, ErrnoMsg("open tmp file failed: " + tmp_path, errno));
        return false;
    }
    bool ok = WriteAll(fd, data, len, err);
    if (ok && ::fdatasync(fd) != 0) {
        SetErr(err, ErrnoMsg("fdatasync tmp file failed: " + tmp_path, errno));
        ok = false;
    }
    ::close(fd);
    if (!ok) {
        ::unlink(tmp_path.c_str());
        return false;
    }
    if (::rename(tmp_path.c_str(), target_path.c_str()) != 0) {
        SetErr(err, ErrnoMsg("rename tmp file failed: " + target_path, errno));
        ::unlink(tmp_path.c_str());
        return false;
    }
    return FsyncDirectory(dir_path, err);
}

bool EndsWith(const std::string& s, const char* suffix) noexcept {
    const size_t slen = std::strlen(suffix);
    return s.size() >= slen && s.compare(s.size() - slen, slen, suffix) == 0;
}

bool StartsWith(const std::string& s, const char* prefix) noexcept {
    const size_t plen = std::strlen(prefix);
    return s.size() >= plen && s.compare(0, plen, prefix) == 0;
}

}  // namespace

// ---- ChunkKeyIndex ----

ChunkKeyIndex::ChunkKeyIndex(size_t initial_capacity) {
    size_t cap = 64;
    while (cap < initial_capacity) {
        cap <<= 1U;
    }
    slots_.resize(cap);
}

uint64_t ChunkKeyIndex::SplitMix64(uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

void ChunkKeyIndex::Clear() noexcept {
    for (auto& s : slots_) {
        s = ChunkIndexSlot{};
    }
    live_count_ = 0;
    tombstone_count_ = 0;
}

void ChunkKeyIndex::Rehash(size_t new_capacity) {
    std::vector<ChunkIndexSlot> old = std::move(slots_);
    slots_.assign(new_capacity, ChunkIndexSlot{});
    live_count_ = 0;
    tombstone_count_ = 0;

    const size_t mask = new_capacity - 1U;
    for (const auto& s : old) {
        if (s.offset == 0U || s.record_len == 0U) {
            continue;
        }
        size_t idx = static_cast<size_t>(SplitMix64(s.chunk_key)) & mask;
        while (slots_[idx].offset != 0U) {
            idx = (idx + 1U) & mask;
        }
        slots_[idx] = s;
        ++live_count_;
    }
}

bool ChunkKeyIndex::Find(uint64_t chunk_key, ChunkIndexSlot& out_slot) const noexcept {
    if (slots_.empty() || live_count_ == 0U) {
        return false;
    }
    const size_t mask = slots_.size() - 1U;
    size_t idx = static_cast<size_t>(SplitMix64(chunk_key)) & mask;
    for (size_t probe = 0; probe < slots_.size(); ++probe) {
        const auto& s = slots_[idx];
        if (s.offset == 0U) {
            return false;
        }
        if (s.record_len != 0U && s.chunk_key == chunk_key) {
            out_slot = s;
            return true;
        }
        idx = (idx + 1U) & mask;
    }
    return false;
}

bool ChunkKeyIndex::Upsert(const ChunkIndexSlot& slot, ChunkIndexSlot* out_prev) {
    if (slots_.empty()) {
        slots_.resize(64);
    }
    if ((live_count_ + tombstone_count_ + 1U) * 4U >= slots_.size() * 3U) {
        const size_t next_cap = (live_count_ * 2U >= slots_.size()) ? (slots_.size() * 2U) : slots_.size();
        Rehash(next_cap);
    }

    const size_t mask = slots_.size() - 1U;
    size_t idx = static_cast<size_t>(SplitMix64(slot.chunk_key)) & mask;
    size_t first_tombstone = slots_.size();

    while (true) {
        auto& cur = slots_[idx];
        if (cur.offset == 0U) {
            if (first_tombstone != slots_.size()) {
                slots_[first_tombstone] = slot;
                --tombstone_count_;
            } else {
                cur = slot;
            }
            ++live_count_;
            return false;
        }
        if (cur.record_len == 0U) {
            if (first_tombstone == slots_.size()) {
                first_tombstone = idx;
            }
        } else if (cur.chunk_key == slot.chunk_key) {
            if (out_prev != nullptr) {
                *out_prev = cur;
            }
            cur = slot;
            return true;
        }
        idx = (idx + 1U) & mask;
    }
}

bool ChunkKeyIndex::Erase(uint64_t chunk_key, ChunkIndexSlot* out_prev) noexcept {
    if (slots_.empty() || live_count_ == 0U) {
        return false;
    }
    const size_t mask = slots_.size() - 1U;
    size_t idx = static_cast<size_t>(SplitMix64(chunk_key)) & mask;
    for (size_t probe = 0; probe < slots_.size(); ++probe) {
        auto& cur = slots_[idx];
        if (cur.offset == 0U) {
            return false;
        }
        if (cur.record_len != 0U && cur.chunk_key == chunk_key) {
            if (out_prev != nullptr) {
                *out_prev = cur;
            }
            cur.record_len = 0U;  // mark tombstone; offset stays non-zero
            --live_count_;
            ++tombstone_count_;
            return true;
        }
        idx = (idx + 1U) & mask;
    }
    return false;
}

// ---- ChunkStore::SegmentHandle ----

ChunkStore::SegmentHandle::~SegmentHandle() {
    if (read_fd >= 0) {
        ::close(read_fd);
        read_fd = -1;
    }
    if (unlink_on_close) {
        if (!chk_path.empty()) {
            ::unlink(chk_path.c_str());
        }
        if (!hint_path.empty()) {
            ::unlink(hint_path.c_str());
        }
    }
}

// ---- ChunkStore ----

ChunkStore::~ChunkStore() {
    Close();
}

std::string ChunkStore::SegmentChkName(uint32_t file_id) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "seg_%06u.chk", file_id);
    return std::string(buf);
}

std::string ChunkStore::SegmentHintName(uint32_t file_id) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "seg_%06u.hint", file_id);
    return std::string(buf);
}

void ChunkStore::Close() {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    std::unique_lock<std::shared_mutex> lock(rw_mutex_);
    if (hot_chk_write_fd_ >= 0) {
        ::close(hot_chk_write_fd_);
        hot_chk_write_fd_ = -1;
    }
    if (hot_hint_write_fd_ >= 0) {
        ::close(hot_hint_write_fd_);
        hot_hint_write_fd_ = -1;
    }
    segments_.clear();
    segment_order_.clear();
    index_.Clear();
    total_chk_bytes_ = 0;
    live_record_bytes_ = 0;
    max_base_t_ = 0;
    is_open_ = false;
}

bool ChunkStore::Open(const std::string& world_dir,
                      uint32_t map_id,
                      uint64_t initial_tick,
                      std::string* err) {
    Close();
    std::lock_guard<std::mutex> wlock(write_mutex_);
    std::unique_lock<std::shared_mutex> lock(rw_mutex_);

    if (!EnsureDirectory(world_dir, err)) {
        return false;
    }

    world_dir_ = world_dir;
    map_id_ = map_id;
    recovery_stats_ = ChunkStoreRecoveryStats{};
    manifest_seq_ = 0;
    active_hot_file_id_ = 0;
    next_file_id_ = 1;
    total_chk_bytes_ = 0;
    live_record_bytes_ = 0;
    max_base_t_ = 0;
    index_ = ChunkKeyIndex(256);

    const std::string manifest_path = world_dir_ + "/MANIFEST";
    struct stat st{};
    const bool has_manifest = (::stat(manifest_path.c_str(), &st) == 0);

    if (!has_manifest) {
        std::vector<ManifestSegmentEntry> empty_entries;
        if (!CleanOrphanFilesLocked(empty_entries, err)) {
            return false;
        }
        if (!CreateNewHotSegmentLocked(1U, initial_tick, err)) {
            return false;
        }
        if (!WriteManifestLocked(err)) {
            return false;
        }
        recovery_stats_.loaded_segments = 1U;
        is_open_ = true;
        return true;
    }

    std::vector<ManifestSegmentEntry> entries;
    uint64_t seq = 0;
    uint32_t active_id = 0;
    if (!LoadManifestLocked(entries, seq, active_id, err)) {
        return false;
    }
    manifest_seq_ = seq;
    active_hot_file_id_ = active_id;

    if (!CleanOrphanFilesLocked(entries, err)) {
        return false;
    }

    uint32_t max_fid = 0;
    bool found_active_hot = false;
    for (const auto& entry : entries) {
        if (entry.file_id > max_fid) {
            max_fid = entry.file_id;
        }
        const bool is_active = (entry.file_id == active_hot_file_id_ &&
                                entry.seg_type == kSegmentTypeHotAppend);
        if (is_active) {
            found_active_hot = true;
        }
        if (!ValidateAndRecoverSegmentLocked(entry, is_active, err)) {
            return false;
        }
        ++recovery_stats_.loaded_segments;
    }

    next_file_id_ = max_fid + 1U;

    if (!found_active_hot) {
        if (!CreateNewHotSegmentLocked(next_file_id_++, initial_tick, err)) {
            return false;
        }
        if (!WriteManifestLocked(err)) {
            return false;
        }
    }

    is_open_ = true;
    return true;
}

bool ChunkStore::LoadManifestLocked(std::vector<ManifestSegmentEntry>& out_entries,
                                    uint64_t& out_seq,
                                    uint32_t& out_active_hot_id,
                                    std::string* err) {
    const std::string path = world_dir_ + "/MANIFEST";
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        SetErr(err, ErrnoMsg("open MANIFEST failed", errno));
        return false;
    }

    uint64_t fsize = 0;
    if (!GetFileSize(fd, fsize, err)) {
        ::close(fd);
        return false;
    }
    if (fsize < kManifestHeaderSize + kManifestFooterSize) {
        ::close(fd);
        SetErr(err, "MANIFEST file too small");
        return false;
    }

    std::vector<uint8_t> buf(static_cast<size_t>(fsize));
    const bool ok = PreadExact(fd, buf.data(), buf.size(), 0, err);
    ::close(fd);
    if (!ok) {
        return false;
    }

    if (std::memcmp(buf.data(), "XMNF", 4) != 0) {
        SetErr(err, "MANIFEST bad header magic");
        return false;
    }
    const uint16_t version = ReadU16LE(buf.data() + 4);
    const uint32_t map_id = ReadU32LE(buf.data() + 8);
    const uint32_t seg_count = ReadU32LE(buf.data() + 12);
    const uint64_t manifest_seq = ReadU64LE(buf.data() + 16);
    const uint32_t active_hot = ReadU32LE(buf.data() + 24);
    const uint32_t hdr_crc = ReadU32LE(buf.data() + 28);

    if (version != kChunkStoreFormatVersion) {
        SetErr(err, "MANIFEST unsupported version");
        return false;
    }
    if (map_id != map_id_) {
        SetErr(err, "MANIFEST map_id mismatch");
        return false;
    }
    if (Crc32c(buf.data(), 28) != hdr_crc) {
        SetErr(err, "MANIFEST header CRC-32C mismatch");
        return false;
    }

    const uint64_t expected_size =
        static_cast<uint64_t>(kManifestHeaderSize) +
        static_cast<uint64_t>(seg_count) * kManifestEntrySize +
        static_cast<uint64_t>(kManifestFooterSize);
    if (fsize != expected_size) {
        SetErr(err, "MANIFEST exact file size mismatch");
        return false;
    }

    const uint8_t* entries_ptr = buf.data() + kManifestHeaderSize;
    const size_t entries_bytes = static_cast<size_t>(seg_count) * kManifestEntrySize;
    const uint8_t* footer_ptr = entries_ptr + entries_bytes;

    const uint32_t entries_crc = ReadU32LE(footer_ptr);
    const uint32_t footer_magic = ReadU32LE(footer_ptr + 4);
    if (footer_magic != kManifestFooterMagic) {
        SetErr(err, "MANIFEST bad footer magic");
        return false;
    }
    if (Crc32c(entries_ptr, entries_bytes) != entries_crc) {
        SetErr(err, "MANIFEST entries CRC-32C mismatch");
        return false;
    }

    out_entries.resize(seg_count);
    for (uint32_t i = 0; i < seg_count; ++i) {
        const uint8_t* e = entries_ptr + static_cast<size_t>(i) * kManifestEntrySize;
        out_entries[i].file_id = ReadU32LE(e + 0);
        out_entries[i].seg_type = ReadU16LE(e + 4);
        out_entries[i].flags = ReadU16LE(e + 6);
        out_entries[i].min_base_t = ReadU64LE(e + 8);
        out_entries[i].max_base_t = ReadU64LE(e + 16);
    }
    out_seq = manifest_seq;
    out_active_hot_id = active_hot;
    return true;
}

bool ChunkStore::WriteManifestLocked(std::string* err) {
    ++manifest_seq_;
    const uint32_t seg_count = static_cast<uint32_t>(segment_order_.size());
    const size_t entries_bytes = static_cast<size_t>(seg_count) * kManifestEntrySize;
    std::vector<uint8_t> buf(kManifestHeaderSize + entries_bytes + kManifestFooterSize, 0U);

    // Header (32 B)
    std::memcpy(buf.data(), "XMNF", 4);
    WriteU16LE(buf.data() + 4, kChunkStoreFormatVersion);
    WriteU16LE(buf.data() + 6, 0U);
    WriteU32LE(buf.data() + 8, map_id_);
    WriteU32LE(buf.data() + 12, seg_count);
    WriteU64LE(buf.data() + 16, manifest_seq_);
    WriteU32LE(buf.data() + 24, active_hot_file_id_);
    WriteU32LE(buf.data() + 28, Crc32c(buf.data(), 28));

    // Entries (M * 24 B)
    uint8_t* entries_ptr = buf.data() + kManifestHeaderSize;
    for (uint32_t i = 0; i < seg_count; ++i) {
        const auto& seg = segments_.at(segment_order_[i]);
        uint8_t* e = entries_ptr + static_cast<size_t>(i) * kManifestEntrySize;
        WriteU32LE(e + 0, seg->file_id);
        WriteU16LE(e + 4, seg->seg_type);
        WriteU16LE(e + 6, 0U);
        WriteU64LE(e + 8, seg->min_base_t);
        WriteU64LE(e + 16, seg->max_base_t);
    }

    // Footer (8 B)
    uint8_t* footer_ptr = entries_ptr + entries_bytes;
    WriteU32LE(footer_ptr + 0, Crc32c(entries_ptr, entries_bytes));
    WriteU32LE(footer_ptr + 4, kManifestFooterMagic);

    return AtomicWriteFile(world_dir_ + "/MANIFEST", world_dir_, buf.data(), buf.size(), err);
}

bool ChunkStore::CleanOrphanFilesLocked(const std::vector<ManifestSegmentEntry>& valid_entries,
                                        std::string* err) {
    std::unordered_set<std::string> keep;
    keep.insert("MANIFEST");
    for (const auto& e : valid_entries) {
        keep.insert(SegmentChkName(e.file_id));
        keep.insert(SegmentHintName(e.file_id));
    }

    DIR* dir = ::opendir(world_dir_.c_str());
    if (dir == nullptr) {
        SetErr(err, ErrnoMsg("opendir failed", errno));
        return false;
    }

    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        const std::string name(ent->d_name);
        if (name == "." || name == "..") {
            continue;
        }
        const bool managed =
            (StartsWith(name, "seg_") && (EndsWith(name, ".chk") || EndsWith(name, ".hint"))) ||
            EndsWith(name, ".tmp");
        if (managed && keep.find(name) == keep.end()) {
            const std::string full = world_dir_ + "/" + name;
            if (::unlink(full.c_str()) == 0) {
                ++recovery_stats_.cleaned_orphans;
            }
        }
    }
    ::closedir(dir);
    return true;
}

bool ChunkStore::CreateNewHotSegmentLocked(uint32_t file_id,
                                           uint64_t created_tick,
                                           std::string* err) {
    if (hot_chk_write_fd_ >= 0) {
        ::fdatasync(hot_chk_write_fd_);
        ::close(hot_chk_write_fd_);
        hot_chk_write_fd_ = -1;
    }
    if (hot_hint_write_fd_ >= 0) {
        ::fdatasync(hot_hint_write_fd_);
        ::close(hot_hint_write_fd_);
        hot_hint_write_fd_ = -1;
    }

    const std::string chk_path = world_dir_ + "/" + SegmentChkName(file_id);
    const std::string hint_path = world_dir_ + "/" + SegmentHintName(file_id);

    const int chk_wfd = ::open(chk_path.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (chk_wfd < 0) {
        SetErr(err, ErrnoMsg("create hot .chk failed", errno));
        return false;
    }

    SegmentHeader hdr{};
    std::memcpy(hdr.magic, "XCHK", 4);
    hdr.version = kChunkStoreFormatVersion;
    hdr.flags = 0U;  // HOT_APPEND
    hdr.map_id = map_id_;
    hdr.file_id = file_id;
    hdr.created_tick = created_tick;
    hdr.reserved = 0U;
    uint8_t raw_hdr[kSegmentHeaderSize];
    EncodeSegmentHeader(hdr, raw_hdr);

    if (!WriteAll(chk_wfd, raw_hdr, kSegmentHeaderSize, err) || ::fdatasync(chk_wfd) != 0) {
        ::close(chk_wfd);
        return false;
    }

    const int hint_wfd = ::open(hint_path.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (hint_wfd < 0) {
        ::close(chk_wfd);
        SetErr(err, ErrnoMsg("create hot .hint failed", errno));
        return false;
    }
    ::fdatasync(hint_wfd);

    const int read_fd = ::open(chk_path.c_str(), O_RDONLY);
    if (read_fd < 0) {
        ::close(chk_wfd);
        ::close(hint_wfd);
        SetErr(err, ErrnoMsg("open hot .chk readonly failed", errno));
        return false;
    }

    auto handle = std::make_shared<SegmentHandle>();
    handle->file_id = file_id;
    handle->seg_type = kSegmentTypeHotAppend;
    handle->created_tick = created_tick;
    handle->min_base_t = 0;
    handle->max_base_t = 0;
    handle->file_size = kSegmentHeaderSize;
    handle->read_fd = read_fd;
    handle->chk_path = chk_path;
    handle->hint_path = hint_path;

    segments_[file_id] = handle;
    segment_order_.push_back(file_id);
    active_hot_file_id_ = file_id;
    if (file_id >= next_file_id_) {
        next_file_id_ = file_id + 1U;
    }
    hot_chk_write_fd_ = chk_wfd;
    hot_hint_write_fd_ = hint_wfd;
    total_chk_bytes_ += kSegmentHeaderSize;

    return FsyncDirectory(world_dir_, err);
}

bool ChunkStore::ValidateAndRecoverSegmentLocked(const ManifestSegmentEntry& entry,
                                                 bool is_active_hot,
                                                 std::string* err) {
    const std::string chk_path = world_dir_ + "/" + SegmentChkName(entry.file_id);
    const std::string hint_path = world_dir_ + "/" + SegmentHintName(entry.file_id);

    int chk_fd = ::open(chk_path.c_str(), is_active_hot ? O_RDWR : O_RDONLY);
    if (chk_fd < 0) {
        SetErr(err, ErrnoMsg("open segment .chk failed: " + chk_path, errno));
        return false;
    }

    auto close_chk_fd = [&]() {
        if (chk_fd >= 0) {
            ::close(chk_fd);
            chk_fd = -1;
        }
    };

    uint64_t chk_size = 0;
    if (!GetFileSize(chk_fd, chk_size, err)) {
        close_chk_fd();
        return false;
    }
    if (chk_size < kSegmentHeaderSize) {
        close_chk_fd();
        SetErr(err, "segment .chk smaller than 32-byte header: " + chk_path);
        return false;
    }

    uint8_t raw_hdr[kSegmentHeaderSize];
    if (!PreadExact(chk_fd, raw_hdr, kSegmentHeaderSize, 0, err)) {
        close_chk_fd();
        return false;
    }
    SegmentHeader seg_hdr{};
    if (!DecodeAndVerifySegmentHeader(raw_hdr, map_id_, entry.file_id, seg_hdr, err)) {
        close_chk_fd();
        return false;
    }

    auto scan_chk_records = [&](std::vector<HintEntry>& out_hints, uint64_t& out_valid_end) -> bool {
        out_hints.clear();
        uint64_t off = kSegmentHeaderSize;
        std::vector<uint8_t> payload_buf;

        while (off < chk_size) {
            if (chk_size - off < kChunkRecordHeaderSize) {
                break;
            }
            uint8_t rh_raw[kChunkRecordHeaderSize];
            if (!PreadExact(chk_fd, rh_raw, kChunkRecordHeaderSize, off, err)) {
                return false;
            }
            ChunkRecordHeader rh{};
            DecodeRecordHeader(rh_raw, rh);

            const uint8_t magic = static_cast<uint8_t>(rh.magic_flags >> 8U);
            const bool is_tombstone = ((rh.magic_flags & kRecordFlagTombstone) != 0U);
            if (magic != kRecordMagicByte || rh.codec != kRecordCodecRaw ||
                rh.payload_len > kMaxChunkPayloadBytes) {
                break;
            }
            if (is_tombstone && rh.payload_len != 0U) {
                break;
            }
            const uint64_t rec_len = static_cast<uint64_t>(kChunkRecordHeaderSize) + rh.payload_len;
            if (off + rec_len > chk_size) {
                break;
            }

            uint32_t crc = Crc32cInit();
            crc = Crc32cUpdate(crc, rh_raw, 24);
            if (rh.payload_len > 0U) {
                payload_buf.resize(rh.payload_len);
                if (!PreadExact(chk_fd, payload_buf.data(), rh.payload_len,
                                off + kChunkRecordHeaderSize, err)) {
                    return false;
                }
                crc = Crc32cUpdate(crc, payload_buf.data(), rh.payload_len);
            }
            if (Crc32cFinal(crc) != rh.crc32) {
                break;
            }

            HintEntry he{};
            he.chunk_key = rh.chunk_key;
            he.offset = off;
            he.record_len = static_cast<uint32_t>(rec_len);
            he.payload_len = rh.payload_len;
            he.base_t = rh.base_t;
            out_hints.push_back(he);
            off += rec_len;
        }
        out_valid_end = off;
        return true;
    };

    uint64_t valid_chk_size = chk_size;
    std::vector<HintEntry> hints;
    bool scanned_chk = false;

    if (entry.seg_type == kSegmentTypeHotAppend) {
        if (!scan_chk_records(hints, valid_chk_size)) {
            close_chk_fd();
            return false;
        }
        scanned_chk = true;
        if (valid_chk_size < chk_size) {
            if (!is_active_hot) {
                close_chk_fd();
                const int rw_fd = ::open(chk_path.c_str(), O_RDWR);
                if (rw_fd < 0) {
                    SetErr(err, ErrnoMsg("reopen hot segment for truncate failed", errno));
                    return false;
                }
                if (::ftruncate(rw_fd, static_cast<off_t>(valid_chk_size)) != 0 ||
                    ::fdatasync(rw_fd) != 0) {
                    const int saved = errno;
                    ::close(rw_fd);
                    SetErr(err, ErrnoMsg("ftruncate hot segment failed", saved));
                    return false;
                }
                ::close(rw_fd);
                chk_fd = ::open(chk_path.c_str(), O_RDONLY);
                if (chk_fd < 0) {
                    SetErr(err, ErrnoMsg("reopen truncated hot segment readonly failed", errno));
                    return false;
                }
            } else {
                if (::ftruncate(chk_fd, static_cast<off_t>(valid_chk_size)) != 0 ||
                    ::fdatasync(chk_fd) != 0) {
                    const int saved = errno;
                    close_chk_fd();
                    SetErr(err, ErrnoMsg("ftruncate active hot segment failed", saved));
                    return false;
                }
            }
            recovery_stats_.truncated_bytes += (chk_size - valid_chk_size);
            chk_size = valid_chk_size;
        }
    }

    // Validate .hint against .chk (.chk is sole Source of Truth).
    bool hint_ok = false;
    std::vector<HintEntry> disk_hints;
    {
        const int hfd = ::open(hint_path.c_str(), O_RDONLY);
        if (hfd >= 0) {
            uint64_t hsize = 0;
            if (GetFileSize(hfd, hsize, nullptr) && (hsize % kHintEntrySize == 0U)) {
                const size_t count = static_cast<size_t>(hsize / kHintEntrySize);
                std::vector<uint8_t> hbuf(static_cast<size_t>(hsize));
                if (hsize == 0 || PreadExact(hfd, hbuf.data(), hbuf.size(), 0, nullptr)) {
                    disk_hints.resize(count);
                    for (size_t i = 0; i < count; ++i) {
                        DecodeHintEntry(hbuf.data() + i * kHintEntrySize, disk_hints[i]);
                    }
                    if (scanned_chk) {
                        if (disk_hints.size() == hints.size()) {
                            hint_ok = true;
                            for (size_t i = 0; i < hints.size(); ++i) {
                                if (!HintEntryEqual(disk_hints[i], hints[i])) {
                                    hint_ok = false;
                                    break;
                                }
                            }
                        }
                    } else if (valid_chk_size == kSegmentHeaderSize) {
                        hint_ok = (count == 0);
                    } else if (count > 0) {
                        const HintEntry& last = disk_hints.back();
                        if (last.offset + last.record_len == valid_chk_size) {
                            uint8_t last_rh_raw[kChunkRecordHeaderSize];
                            if (PreadExact(chk_fd, last_rh_raw, kChunkRecordHeaderSize, last.offset, nullptr)) {
                                ChunkRecordHeader lrh{};
                                DecodeRecordHeader(last_rh_raw, lrh);
                                const uint8_t magic = static_cast<uint8_t>(lrh.magic_flags >> 8U);
                                if (magic == kRecordMagicByte &&
                                    lrh.chunk_key == last.chunk_key &&
                                    lrh.base_t == last.base_t &&
                                    lrh.payload_len == last.payload_len &&
                                    static_cast<uint32_t>(kChunkRecordHeaderSize + lrh.payload_len) == last.record_len) {
                                    hint_ok = true;
                                }
                            }
                        }
                    }
                }
            }
            ::close(hfd);
        }
    }

    if (!hint_ok) {
        if (!scanned_chk) {
            if (!scan_chk_records(hints, valid_chk_size)) {
                close_chk_fd();
                return false;
            }
            if (valid_chk_size != chk_size) {
                close_chk_fd();
                SetErr(err, "cold segment .chk corruption detected during hint rebuild: " + chk_path);
                return false;
            }
        }
        std::vector<uint8_t> hbuf(hints.size() * kHintEntrySize);
        for (size_t i = 0; i < hints.size(); ++i) {
            EncodeHintEntry(hints[i], hbuf.data() + i * kHintEntrySize);
        }
        if (!AtomicWriteFile(hint_path, world_dir_, hbuf.data(), hbuf.size(), err)) {
            close_chk_fd();
            return false;
        }
        ++recovery_stats_.rebuilt_hints;
    } else if (!scanned_chk) {
        hints = std::move(disk_hints);
    }

    int read_fd = -1;
    if (is_active_hot) {
        if (::lseek(chk_fd, 0, SEEK_END) < 0) {
            const int saved = errno;
            close_chk_fd();
            SetErr(err, ErrnoMsg("lseek active hot .chk failed", saved));
            return false;
        }
        const int hint_wfd = ::open(hint_path.c_str(), O_WRONLY | O_APPEND);
        if (hint_wfd < 0) {
            close_chk_fd();
            SetErr(err, ErrnoMsg("open active hot .hint for append failed", errno));
            return false;
        }
        read_fd = ::open(chk_path.c_str(), O_RDONLY);
        if (read_fd < 0) {
            close_chk_fd();
            ::close(hint_wfd);
            SetErr(err, ErrnoMsg("open active hot .chk readonly failed", errno));
            return false;
        }
        hot_chk_write_fd_ = chk_fd;
        hot_hint_write_fd_ = hint_wfd;
        chk_fd = -1;
    } else {
        read_fd = chk_fd;
        chk_fd = -1;
    }

    auto handle = std::make_shared<SegmentHandle>();
    handle->file_id = entry.file_id;
    handle->seg_type = entry.seg_type;
    handle->created_tick = seg_hdr.created_tick;
    handle->min_base_t = entry.min_base_t;
    handle->max_base_t = entry.max_base_t;
    handle->file_size = valid_chk_size;
    handle->read_fd = read_fd;
    handle->chk_path = chk_path;
    handle->hint_path = hint_path;

    for (const auto& he : hints) {
        if (handle->min_base_t == 0 || he.base_t < handle->min_base_t) {
            handle->min_base_t = he.base_t;
        }
        if (he.base_t > handle->max_base_t) {
            handle->max_base_t = he.base_t;
        }
        if (he.base_t > max_base_t_) {
            max_base_t_ = he.base_t;
        }

        ChunkIndexSlot existing{};
        const bool has_existing = index_.Find(he.chunk_key, existing);
        if (has_existing && existing.base_t > he.base_t) {
            continue;
        }

        if (he.payload_len == 0U) {
            ChunkIndexSlot prev{};
            if (index_.Erase(he.chunk_key, &prev)) {
                live_record_bytes_ -= prev.record_len;
            }
        } else {
            ChunkIndexSlot slot{};
            slot.chunk_key = he.chunk_key;
            slot.offset = he.offset;
            slot.file_id = entry.file_id;
            slot.record_len = he.record_len;
            slot.base_t = he.base_t;

            ChunkIndexSlot prev{};
            if (index_.Upsert(slot, &prev)) {
                live_record_bytes_ -= prev.record_len;
            }
            live_record_bytes_ += slot.record_len;
        }
    }

    segments_[entry.file_id] = handle;
    segment_order_.push_back(entry.file_id);
    total_chk_bytes_ += valid_chk_size;
    return true;
}

bool ChunkStore::AppendRecordLocked(uint64_t chunk_key,
                                    uint64_t base_t,
                                    uint8_t record_flags,
                                    const uint8_t* payload,
                                    uint32_t payload_len,
                                    bool sync,
                                    std::string* err) {
    if (!is_open_ || hot_chk_write_fd_ < 0 || hot_hint_write_fd_ < 0) {
        SetErr(err, "ChunkStore is not open");
        return false;
    }
    if (payload_len > kMaxChunkPayloadBytes) {
        SetErr(err, "Chunk payload exceeds safety limit");
        return false;
    }

    auto& active_seg = segments_.at(active_hot_file_id_);
    const uint64_t rec_offset = active_seg->file_size;
    const uint32_t rec_len = kChunkRecordHeaderSize + payload_len;

    ChunkRecordHeader rh{};
    rh.magic_flags = static_cast<uint16_t>((static_cast<uint16_t>(kRecordMagicByte) << 8U) |
                                           static_cast<uint16_t>(record_flags));
    rh.codec = kRecordCodecRaw;
    rh.payload_len = payload_len;
    rh.chunk_key = chunk_key;
    rh.base_t = base_t;
    rh.reserved = 0U;

    uint8_t rh_raw[kChunkRecordHeaderSize];
    EncodeRecordHeader(rh, rh_raw);

    uint32_t crc = Crc32cInit();
    crc = Crc32cUpdate(crc, rh_raw, 24);
    if (payload_len > 0U) {
        crc = Crc32cUpdate(crc, payload, payload_len);
    }
    rh.crc32 = Crc32cFinal(crc);
    WriteU32LE(rh_raw + 24, rh.crc32);

    if (!WriteAll(hot_chk_write_fd_, rh_raw, kChunkRecordHeaderSize, err)) {
        return false;
    }
    if (payload_len > 0U && !WriteAll(hot_chk_write_fd_, payload, payload_len, err)) {
        return false;
    }

    HintEntry he{};
    he.chunk_key = chunk_key;
    he.offset = rec_offset;
    he.record_len = rec_len;
    he.payload_len = payload_len;
    he.base_t = base_t;
    uint8_t he_raw[kHintEntrySize];
    EncodeHintEntry(he, he_raw);
    if (!WriteAll(hot_hint_write_fd_, he_raw, kHintEntrySize, err)) {
        return false;
    }

    if (sync) {
        if (::fdatasync(hot_chk_write_fd_) != 0) {
            SetErr(err, ErrnoMsg("fdatasync hot .chk failed", errno));
            return false;
        }
        if (::fdatasync(hot_hint_write_fd_) != 0) {
            SetErr(err, ErrnoMsg("fdatasync hot .hint failed", errno));
            return false;
        }
    }

    {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        active_seg->file_size += rec_len;
        if (active_seg->min_base_t == 0 || base_t < active_seg->min_base_t) {
            active_seg->min_base_t = base_t;
        }
        if (base_t > active_seg->max_base_t) {
            active_seg->max_base_t = base_t;
        }
        if (base_t > max_base_t_) {
            max_base_t_ = base_t;
        }
        total_chk_bytes_ += rec_len;

        if ((record_flags & kRecordFlagTombstone) != 0U) {
            ChunkIndexSlot prev{};
            if (index_.Erase(chunk_key, &prev)) {
                live_record_bytes_ -= prev.record_len;
            }
        } else {
            ChunkIndexSlot slot{};
            slot.chunk_key = chunk_key;
            slot.offset = rec_offset;
            slot.file_id = active_hot_file_id_;
            slot.record_len = rec_len;
            slot.base_t = base_t;

            ChunkIndexSlot prev{};
            if (index_.Upsert(slot, &prev)) {
                live_record_bytes_ -= prev.record_len;
            }
            live_record_bytes_ += slot.record_len;
        }
    }

    return true;
}

bool ChunkStore::PutChunk(uint64_t chunk_key,
                          uint64_t base_t,
                          const uint8_t* blob_data,
                          uint32_t blob_len,
                          bool sync,
                          std::string* err) {
    if (blob_data == nullptr || blob_len == 0U) {
        SetErr(err, "PutChunk requires non-empty ChunkBlob payload");
        return false;
    }
    std::lock_guard<std::mutex> wlock(write_mutex_);
    return AppendRecordLocked(chunk_key, base_t, 0U, blob_data, blob_len, sync, err);
}

bool ChunkStore::DeleteChunk(uint64_t chunk_key,
                             uint64_t base_t,
                             bool sync,
                             std::string* err) {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    return AppendRecordLocked(chunk_key, base_t, kRecordFlagTombstone, nullptr, 0U, sync, err);
}

bool ChunkStore::GetChunk(uint64_t chunk_key,
                          std::vector<uint8_t>& out_blob,
                          uint64_t* out_base_t,
                          std::string* err) const {
    out_blob.clear();
    ChunkIndexSlot slot{};
    std::shared_ptr<SegmentHandle> seg;

    {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) {
            SetErr(err, "ChunkStore is not open");
            return false;
        }
        if (!index_.Find(chunk_key, slot)) {
            SetErr(err, "ChunkKey not found");
            return false;
        }
        auto it = segments_.find(slot.file_id);
        if (it == segments_.end()) {
            SetErr(err, "Segment handle missing for indexed file_id");
            return false;
        }
        seg = it->second;
    }

    if (slot.record_len < kChunkRecordHeaderSize) {
        SetErr(err, "Invalid record_len in index");
        return false;
    }

    std::vector<uint8_t> raw(slot.record_len);
    if (!PreadExact(seg->read_fd, raw.data(), raw.size(), slot.offset, err)) {
        return false;
    }

    ChunkRecordHeader rh{};
    DecodeRecordHeader(raw.data(), rh);

    const uint8_t magic = static_cast<uint8_t>(rh.magic_flags >> 8U);
    if (magic != kRecordMagicByte || rh.codec != kRecordCodecRaw) {
        SetErr(err, "Corrupt ChunkRecordHeader magic/codec on pread");
        return false;
    }
    if (rh.chunk_key != chunk_key || rh.base_t != slot.base_t ||
        static_cast<uint32_t>(kChunkRecordHeaderSize + rh.payload_len) != slot.record_len) {
        SetErr(err, "ChunkRecordHeader metadata mismatch with index");
        return false;
    }

    uint32_t crc = Crc32cInit();
    crc = Crc32cUpdate(crc, raw.data(), 24);
    crc = Crc32cUpdate(crc, raw.data() + kChunkRecordHeaderSize, rh.payload_len);
    if (Crc32cFinal(crc) != rh.crc32) {
        SetErr(err, "ChunkRecord CRC-32C verification failed on pread");
        return false;
    }

    out_blob.assign(raw.begin() + kChunkRecordHeaderSize, raw.end());
    if (out_base_t != nullptr) {
        *out_base_t = rh.base_t;
    }
    return true;
}

bool ChunkStore::Contains(uint64_t chunk_key) const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    if (!is_open_) {
        return false;
    }
    ChunkIndexSlot slot{};
    return index_.Find(chunk_key, slot);
}

bool ChunkStore::SyncHot(std::string* err) {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    if (!is_open_ || hot_chk_write_fd_ < 0 || hot_hint_write_fd_ < 0) {
        SetErr(err, "ChunkStore is not open");
        return false;
    }
    if (::fdatasync(hot_chk_write_fd_) != 0) {
        SetErr(err, ErrnoMsg("fdatasync hot .chk failed", errno));
        return false;
    }
    if (::fdatasync(hot_hint_write_fd_) != 0) {
        SetErr(err, ErrnoMsg("fdatasync hot .hint failed", errno));
        return false;
    }
    return true;
}

bool ChunkStore::RotateHotSegment(uint64_t created_tick,
                                  bool skip_if_empty,
                                  std::string* err) {
    std::lock_guard<std::mutex> wlock(write_mutex_);
    std::unique_lock<std::shared_mutex> lock(rw_mutex_);
    if (!is_open_) {
        SetErr(err, "ChunkStore is not open");
        return false;
    }
    const auto& cur = segments_.at(active_hot_file_id_);
    if (skip_if_empty && cur->file_size <= kSegmentHeaderSize) {
        return true;
    }

    const uint32_t new_fid = next_file_id_++;
    if (!CreateNewHotSegmentLocked(new_fid, created_tick, err)) {
        return false;
    }
    return WriteManifestLocked(err);
}

ChunkStoreStats ChunkStore::Stats() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    ChunkStoreStats st{};
    st.map_id = map_id_;
    st.segment_count = static_cast<uint32_t>(segments_.size());
    st.active_hot_file_id = active_hot_file_id_;
    st.manifest_seq = manifest_seq_;
    st.live_chunks = index_.Size();
    st.total_chk_bytes = total_chk_bytes_;
    st.live_record_bytes = live_record_bytes_;
    st.max_base_t = max_base_t_;

    auto it = segments_.find(active_hot_file_id_);
    if (it != segments_.end()) {
        st.active_hot_bytes = it->second->file_size;
        st.active_hot_created_tick = it->second->created_tick;
    }

    const uint64_t header_overhead =
        static_cast<uint64_t>(segments_.size()) * kSegmentHeaderSize;
    const uint64_t record_space =
        (total_chk_bytes_ > header_overhead) ? (total_chk_bytes_ - header_overhead) : 0ULL;
    if (record_space > 0ULL && record_space >= live_record_bytes_) {
        st.dead_ratio = static_cast<double>(record_space - live_record_bytes_) /
                        static_cast<double>(record_space);
    }
    return st;
}

ChunkStoreRecoveryStats ChunkStore::RecoveryStats() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    return recovery_stats_;
}

std::vector<ChunkIndexSlot> ChunkStore::SnapshotLiveIndex() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    std::vector<ChunkIndexSlot> out;
    out.reserve(index_.Size());
    index_.ForEachLive([&](const ChunkIndexSlot& s) { out.push_back(s); });
    return out;
}

}  // namespace core
}  // namespace xyzt
