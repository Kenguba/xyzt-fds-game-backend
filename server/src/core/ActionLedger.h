#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xyzt {
namespace core {

// ---- On-disk binary format constants & fixed-size structs (Little-Endian, v1.1) ----

constexpr uint16_t kLedgerFormatVersion = 1U;
constexpr uint8_t kLedgerBatchMagicByte = 0xB6U;

constexpr uint8_t kLedgerCodecRaw = 0U;
// Codec tag 1 represents standard Zstd frames (default compression level 3 per Clause 28;
// zstd_level in ActionLedgerOptions defaults to 3 and is clamped to [1, 22], all producing
// standard Zstd frames decoded identically by ZSTD_decompress).
constexpr uint8_t kLedgerCodecZstdL3 = 1U;
constexpr int kLedgerDefaultZstdLevel = 3;
constexpr int kLedgerMinZstdLevel = 1;
constexpr int kLedgerMaxZstdLevel = 22;

constexpr uint8_t kActionFlagRequiresAudit = 0x01U;    // bit0: linked to PG economic_audit_log
constexpr uint8_t kActionFlagIsCompensation = 0x02U;   // bit1: crash window (b) compensation entry

constexpr uint32_t kLedgerVolumeHeaderSize = 32U;
constexpr uint32_t kLedgerBatchHeaderSize = 32U;
constexpr uint32_t kLedgerBatchIndexEntrySize = 32U;

constexpr uint32_t kDefaultLedgerBatchMinRows = 4000U;
constexpr uint32_t kDefaultLedgerBatchMaxRows = 16000U;
constexpr uint32_t kDefaultLedgerBatchFlushRows = 8000U;
constexpr uint32_t kMaxActorsPerLedgerBatch = 65535U;

struct LedgerVolumeHeader {
    char magic[4];            // "XLGR"
    uint16_t version;         // 1
    uint16_t flags;           // 0 (v1 must be 0)
    uint16_t day_index;       // logical day index
    uint16_t epoch_id;        // tick_rate_epochs.epoch_id
    uint32_t formula_version; // deterministic replay formula version
    uint64_t start_tick;      // first tick of this daily volume
    uint32_t reserved;        // 0 (v1 must be 0)
    uint32_t header_crc32;    // CRC-32C of [0..27]
};
static_assert(sizeof(LedgerVolumeHeader) == kLedgerVolumeHeaderSize,
              "LedgerVolumeHeader must be 32 bytes");

struct LedgerBatchHeader {
    uint16_t magic_flags;     // high byte 0xB6, low byte batch flags (v1 must be 0)
    uint8_t codec;            // 0 = RAW, 1 = ZSTD_L3 (standard Zstd frame)
    uint8_t dict_id;          // v1 always 0 (reserved only when raw_len < 8192)
    uint32_t row_count;       // number of action records in this batch
    uint64_t first_tick;      // tick of row 0 (baseline for ZigZag delta_tick)
    uint32_t raw_len;         // uncompressed columnar payload length in bytes
    uint32_t comp_len;        // on-disk payload length in bytes (== raw_len if RAW)
    uint32_t crc32;           // CRC-32C of header[0..23] + on-disk payload[0..comp_len-1]
    uint32_t reserved;        // 0 (v1 must be 0; non-zero rejected on decode)
};
static_assert(sizeof(LedgerBatchHeader) == kLedgerBatchHeaderSize,
              "LedgerBatchHeader must be 32 bytes");

// NOTE: In .idx entries, first_tick and last_tick store the batch's min_tick and max_tick
// (inclusive, accounting for negative delta_tick compensation rows), whereas
// LedgerBatchHeader::first_tick stores row 0's tick as the ZigZag delta baseline.
struct LedgerBatchIndexEntry {
    uint64_t first_tick;      // min tick in this batch (for range pruning incl. compensation rows)
    uint64_t last_tick;       // max tick in this batch
    uint64_t offset;          // byte offset of LedgerBatchHeader in .seg (always >= 32)
    uint32_t batch_len;       // 32 + comp_len
    uint32_t row_count;       // number of action records in this batch
};
static_assert(sizeof(LedgerBatchIndexEntry) == kLedgerBatchIndexEntrySize,
              "LedgerBatchIndexEntry must be 32 bytes");

// ---- ZigZag + LEB128 helpers (DATABASE.md Clause 28) ----

inline constexpr uint64_t ZigZagEncode64(int64_t v) noexcept {
    return (static_cast<uint64_t>(v) << 1U) ^ static_cast<uint64_t>(v >> 63);
}

inline constexpr int64_t ZigZagDecode64(uint64_t u) noexcept {
    return static_cast<int64_t>((u >> 1U) ^ (~(u & 1ULL) + 1ULL));
}

void EncodeULEB128(uint64_t value, std::vector<uint8_t>& out);
bool DecodeULEB128(const uint8_t* data, size_t len, size_t& pos, uint64_t& out) noexcept;

inline void EncodeZigZagLEB128(int64_t value, std::vector<uint8_t>& out) {
    EncodeULEB128(ZigZagEncode64(value), out);
}

inline bool DecodeZigZagLEB128(const uint8_t* data, size_t len, size_t& pos, int64_t& out) noexcept {
    uint64_t u = 0;
    if (!DecodeULEB128(data, len, pos, u)) {
        return false;
    }
    out = ZigZagDecode64(u);
    return true;
}

// ---- Action record & configuration structs ----

struct ActionRecord {
    uint64_t tick = 0;
    uint64_t op_id = 0;
    uint64_t actor_id = 0;
    uint16_t action_type = 0;
    uint8_t flags = 0;
    std::vector<uint8_t> params;
};

struct ActionLedgerOptions {
    // Clamped to [kDefaultLedgerBatchMinRows (4000), kDefaultLedgerBatchMaxRows (16000)]
    // per DATABASE.md Clause 28 (0 selects kDefaultLedgerBatchFlushRows = 8000).
    uint32_t batch_flush_rows = kDefaultLedgerBatchFlushRows;
    uint32_t formula_version = 1U;
    uint16_t epoch_id = 0U;
    bool enable_zstd = true;
    int zstd_level = kLedgerDefaultZstdLevel;
};

struct LedgerRecoveryStats {
    uint64_t truncated_bytes = 0;
    uint32_t rebuilt_indexes = 0;
    uint32_t loaded_volumes = 0;
    uint32_t loaded_batches = 0;
    uint64_t loaded_rows = 0;
    uint64_t max_tick = 0;
    uint64_t max_actor_id = 0;
    uint32_t cleaned_partial_volumes = 0;  // <32 B crash-leftover .seg cleaned on Open
    uint32_t cleaned_temp_files = 0;       // orphan .tmp* files cleaned on Open
};

// Aligns with PG daily_tick_checkpoints (DATABASE.md Clause 15).
// snapshot_tick and snapshot_hash64 are populated by the upper-layer checkpoint coordinator
// (items 5/6) when persisting daily_tick_checkpoints; ActionLedger leaves them 0.
struct DailyVolumeSummary {
    uint16_t day_index = 0;
    uint16_t epoch_id = 0;
    uint32_t formula_version = 0;
    std::string date_tag;
    uint64_t start_tick = 0;
    uint64_t end_tick = 0;
    uint64_t tick_count = 0;
    uint64_t action_count = 0;
    uint32_t batch_count = 0;
    uint32_t ledger_crc32 = 0;
    uint64_t snapshot_tick = 0;
    uint64_t snapshot_hash64 = 0;
    uint64_t seg_bytes = 0;
    uint64_t idx_bytes = 0;
};

// ---- ActionLedger columnar micro-batch engine (data/ledger/YYYY-MM-DD.seg + .idx) ----
//
// Concurrency & single-writer ownership:
// - Open() acquires an exclusive non-blocking flock(LOCK_EX | LOCK_NB) on
//   "<ledger_dir>/.ledger.lock" to prevent multi-process / multi-instance corruption.
// - Within a single process, all public methods are thread-safe.
//
// Durability & failure-atomicity semantics:
// - Append() buffers records in memory and auto-flushes with sync=false (page cache only)
//   when batch_flush_rows or actor/size thresholds are reached. Crash durability to disk
//   is guaranteed only after Flush(true) (e.g. 30-min checkpoint / day rollover) or Close(true).
// - Append() is atomic on failure: if Append() returns false (including on auto-flush failure),
//   the passed record is NOT retained in pending_rows_ and NOT committed on disk; callers may
//   safely retry without duplicating the record.
// - Flush() is failure-atomic: before writing each batch frame, it records the pre-write .seg
//   offset. If .seg write, fdatasync, or atomic .idx replacement fails, it immediately rolls
//   back .seg via ftruncate + fsync so pending_rows_ and seg_size remain consistent for retry.
//   If rollback itself fails (unrecoverable I/O error), the ledger is marked poisoned
//   (IsPoisoned() == true) and rejects all subsequent Append/Flush calls until Close()+Open().

class ActionLedger {
public:
    ActionLedger() = default;
    ~ActionLedger();

