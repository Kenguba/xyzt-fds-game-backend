#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace xyzt {
namespace core {

// ---- On-disk binary format constants & fixed-size structs (Little-Endian, v1.1) ----

constexpr uint16_t kChunkStoreFormatVersion = 1U;
constexpr uint16_t kSegmentTypeHotAppend = 0U;
constexpr uint16_t kSegmentTypeColdMorton = 1U;
constexpr uint16_t kSegmentFlagColdMortonSorted = 0x0001U;

constexpr uint8_t kRecordMagicByte = 0xA5U;
constexpr uint8_t kRecordFlagTombstone = 0x01U;
constexpr uint16_t kRecordCodecRaw = 0U;
constexpr uint16_t kRecordCodecZstdReserved = 1U;

constexpr uint32_t kManifestHeaderSize = 32U;
constexpr uint32_t kManifestEntrySize = 24U;
constexpr uint32_t kManifestFooterSize = 8U;
constexpr uint32_t kSegmentHeaderSize = 32U;
constexpr uint32_t kChunkRecordHeaderSize = 32U;
constexpr uint32_t kHintEntrySize = 32U;

struct ManifestHeader {
    char magic[4];                // "XMNF"
    uint16_t version;             // 1
    uint16_t flags;               // 0
    uint32_t map_id;              // world map_id
    uint32_t segment_count;       // M
    uint64_t manifest_seq;        // monotonically increasing
    uint32_t active_hot_file_id;  // current writable hot segment file_id
    uint32_t header_crc32;        // CRC-32C of [0..27]
};
static_assert(sizeof(ManifestHeader) == kManifestHeaderSize, "ManifestHeader must be 32 bytes");

struct ManifestSegmentEntry {
    uint32_t file_id;
    uint16_t seg_type;  // 0 = HOT_APPEND, 1 = COLD_MORTON
    uint16_t flags;     // 0
    uint64_t min_base_t;
    uint64_t max_base_t;
};
static_assert(sizeof(ManifestSegmentEntry) == kManifestEntrySize, "ManifestSegmentEntry must be 24 bytes");

struct ManifestFooter {
    uint32_t entries_crc32;  // CRC-32C of M * 24 bytes
    uint32_t footer_magic;   // "EMNF" (0x464E4D45 LE)
};
static_assert(sizeof(ManifestFooter) == kManifestFooterSize, "ManifestFooter must be 8 bytes");

struct SegmentHeader {
    char magic[4];          // "XCHK"
    uint16_t version;       // 1
    uint16_t flags;         // bit0=1 cold Morton sorted, 0 hot append
    uint32_t map_id;        // world map_id
    uint32_t file_id;       // segment file_id
    uint64_t created_tick;  // master clock tick when created
    uint32_t reserved;      // 0
    uint32_t header_crc32;  // CRC-32C of [0..27]
};
static_assert(sizeof(SegmentHeader) == kSegmentHeaderSize, "SegmentHeader must be 32 bytes");

struct ChunkRecordHeader {
    uint16_t magic_flags;  // high byte 0xA5, low byte flags (bit0 = tombstone)
    uint16_t codec;        // v1 always 0 (RAW); 1 (ZSTD) reserved
    uint32_t payload_len;  // payload bytes (0 for tombstone)
    uint64_t chunk_key;    // 64-bit ChunkKey
    uint64_t base_t;       // chunk base tick
    uint32_t crc32;        // CRC-32C of [0..23] + payload[0..payload_len-1]
    uint32_t reserved;     // 0
};
static_assert(sizeof(ChunkRecordHeader) == kChunkRecordHeaderSize, "ChunkRecordHeader must be 32 bytes");

struct HintEntry {
    uint64_t chunk_key;
    uint64_t offset;
    uint32_t record_len;   // 32 + payload_len
    uint32_t payload_len;  // 0 indicates tombstone
    uint64_t base_t;
};
static_assert(sizeof(HintEntry) == kHintEntrySize, "HintEntry must be 32 bytes");

// ---- Open-addressing flat hash index (exact 32 B/slot, SplitMix64 hash, <= 0.75 load) ----

struct ChunkIndexSlot {
    uint64_t chunk_key = 0;
    uint64_t offset = 0;       // 0 = empty slot (valid record offsets are always >= 32)
    uint32_t file_id = 0;
    uint32_t record_len = 0;   // 0 with offset != 0 = tombstone slot
    uint64_t base_t = 0;
};
static_assert(sizeof(ChunkIndexSlot) == 32, "ChunkIndexSlot must be 32 bytes");

class ChunkKeyIndex {
public:
    ChunkKeyIndex() = default;
    explicit ChunkKeyIndex(size_t initial_capacity);

    bool Find(uint64_t chunk_key, ChunkIndexSlot& out_slot) const noexcept;
    // Returns true if an existing live slot was replaced (previous slot written to out_prev if non-null).
    bool Upsert(const ChunkIndexSlot& slot, ChunkIndexSlot* out_prev = nullptr);
    // Returns true if a live slot was erased (previous slot written to out_prev if non-null).
    bool Erase(uint64_t chunk_key, ChunkIndexSlot* out_prev = nullptr) noexcept;

    size_t Size() const noexcept { return live_count_; }
    size_t Capacity() const noexcept { return slots_.size(); }
    void Clear() noexcept;

    template <typename Fn>
    void ForEachLive(Fn&& fn) const {
        for (const auto& s : slots_) {
            if (s.offset != 0U && s.record_len != 0U) {
                fn(s);
            }
        }
    }

private:
    static uint64_t SplitMix64(uint64_t x) noexcept;
    void Rehash(size_t new_capacity);

