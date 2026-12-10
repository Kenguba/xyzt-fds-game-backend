#pragma once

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
constexpr uint8_t kLedgerCodecZstdL3 = 1U;
constexpr int kLedgerDefaultZstdLevel = 3;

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
    uint16_t flags;           // 0
    uint16_t day_index;       // logical day index
    uint16_t epoch_id;        // tick_rate_epochs.epoch_id
    uint32_t formula_version; // deterministic replay formula version
    uint64_t start_tick;      // first tick of this daily volume
    uint32_t reserved;        // 0
    uint32_t header_crc32;    // CRC-32C of [0..27]
};
static_assert(sizeof(LedgerVolumeHeader) == kLedgerVolumeHeaderSize,
              "LedgerVolumeHeader must be 32 bytes");

struct LedgerBatchHeader {
    uint16_t magic_flags;     // high byte 0xB6, low byte batch flags
    uint8_t codec;            // 0 = RAW, 1 = ZSTD_L3
    uint8_t dict_id;          // v1 always 0 (reserved only when raw_len < 8192)
    uint32_t row_count;       // number of action records in this batch
    uint64_t first_tick;      // tick of row 0 (baseline for ZigZag delta_tick)
    uint32_t raw_len;         // uncompressed columnar payload length in bytes
    uint32_t comp_len;        // on-disk payload length in bytes (== raw_len if RAW)
    uint32_t crc32;           // CRC-32C of header[0..23] + on-disk payload[0..comp_len-1]
    uint32_t reserved;        // 0
};
static_assert(sizeof(LedgerBatchHeader) == kLedgerBatchHeaderSize,
              "LedgerBatchHeader must be 32 bytes");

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
};

// Aligns with PG daily_tick_checkpoints (DATABASE.md Clause 15)
struct DailyVolumeSummary {
    uint16_t day_index = 0;
    uint16_t epoch_id = 0;
    uint32_t formula_version = 0;
    std::string date_tag;
    uint64_t start_tick = 0;
    uint64_t end_tick = 0;
    uint64_t action_count = 0;
    uint32_t batch_count = 0;
    uint32_t ledger_crc32 = 0;
    uint64_t seg_bytes = 0;
    uint64_t idx_bytes = 0;
};

// ---- ActionLedger columnar micro-batch engine (data/ledger/YYYY-MM-DD.seg + .idx) ----

class ActionLedger {
public:
    ActionLedger() = default;
    ~ActionLedger();

    ActionLedger(const ActionLedger&) = delete;
    ActionLedger& operator=(const ActionLedger&) = delete;

    // Opens or initializes ledger_dir.
    // Scans all YYYY-MM-DD.seg volumes in chronological order, validates volume & batch CRC-32C,
    // truncates corrupt/partial trailing batches via ftruncate, and atomically rebuilds
    // missing or mismatched .idx files from .seg as the sole source of truth.
    bool Open(const std::string& ledger_dir,
              const ActionLedgerOptions& opts = {},
              std::string* err = nullptr);

    bool Close(bool flush_pending = true, std::string* err = nullptr);
    bool IsOpen() const noexcept { return is_open_; }

    // Buffers an action record for the given daily volume (date_tag = "YYYY-MM-DD").
    // Automatically flushes when rolling to a new day, when pending rows reach batch_flush_rows,
    // or when adding a new actor would exceed 65,535 distinct actors in the current micro-batch.
    bool Append(const ActionRecord& rec,
                const std::string& date_tag,
                uint16_t day_index,
                std::string* err = nullptr);

    // Forces flush of any pending buffered rows into a compressed micro-batch on disk
    // (used on clean shutdown, 30-min checkpoint, or day rollover even if rows < 4,000).
    bool Flush(bool sync = true, std::string* err = nullptr);

    // Replays all committed records with tick in [from_tick, to_tick] in file order.
    // Uses .idx entries to skip non-overlapping batches in O(1).
    // Callback returns true to continue, false to stop early.
    bool ReplayRange(uint64_t from_tick,
                     uint64_t to_tick,
                     const std::function<bool(const ActionRecord&)>& cb,
                     std::string* err = nullptr) const;

    // Replays committed records matching [from_tick, to_tick] and actor_ids in file order.
    // Fast-prunes batches whose local actor_table[K] has zero intersection with actor_ids.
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

    // Fast check against actor_table[K] at the head of a decompressed columnar payload.
    static bool BatchPayloadContainsAnyActor(const uint8_t* raw,
                                             size_t raw_len,
                                             const std::unordered_set<uint64_t>& actor_ids,
                                             bool& out_match,
                                             std::string* err = nullptr);

    static std::string VolumeSegName(const std::string& date_tag);
    static std::string VolumeIdxName(const std::string& date_tag);

private:
    struct VolumeHandle {
        std::string date_tag;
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

    bool LoadAndRecoverVolumeLocked(const std::string& date_tag, std::string* err);
    bool EnsureActiveVolumeLocked(const std::string& date_tag,
                                  uint16_t day_index,
                                  uint64_t start_tick,
                                  std::string* err);
    bool FlushPendingLocked(bool sync, std::string* err);
    bool RebuildIdxAtomicLocked(const std::string& idx_path,
                                const std::vector<LedgerBatchIndexEntry>& entries,
                                std::string* err);
    bool ReadBatchRawLocked(const VolumeHandle& vol,
                            const LedgerBatchIndexEntry& entry,
                            LedgerBatchHeader& out_hdr,
                            std::vector<uint8_t>& out_raw,
                            std::string* err) const;

    std::string ledger_dir_;
    ActionLedgerOptions opts_{};
    bool is_open_ = false;

    mutable std::shared_mutex rw_mutex_;
    mutable std::mutex write_mutex_;

    std::vector<std::string> volume_order_;
    std::unordered_map<std::string, std::shared_ptr<VolumeHandle>> volumes_;

    std::string active_date_tag_;
    int active_seg_write_fd_ = -1;
    int active_idx_write_fd_ = -1;

    std::vector<ActionRecord> pending_rows_;
    std::unordered_set<uint64_t> pending_actors_;

    LedgerRecoveryStats recovery_stats_{};
};

}  // namespace core
}  // namespace xyzt