    ActionLedger(const ActionLedger&) = delete;
    ActionLedger& operator=(const ActionLedger&) = delete;

    // Opens or initializes ledger_dir under an exclusive flock(.ledger.lock).
    // Cleans orphan .tmp* files and <32 B crash-leftover partial .seg files.
    // Scans all YYYY-MM-DD.seg volumes in chronological order, validates volume header fields
    // (magic, version, flags==0, reserved==0, CRC-32C, date_tag/day_index consistency) and
    // batch CRC-32C:
    // - Trailing partial frames or trailing garbage at EOF are truncated via ftruncate (Clause 30).
    // - Complete-length frames with bad CRC/decode or mid-volume corrupted headers fail Open()
    //   without truncating subsequent intact batches.
    // Atomically rebuilds missing or mismatched .idx files from .seg as the sole source of truth.
    bool Open(const std::string& ledger_dir,
              const ActionLedgerOptions& opts = {},
              std::string* err = nullptr);

    // Flushes pending rows (if flush_pending == true), fdatasync/fsyncs any previously
    // auto-flushed (sync=false) unsynced batches, closes all descriptors, and releases flock.
    bool Close(bool flush_pending = true, std::string* err = nullptr);

    bool IsOpen() const noexcept { return is_open_.load(std::memory_order_acquire); }
    bool IsPoisoned() const noexcept { return poisoned_.load(std::memory_order_acquire); }