    std::vector<ChunkIndexSlot> slots_;
    size_t live_count_ = 0;
    size_t tombstone_count_ = 0;
};

// ---- ChunkStore statistics & recovery report ----

struct ChunkStoreRecoveryStats {
    uint64_t truncated_bytes = 0;
    uint32_t rebuilt_hints = 0;
    uint32_t cleaned_orphans = 0;
    uint32_t loaded_segments = 0;
};

struct ChunkStoreStats {
    uint32_t map_id = 0;
    uint32_t segment_count = 0;
    uint32_t active_hot_file_id = 0;
    uint64_t manifest_seq = 0;
    uint64_t live_chunks = 0;
    uint64_t total_chk_bytes = 0;
    uint64_t live_record_bytes = 0;
    uint64_t active_hot_bytes = 0;
    uint64_t active_hot_created_tick = 0;
    uint64_t max_base_t = 0;
    double dead_ratio = 0.0;
};

// ---- ChunkStore core engine (single world_<map_id> directory) ----

class ChunkStore {
public:
    ChunkStore() = default;
    ~ChunkStore();

    ChunkStore(const ChunkStore&) = delete;
    ChunkStore& operator=(const ChunkStore&) = delete;

    // Open or initialize a world ChunkStore directory (e.g., data/chunks/world_0).
    // Performs MANIFEST verification, orphan cleanup, hot-segment tail truncation,
    // .chk-authoritative .hint verification/rebuild, and in-memory flat hash index load.
    bool Open(const std::string& world_dir,
              uint32_t map_id,
              uint64_t initial_tick,
              std::string* err = nullptr);

    void Close();
    bool IsOpen() const noexcept { return is_open_; }

    // Append a live ChunkBlob v1 record to the active hot segment + hint file.
    // Thread-safe with concurrent GetChunk readers.
    bool PutChunk(uint64_t chunk_key,
                  uint64_t base_t,
                  const uint8_t* blob_data,
                  uint32_t blob_len,
                  bool sync = false,
                  std::string* err = nullptr);

    // Append a tombstone record (bit0=1, payload_len=0) and remove chunk_key from live index.
    bool DeleteChunk(uint64_t chunk_key,
                     uint64_t base_t,
                     bool sync = false,
                     std::string* err = nullptr);

    // Lock-free pread path (short shared lock only for handle/offset lookup; zero SIGBUS risk).
    // Verifies ChunkRecordHeader magic, chunk_key, base_t, payload_len, and CRC-32C.
    bool GetChunk(uint64_t chunk_key,
                  std::vector<uint8_t>& out_blob,
                  uint64_t* out_base_t = nullptr,
                  std::string* err = nullptr) const;

    bool Contains(uint64_t chunk_key) const;

    // Flush active hot .chk and .hint via fdatasync.
    bool SyncHot(std::string* err = nullptr);

    // Hook for Item 3 (hot segment rolling): seals current hot segment and opens a new one.
    // If skip_if_empty is true and the active hot segment has no records yet, does nothing and returns true.
    bool RotateHotSegment(uint64_t created_tick,
                          bool skip_if_empty = true,
                          std::string* err = nullptr);

    ChunkStoreStats Stats() const;
    ChunkStoreRecoveryStats RecoveryStats() const;

    // Snapshot of all currently live ChunkIndexSlot entries (for Item 3 Compaction / fsck).
    std::vector<ChunkIndexSlot> SnapshotLiveIndex() const;

    // Format segment filename helpers.
    static std::string SegmentChkName(uint32_t file_id);
    static std::string SegmentHintName(uint32_t file_id);

private:
    struct SegmentHandle {
        uint32_t file_id = 0;
        uint16_t seg_type = kSegmentTypeHotAppend;
        uint64_t created_tick = 0;
        uint64_t min_base_t = 0;
        uint64_t max_base_t = 0;
        uint64_t file_size = 0;
        int read_fd = -1;
        bool unlink_on_close = false;
        std::string chk_path;
        std::string hint_path;

        ~SegmentHandle();
    };

    bool WriteManifestLocked(std::string* err);
    bool LoadManifestLocked(std::vector<ManifestSegmentEntry>& out_entries,
                            uint64_t& out_seq,
                            uint32_t& out_active_hot_id,
                            std::string* err);
    bool CreateNewHotSegmentLocked(uint32_t file_id, uint64_t created_tick, std::string* err);
    bool CleanOrphanFilesLocked(const std::vector<ManifestSegmentEntry>& valid_entries,
                                std::string* err);
    bool ValidateAndRecoverSegmentLocked(const ManifestSegmentEntry& entry,
                                         bool is_active_hot,
                                         std::string* err);
    bool AppendRecordLocked(uint64_t chunk_key,
                            uint64_t base_t,
                            uint8_t record_flags,
                            const uint8_t* payload,
                            uint32_t payload_len,
                            bool sync,
                            std::string* err);

    std::string world_dir_;
    uint32_t map_id_ = 0;
    bool is_open_ = false;

    mutable std::shared_mutex rw_mutex_;
    std::mutex write_mutex_;

    uint64_t manifest_seq_ = 0;
    uint32_t active_hot_file_id_ = 0;
    uint32_t next_file_id_ = 1;

    int hot_chk_write_fd_ = -1;
    int hot_hint_write_fd_ = -1;

    std::vector<uint32_t> segment_order_;
    std::unordered_map<uint32_t, std::shared_ptr<SegmentHandle>> segments_;
    ChunkKeyIndex index_;

    uint64_t total_chk_bytes_ = 0;
    uint64_t live_record_bytes_ = 0;
    uint64_t max_base_t_ = 0;
    ChunkStoreRecoveryStats recovery_stats_{};
};

}  // namespace core
}  // namespace xyzt