    // Buffers an action record for the given daily volume (strict ISO date_tag "YYYY-MM-DD").
    // Validates date_tag format/calendar validity, day_index/formula_version/epoch_id match on
    // existing volumes, and monotonic tick consistency for non-compensation records.
    // See class header for durability and failure-atomicity guarantees.
    bool Append(const ActionRecord& rec,
                const std::string& date_tag,
                uint16_t day_index,
                std::string* err = nullptr);

    // Forces flush of any pending buffered rows into one or more compressed micro-batches on disk
    // (automatically splitting if serialized payload exceeds 64 MiB).
    // When sync == true, ensures both .seg and .idx (and ledger_dir) are synced to disk,
    // including any previously auto-flushed (sync=false) batches.
    bool Flush(bool sync = true, std::string* err = nullptr);

    // Replays all committed records with tick in [from_tick, to_tick] in file order.
    // Uses .idx entries to skip non-overlapping batches in O(1).
    // Callback returns true to continue, false to stop early.
    bool ReplayRange(uint64_t from_tick,
                     uint64_t to_tick,
                     const std::function<bool(const ActionRecord&)>& cb,
                     std::string* err = nullptr) const;

    // Replays committed records matching [from_tick, to_tick] and actor_ids in file order.
    // Batch-level actor_table[K] pruning runs after Zstd decompression and before N-row
    // columnar decoding (skipping varint decoding and ActionRecord allocations for non-matching
    // batches). Requires ledger to be open even when actor_ids is empty.
    bool ReplayForActors(uint64_t from_tick,
                         uint64_t to_tick,
                         const std::unordered_set<uint64_t>& actor_ids,
                         const std::function<bool(const ActionRecord&)>& cb,
                         std::string* err = nullptr) const;

    bool GetDailySummary(const std::string& date_tag,
                         DailyVolumeSummary& out_summary,
                         std::string* err = nullptr) const;

    std::vector<std::string> ListVolumes() const;
    LedgerRecoveryStats RecoveryStats() const;
    size_t PendingRowCount() const;
    uint32_t EffectiveBatchFlushRows() const noexcept;

    // Standalone columnar micro-batch codec helpers (exposed for direct unit testing & tooling).
    static bool EncodeBatchPayload(const std::vector<ActionRecord>& rows,
                                   std::vector<uint8_t>& out_raw,
                                   uint64_t& out_first_tick,
                                   uint64_t& out_min_tick,
                                   uint64_t& out_max_tick,
                                   std::string* err = nullptr);

    static bool DecodeBatchPayload(const uint8_t* raw,
                                   size_t raw_len,
                                   uint32_t expected_rows,
                                   uint64_t first_tick,
                                   std::vector<ActionRecord>& out_rows,
                                   std::string* err = nullptr);

    // Checks actor_table[K] at the head of a decompressed columnar payload (pre-row-decode prune).
    static bool BatchPayloadContainsAnyActor(const uint8_t* raw,
                                             size_t raw_len,
                                             const std::unordered_set<uint64_t>& actor_ids,
                                             bool& out_match,
                                             std::string* err = nullptr);

    static bool IsValidDateTag(const std::string& date_tag) noexcept;
    static std::string VolumeSegName(const std::string& date_tag);
    static std::string VolumeIdxName(const std::string& date_tag);

private:
    struct VolumeHandle {
        std::string date_tag;
        int64_t civil_days = 0;
        std::string seg_path;
        std::string idx_path;
        LedgerVolumeHeader header{};
        int read_fd = -1;
        uint64_t seg_size = 0;
        uint64_t action_count = 0;
        uint64_t min_tick = 0;
        uint64_t max_tick = 0;
        uint32_t agg_crc32 = 0;
        std::vector<LedgerBatchIndexEntry> batches;

        ~VolumeHandle();
    };

    bool LoadAndRecoverVolumeLocked(const std::string& date_tag,
                                    int64_t civil_days,
                                    std::string* err);
    bool EnsureActiveVolumeLocked(const std::string& date_tag,
                                  int64_t civil_days,
                                  uint16_t day_index,
                                  uint64_t start_tick,
                                  bool is_compensation,
                                  std::string* err);
    bool FlushPendingLocked(bool sync, std::string* err);
    bool FlushSingleChunkLocked(const std::vector<ActionRecord>& chunk,
                                bool sync,
                                std::string* err);
    bool SyncActiveVolumeLocked(std::string* err);
    bool RebuildIdxAtomicLocked(const std::string& idx_path,
                                const std::vector<LedgerBatchIndexEntry>& entries,
                                bool sync,
                                std::string* err);
    bool ReadBatchRawLocked(const VolumeHandle& vol,
                            const LedgerBatchIndexEntry& entry,
                            LedgerBatchHeader& out_hdr,
                            std::vector<uint8_t>& out_raw,
                            std::string* err) const;
    void RebuildPendingActorsLocked();
    void MarkPoisonedLocked(const std::string& reason);
    void ReleaseLockFdLocked() noexcept;

    std::string ledger_dir_;
    ActionLedgerOptions opts_{};
    std::atomic<bool> is_open_{false};
    std::atomic<bool> poisoned_{false};
    std::string poison_reason_;

    mutable std::shared_mutex rw_mutex_;
    mutable std::mutex write_mutex_;

    int lock_fd_ = -1;
    std::vector<std::string> volume_order_;
    std::unordered_map<std::string, std::shared_ptr<VolumeHandle>> volumes_;

    std::string active_date_tag_;
    int active_seg_write_fd_ = -1;
    bool dirty_unsynced_ = false;
    uint64_t tmp_seq_ = 0;

    std::vector<ActionRecord> pending_rows_;
    std::unordered_set<uint64_t> pending_actors_;

    LedgerRecoveryStats recovery_stats_{};
};

}  // namespace core
}  // namespace xyzt
