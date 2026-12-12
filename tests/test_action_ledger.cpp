#include "../server/src/core/ActionLedger.h"
#include "../server/src/core/CounterRng.h"
#include "../server/src/core/Crc32c.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>
#include <vector>

using namespace xyzt::core;

namespace {

#define CHECK(cond)                                                                          \
    do {                                                                                     \
        if (!(cond)) {                                                                       \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " (" << #cond << ")\n"; \
            std::exit(1);                                                                    \
        }                                                                                    \
    } while (0)

std::string MakeTempDir(const std::string& tag) {
    std::string tmpl = "/tmp/xyzt_item2_" + tag + "_XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* res = ::mkdtemp(buf.data());
    CHECK(res != nullptr);
    return std::string(res);
}

void RemoveDirRecursive(const std::string& dir) {
    (void)::chmod(dir.c_str(), 0755);
    std::string cmd = "rm -rf '" + dir + "'";
    const int rc = std::system(cmd.c_str());
    (void)rc;
}

uint64_t FileSizeOf(const std::string& path) {
    struct stat st{};
    CHECK(::stat(path.c_str(), &st) == 0);
    return static_cast<uint64_t>(st.st_size);
}

void WriteRawFile(const std::string& path, const std::vector<uint8_t>& bytes) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    if (!bytes.empty()) {
        const ssize_t n = ::write(fd, bytes.data(), bytes.size());
        CHECK(n == static_cast<ssize_t>(bytes.size()));
    }
    CHECK(::fdatasync(fd) == 0);
    ::close(fd);
}

void AppendGarbageToFile(const std::string& path, const std::vector<uint8_t>& bytes) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_APPEND);
    CHECK(fd >= 0);
    const ssize_t n = ::write(fd, bytes.data(), bytes.size());
    CHECK(n == static_cast<ssize_t>(bytes.size()));
    CHECK(::fdatasync(fd) == 0);
    ::close(fd);
}

void WriteU32LELocal(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFU);
    dst[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    dst[2] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    dst[3] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
}

uint32_t ReadU32LELocal(const uint8_t* src) {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8U) |
           (static_cast<uint32_t>(src[2]) << 16U) |
           (static_cast<uint32_t>(src[3]) << 24U);
}

// 1. CounterRng determinism, domain separation & Lemire unbiased range
void TestCounterRng() {
    const uint64_t h1 = CounterRng::Hash64(0x1234ULL, 1ULL, 1000ULL, 42ULL, 0U);
    const uint64_t h2 = CounterRng::Hash64(0x1234ULL, 1ULL, 1000ULL, 42ULL, 0U);
    const uint64_t h3 = CounterRng::Hash64(0x1234ULL, 2ULL, 1000ULL, 42ULL, 0U);
    const uint64_t h4 = CounterRng::Hash64(0x1234ULL, 1ULL, 1000ULL, 42ULL, 1U);
    CHECK(h1 == h2);
    CHECK(h1 != h3);
    CHECK(h1 != h4);

    constexpr uint32_t kBound = 10U;
    constexpr uint32_t kSamples = 100000U;
    uint32_t buckets[kBound] = {};
    for (uint32_t i = 0; i < kSamples; ++i) {
        const uint32_t v = CounterRng::RangeU32(0xCAFEBABEULL, 7ULL, 50000ULL + i, i, 0U, kBound);
        CHECK(v < kBound);
        ++buckets[v];
    }
    const double expected = static_cast<double>(kSamples) / kBound;
    double chi2 = 0.0;
    for (uint32_t b : buckets) {
        const double d = static_cast<double>(b) - expected;
        chi2 += (d * d) / expected;
    }
    CHECK(chi2 < 30.0);

    for (uint64_t i = 0; i < 1000; ++i) {
        const uint64_t v = CounterRng::RangeU64(0xFEEDFACEULL, 99ULL, i, i * 3ULL, 0U, 1000003ULL);
        CHECK(v < 1000003ULL);
    }
    CHECK(CounterRng::RangeU32(1, 1, 1, 1, 0, 1) == 0U);
    CHECK(CounterRng::RangeU64(1, 1, 1, 1, 0, 1) == 0ULL);

    std::cout << "[PASS] TestCounterRng (SplitMix64 domain-separated, Lemire chi2="
              << std::fixed << std::setprecision(2) << chi2 << ")\n";
}

// 2. ZigZag + LEB128 encoding
void TestZigZagAndVarint() {
    for (int64_t v = 0; v <= 63; ++v) {
        std::vector<uint8_t> buf;
        EncodeZigZagLEB128(v, buf);
        CHECK(buf.size() == 1U);
        size_t pos = 0;
        int64_t out = 0;
        CHECK(DecodeZigZagLEB128(buf.data(), buf.size(), pos, out));
        CHECK(out == v && pos == 1U);
    }

    const int64_t cases[] = {
        0, 1, -1, 63, -64, 64, -65, 127, -128, 8191, -8192,
        -1728000, 1728000,
        std::numeric_limits<int64_t>::max(),
        std::numeric_limits<int64_t>::min(),
    };
    for (int64_t v : cases) {
        std::vector<uint8_t> buf;
        EncodeZigZagLEB128(v, buf);
        size_t pos = 0;
        int64_t out = 0;
        CHECK(DecodeZigZagLEB128(buf.data(), buf.size(), pos, out));
        CHECK(out == v && pos == buf.size());
    }
    std::cout << "[PASS] TestZigZagAndVarint (0..63=1B, negative deltas & int64 extremes)\n";
}

// 3. Columnar batch, Zstd compression, DailyVolumeSummary fields & Close sync of unsynced auto-flush
void TestColumnarBatchZstdAndCloseSync() {
    const std::string dir = MakeTempDir("bench");
    ActionLedger ledger;
    ActionLedgerOptions opts;
    opts.batch_flush_rows = 16000U;
    opts.formula_version = 1U;
    opts.epoch_id = 0U;
    opts.enable_zstd = true;
    opts.zstd_level = 3;

    std::string err;
    CHECK(ledger.Open(dir, opts, &err));
    CHECK(ledger.IsOpen());
    CHECK(!ledger.IsPoisoned());

    constexpr uint32_t kRows = 16000U;
    std::vector<ActionRecord> expected;
    expected.reserve(kRows);

    uint64_t tick = 1000000ULL;
    for (uint32_t i = 0; i < kRows; ++i) {
        if ((i % 4U) == 0U) {
            tick += 1ULL;
        }
        ActionRecord r;
        r.tick = tick;
        r.op_id = 500000ULL + i;
        r.actor_id = 10000ULL + (i % 256U);
        r.action_type = static_cast<uint16_t>(1U + (i % 8U));
        r.flags = ((i % 200U) == 0U) ? kActionFlagRequiresAudit : 0U;
        r.params = {
            static_cast<uint8_t>(i & 0xFFU),
            static_cast<uint8_t>((i >> 8U) & 0x0FU),
            static_cast<uint8_t>(r.action_type & 0xFFU),
            0x01U,
        };
        expected.push_back(r);
        CHECK(ledger.Append(r, "2026-12-10", 10U, &err));
    }
    CHECK(ledger.PendingRowCount() == 0U);  // auto-flushed (sync=false) at 16,000 rows

    DailyVolumeSummary sum{};
    CHECK(ledger.GetDailySummary("2026-12-10", sum, &err));
    CHECK(sum.action_count == kRows);
    CHECK(sum.batch_count == 1U);
    CHECK(sum.idx_bytes == 32U);
    CHECK(sum.start_tick == expected.front().tick);
    CHECK(sum.end_tick == expected.back().tick);
    CHECK(sum.tick_count == (sum.end_tick - sum.start_tick + 1ULL));
    CHECK(sum.snapshot_tick == 0ULL);
    CHECK(sum.snapshot_hash64 == 0ULL);
    const double total_b_per_row = static_cast<double>(sum.seg_bytes + sum.idx_bytes) / kRows;
    CHECK(total_b_per_row < 6.0);

    // Close(true) must sync previously auto-flushed (sync=false) batch even with 0 pending rows.
    CHECK(ledger.Close(true, &err));
    CHECK(!ledger.IsOpen());

    // Reopen and verify bit-for-bit equality
    CHECK(ledger.Open(dir, opts, &err));
    std::vector<ActionRecord> actual;
    actual.reserve(kRows);
    CHECK(ledger.ReplayRange(0, UINT64_MAX, [&](const ActionRecord& r) {
        actual.push_back(r);
        return true;
    }, &err));
    CHECK(actual.size() == expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        CHECK(actual[i].tick == expected[i].tick);
        CHECK(actual[i].op_id == expected[i].op_id);
        CHECK(actual[i].actor_id == expected[i].actor_id);
        CHECK(actual[i].action_type == expected[i].action_type);
        CHECK(actual[i].flags == expected[i].flags);
        CHECK(actual[i].params == expected[i].params);
    }

    CHECK(ledger.Close(true, &err));
    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestColumnarBatchZstdAndCloseSync (16,000 rows, seg="
              << sum.seg_bytes << " B, idx=" << sum.idx_bytes << " B, "
              << std::fixed << std::setprecision(3) << total_b_per_row << " B/row)\n";
}

// 4. Daily rollover, negative delta_tick compensation & actor-filtered replay consistency
void TestDailyRolloverCompensationAndActorFilter() {
    const std::string dir = MakeTempDir("rollover");
    ActionLedger ledger;
    std::string err;

    // Empty actor_ids on a CLOSED ledger must return false (consistent with ReplayRange).
    CHECK(!ledger.ReplayForActors(0, UINT64_MAX, {}, [](const ActionRecord&) { return true; }, &err));

    ActionLedgerOptions opts;
    opts.batch_flush_rows = 4000U;
    opts.formula_version = 2U;
    opts.epoch_id = 1U;
    CHECK(ledger.Open(dir, opts, &err));

    // Empty actor_ids on an OPEN ledger returns true with 0 callbacks.
    uint32_t empty_hits = 0;
    CHECK(ledger.ReplayForActors(0, UINT64_MAX, {}, [&](const ActionRecord&) {
        ++empty_hits;
        return true;
    }, &err));
    CHECK(empty_hits == 0U);

    // Day 1: 100 rows flushed explicitly + 50 rows flushed by day rollover
    for (uint32_t i = 0; i < 100U; ++i) {
        ActionRecord r{1000ULL + i, 1ULL + i, 1001ULL, 10U, 0U, {}};
        CHECK(ledger.Append(r, "2026-12-09", 9U, &err));
    }
    CHECK(ledger.Flush(true, &err));
    for (uint32_t i = 100U; i < 150U; ++i) {
        ActionRecord r{1000ULL + i, 1ULL + i, 2002ULL, 10U, 0U, {}};
        CHECK(ledger.Append(r, "2026-12-09", 9U, &err));
    }
    CHECK(ledger.PendingRowCount() == 50U);

    // Day 2: triggers rollover flush of Day 1's remaining 50 rows; includes negative delta_tick compensation
    ActionRecord normal_d2{2000ULL, 200ULL, 3003ULL, 20U, kActionFlagRequiresAudit, {0xAA, 0xBB}};
    ActionRecord comp_d2{1950ULL, 199ULL, 3003ULL, 21U,
                         static_cast<uint8_t>(kActionFlagRequiresAudit | kActionFlagIsCompensation),
                         {0xCC}};
    ActionRecord after_comp{2010ULL, 201ULL, 4004ULL, 22U, 0U, {}};
    CHECK(ledger.Append(normal_d2, "2026-12-10", 10U, &err));
    CHECK(ledger.Append(comp_d2, "2026-12-10", 10U, &err));
    CHECK(ledger.Append(after_comp, "2026-12-10", 10U, &err));
    CHECK(ledger.Flush(true, &err));

    const auto vols = ledger.ListVolumes();
    CHECK(vols.size() == 2U);
    CHECK(vols[0] == "2026-12-09" && vols[1] == "2026-12-10");

    std::vector<ActionRecord> comp_hits;
    CHECK(ledger.ReplayRange(1940ULL, 1960ULL, [&](const ActionRecord& r) {
        comp_hits.push_back(r);
        return true;
    }, &err));
    CHECK(comp_hits.size() == 1U);
    CHECK(comp_hits[0].tick == 1950ULL && comp_hits[0].op_id == 199ULL);
    CHECK((comp_hits[0].flags & kActionFlagIsCompensation) != 0U);
    CHECK((comp_hits[0].flags & kActionFlagRequiresAudit) != 0U);

    std::unordered_set<uint64_t> target_actors = {2002ULL, 3003ULL};
    std::vector<ActionRecord> actor_hits;
    CHECK(ledger.ReplayForActors(0ULL, UINT64_MAX, target_actors, [&](const ActionRecord& r) {
        actor_hits.push_back(r);
        return true;
    }, &err));
    CHECK(actor_hits.size() == 52U);

    CHECK(ledger.Close(true, &err));
    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestDailyRolloverCompensationAndActorFilter (2 days, negative delta_tick, actor prune)\n";
}

// 5. Power-loss trailing garbage truncation & .idx rebuild
void TestPowerLossTruncationAndIdxRebuild() {
    const std::string dir = MakeTempDir("recovery");
    std::string err;

    {
        ActionLedger ledger;
        CHECK(ledger.Open(dir, {}, &err));
        for (uint32_t b = 0; b < 3U; ++b) {
            const uint32_t n = (b < 2U) ? 50U : 20U;
            for (uint32_t i = 0; i < n; ++i) {
                const uint32_t idx = b * 50U + i;
                ActionRecord r{5000ULL + idx, 1000ULL + idx, 777ULL + (idx % 5U), 3U, 0U, {1, 2}};
                CHECK(ledger.Append(r, "2026-12-10", 10U, &err));
            }
            CHECK(ledger.Flush(true, &err));
        }
        CHECK(ledger.Close(true, &err));
    }

    const std::string seg_path = dir + "/2026-12-10.seg";
    const std::string idx_path = dir + "/2026-12-10.idx";

    // Inject 73 bytes of torn-write trailing garbage into .seg and delete .idx
    std::vector<uint8_t> garbage(73, 0xEEU);
    garbage[1] = kLedgerBatchMagicByte;
    AppendGarbageToFile(seg_path, garbage);
    CHECK(::unlink(idx_path.c_str()) == 0);

    {
        ActionLedger ledger;
        CHECK(ledger.Open(dir, {}, &err));
        const auto rs = ledger.RecoveryStats();
        CHECK(rs.truncated_bytes == 73U);
        CHECK(rs.rebuilt_indexes == 1U);
        CHECK(rs.loaded_volumes == 1U);
        CHECK(rs.loaded_batches == 3U);
        CHECK(rs.loaded_rows == 120U);
        CHECK(rs.max_tick == 5119ULL);
        CHECK(rs.max_actor_id == 781ULL);

        uint64_t replayed = 0;
        CHECK(ledger.ReplayRange(0, UINT64_MAX, [&](const ActionRecord&) {
            ++replayed;
            return true;
        }, &err));
        CHECK(replayed == 120U);
        CHECK(ledger.Close(true, &err));
    }

    // Corrupt .idx content while .seg is clean -> must auto-rebuild from .seg
    {
        const int fd = ::open(idx_path.c_str(), O_RDWR);
        CHECK(fd >= 0);
        uint8_t bad = 0xFFU;
        CHECK(::pwrite(fd, &bad, 1, 0) == 1);
        ::close(fd);
    }

    {
        ActionLedger ledger;
        CHECK(ledger.Open(dir, {}, &err));
        const auto rs = ledger.RecoveryStats();
        CHECK(rs.truncated_bytes == 0U);
        CHECK(rs.rebuilt_indexes == 1U);
        CHECK(rs.loaded_rows == 120U);
        CHECK(ledger.Close(true, &err));
    }

    // Clean third reopen: 0 truncated bytes, 0 rebuilt indexes
    {
        ActionLedger ledger;
        CHECK(ledger.Open(dir, {}, &err));
        const auto rs = ledger.RecoveryStats();
        CHECK(rs.truncated_bytes == 0U);
        CHECK(rs.rebuilt_indexes == 0U);
        CHECK(rs.loaded_rows == 120U);
        CHECK(ledger.Close(true, &err));
    }

    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestPowerLossTruncationAndIdxRebuild (73 B tail truncated, .idx rebuilt & clean reopen)\n";
}

// 6. [高2] Flush failure atomic rollback & Append failure non-duplication
void TestFlushFailureAtomicRollbackAndAppendAtomicity() {
    const std::string dir = MakeTempDir("flush_atomic");
    std::string err;

    ActionLedger ledger;
    ActionLedgerOptions opts;
    opts.batch_flush_rows = 4000U;  // min Clause 28 threshold
    CHECK(ledger.Open(dir, opts, &err));

    // Commit 1st batch (10 rows)
    for (uint32_t i = 0; i < 10U; ++i) {
        ActionRecord r{100ULL + i, 1ULL + i, 42ULL, 1U, 0U, {0x01}};
        CHECK(ledger.Append(r, "2026-12-10", 10U, &err));
    }
    CHECK(ledger.Flush(true, &err));

    const std::string seg_path = dir + "/2026-12-10.seg";
    const uint64_t seg_size_after_b1 = FileSizeOf(seg_path);

    // Queue 20 rows, then make directory read-only so atomic .idx.tmp creation fails during Flush()!
    for (uint32_t i = 0; i < 20U; ++i) {
        ActionRecord r{200ULL + i, 100ULL + i, 43ULL, 2U, 0U, {0x02, 0x03}};
        CHECK(ledger.Append(r, "2026-12-10", 10U, &err));
    }
    CHECK(ledger.PendingRowCount() == 20U);

    CHECK(::chmod(dir.c_str(), 0555) == 0);
    const bool flush_ok = ledger.Flush(true, &err);
    CHECK(!flush_ok);
    CHECK(!ledger.IsPoisoned());
    // .seg MUST have been rolled back via ftruncate to exact pre-write offset!
    CHECK(FileSizeOf(seg_path) == seg_size_after_b1);
    CHECK(ledger.PendingRowCount() == 20U);

    // Restore permissions and retry Flush() -> must succeed with ZERO duplicate rows
    CHECK(::chmod(dir.c_str(), 0755) == 0);
    CHECK(ledger.Flush(true, &err));
    CHECK(ledger.PendingRowCount() == 0U);

    // Test Append() triggering auto-flush at 4,000 rows while dir is read-only:
    // the 4,000th record must NOT stay queued on failure!
    for (uint32_t i = 0; i < 3999U; ++i) {
        ActionRecord r{1000ULL + i, 1000ULL + i, 50ULL, 3U, 0U, {0x04}};
        CHECK(ledger.Append(r, "2026-12-10", 10U, &err));
    }
    CHECK(ledger.PendingRowCount() == 3999U);
    const uint64_t seg_size_before_auto = FileSizeOf(seg_path);

    ActionRecord rec4000{5000ULL, 5000ULL, 9999ULL, 3U, 0U, {0x05}};
    CHECK(::chmod(dir.c_str(), 0555) == 0);
    CHECK(!ledger.Append(rec4000, "2026-12-10", 10U, &err));
    CHECK(ledger.PendingRowCount() == 3999U);  // rec4000 was rolled back from pending_rows_!
    CHECK(FileSizeOf(seg_path) == seg_size_before_auto);

    // Restore permissions and retry Append(rec4000) -> succeeds with exact 4,030 total rows
    CHECK(::chmod(dir.c_str(), 0755) == 0);
    CHECK(ledger.Append(rec4000, "2026-12-10", 10U, &err));
    CHECK(ledger.PendingRowCount() == 0U);
    CHECK(ledger.Close(true, &err));

    // Reopen and verify exact row count (10 + 20 + 4000 = 4030) and zero duplicates of rec4000
    CHECK(ledger.Open(dir, opts, &err));
    uint64_t total = 0;
    uint64_t rec4000_hits = 0;
    CHECK(ledger.ReplayRange(0, UINT64_MAX, [&](const ActionRecord& r) {
        ++total;
        if (r.op_id == 5000ULL) ++rec4000_hits;
        return true;
    }, &err));
    CHECK(total == 4030U);
    CHECK(rec4000_hits == 1U);
    CHECK(ledger.Close(true, &err));

    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestFlushFailureAtomicRollbackAndAppendAtomicity (seg rollback + zero dup retry)\n";
}

// 7. [高3] <32 B partial volume cleanup & orphan .tmp cleanup without EEXIST on same-day retry
void TestPartialVolumeHeaderCleanupAndNoEexist() {
    const std::string dir = MakeTempDir("partial_vol");
    std::string err;

    // Simulate crash windows: 0-byte .seg, 17-byte .seg, and orphan .tmp files
    WriteRawFile(dir + "/2026-12-10.seg", {});
    WriteRawFile(dir + "/2026-12-11.seg", std::vector<uint8_t>(17, 0x58U));
    WriteRawFile(dir + "/2026-12-10.seg.tmp.12345.1", std::vector<uint8_t>(10, 0xAAU));
    WriteRawFile(dir + "/2026-12-10.idx.tmp.12345.2", std::vector<uint8_t>(32, 0xBBU));

    ActionLedger ledger;
    CHECK(ledger.Open(dir, {}, &err));
    const auto rs = ledger.RecoveryStats();
    CHECK(rs.cleaned_partial_volumes == 2U);
    CHECK(rs.cleaned_temp_files == 2U);
    CHECK(rs.truncated_bytes == 17U);
    CHECK(rs.loaded_volumes == 0U);

    // Same-day Append must succeed without EEXIST
    ActionRecord r1{100ULL, 1ULL, 10ULL, 1U, 0U, {}};
    ActionRecord r2{200ULL, 2ULL, 10ULL, 1U, 0U, {}};
    CHECK(ledger.Append(r1, "2026-12-10", 10U, &err));
    CHECK(ledger.Append(r2, "2026-12-11", 11U, &err));
    CHECK(ledger.Close(true, &err));

    CHECK(ledger.Open(dir, {}, &err));
    CHECK(ledger.ListVolumes().size() == 2U);
    CHECK(ledger.RecoveryStats().loaded_rows == 2U);
    CHECK(ledger.Close(true, &err));

    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestPartialVolumeHeaderCleanupAndNoEexist (<32B partial + .tmp cleaned, no EEXIST)\n";
}

// 8. [高4] Mid-volume corruption vs trailing incomplete frame (NEVER silently truncate intact batches)
void TestMidVolumeCorruptionRefusesTruncate() {
    const std::string dir = MakeTempDir("mid_corrupt");
    std::string err;

    {
        ActionLedger ledger;
        CHECK(ledger.Open(dir, {}, &err));
        for (uint32_t b = 0; b < 3U; ++b) {
            for (uint32_t i = 0; i < 10U; ++i) {
                ActionRecord r{1000ULL + b * 100ULL + i, 1ULL + b * 100ULL + i, 77ULL, 1U, 0U, {1, 2, 3, 4}};
                CHECK(ledger.Append(r, "2026-12-10", 10U, &err));
            }
            CHECK(ledger.Flush(true, &err));
        }
        CHECK(ledger.Close(true, &err));
    }

    const std::string seg_path = dir + "/2026-12-10.seg";
    const uint64_t orig_size = FileSizeOf(seg_path);

    // Read full original .seg so we can restore between sub-cases
    std::vector<uint8_t> orig_bytes(orig_size);
    {
        const int fd = ::open(seg_path.c_str(), O_RDONLY);
        CHECK(fd >= 0);
        CHECK(::pread(fd, orig_bytes.data(), orig_size, 0) == static_cast<ssize_t>(orig_size));
        ::close(fd);
    }

    const uint32_t b1_comp_len = ReadU32LELocal(orig_bytes.data() + 32U + 20U);
    const uint64_t b2_offset = 32ULL + 32ULL + b1_comp_len;
    const uint32_t b2_comp_len = ReadU32LELocal(orig_bytes.data() + b2_offset + 20U);
    const uint64_t b3_offset = b2_offset + 32ULL + b2_comp_len;

    // Subcase A: Flip 1 bit in Batch 1 payload (complete-length mid-volume CRC corruption)
    {
        std::vector<uint8_t> bad = orig_bytes;
        bad[32U + 32U] ^= 0x01U;
        WriteRawFile(seg_path, bad);
        ActionLedger ledger;
        CHECK(!ledger.Open(dir, {}, &err));
        CHECK(FileSizeOf(seg_path) == orig_size);  // MUST NOT truncate batches 2 & 3!
    }

    // Subcase B: Corrupt Batch 1 magic byte (mid-volume corrupt header with intact Batch 2 & 3 after)
    {
        std::vector<uint8_t> bad = orig_bytes;
        bad[32U + 1U] = 0x00U;
        WriteRawFile(seg_path, bad);
        ActionLedger ledger;
        CHECK(!ledger.Open(dir, {}, &err));
        CHECK(FileSizeOf(seg_path) == orig_size);  // MUST NOT truncate batches 2 & 3!
    }

    // Subcase C: Flip 1 bit in Batch 3 payload (complete-length last batch CRC corruption)
    {
        std::vector<uint8_t> bad = orig_bytes;
        bad[b3_offset + 32U] ^= 0x80U;
        WriteRawFile(seg_path, bad);
        ActionLedger ledger;
        CHECK(!ledger.Open(dir, {}, &err));
        CHECK(FileSizeOf(seg_path) == orig_size);  // MUST NOT silently truncate complete-length frame!
    }

    // Subcase D: Truncate Batch 3 mid-payload (incomplete trailing frame -> Clause 30 truncates)
    {
        std::vector<uint8_t> torn(orig_bytes.begin(), orig_bytes.begin() + static_cast<std::ptrdiff_t>(b3_offset + 35U));
        WriteRawFile(seg_path, torn);
        ActionLedger ledger;
        CHECK(ledger.Open(dir, {}, &err));
        const auto rs = ledger.RecoveryStats();
        CHECK(rs.loaded_batches == 2U);
        CHECK(rs.loaded_rows == 20U);
        CHECK(rs.truncated_bytes == 35U);
        CHECK(FileSizeOf(seg_path) == b3_offset);
        CHECK(ledger.Close(true, &err));
    }

    // Subcase E: Mid-volume inflated comp_len (DeserializeBatchHeader passes, offset+batch_total > file_size,
    // intact Batch 2 & 3 follow) -> MUST fail Open() and NEVER truncate!
    {
        std::vector<uint8_t> bad = orig_bytes;
        WriteU32LELocal(bad.data() + 32U + 20U, b1_comp_len + 100000U);
        WriteRawFile(seg_path, bad);
        ActionLedger ledger;
        CHECK(!ledger.Open(dir, {}, &err));
        CHECK(FileSizeOf(seg_path) == orig_size);  // File untouched; Batches 2 & 3 preserved!

        // Restoring original bytes confirms volume is still 100% intact (all 3 batches / 30 rows)
        WriteRawFile(seg_path, orig_bytes);
        CHECK(ledger.Open(dir, {}, &err));
        CHECK(ledger.RecoveryStats().loaded_batches == 3U);
        CHECK(ledger.RecoveryStats().loaded_rows == 30U);
        CHECK(ledger.Close(true, &err));
    }

    // Subcase F: Genuine torn tail payload (Batch 3 payload cut off at EOF, no valid batch after)
    // -> Clause 30 truncates torn Batch 3 and recovers Batches 1 & 2 intact.
    {
        const uint64_t torn_len = b3_offset + 32ULL + 1U;
        CHECK(torn_len < orig_size);
        std::vector<uint8_t> torn(orig_bytes.begin(), orig_bytes.begin() + static_cast<std::ptrdiff_t>(torn_len));
        WriteRawFile(seg_path, torn);
        ActionLedger ledger;
        CHECK(ledger.Open(dir, {}, &err));
        const auto rs = ledger.RecoveryStats();
        CHECK(rs.loaded_batches == 2U);
        CHECK(rs.loaded_rows == 20U);
        CHECK(rs.truncated_bytes == torn_len - b3_offset);
        CHECK(FileSizeOf(seg_path) == b3_offset);
        CHECK(ledger.Close(true, &err));
    }

    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestMidVolumeCorruptionRefusesTruncate (mid/end CRC, header & inflated comp_len fail-closed, torn tail truncated)\n";
}

// 9. [中1/中5] Header flags/reserved, formula_version/epoch_id/day_index, ISO date_tag & tick consistency
void TestHeaderValidationVersionEpochDateTagAndTick() {
    // ISO date_tag validation
    CHECK(ActionLedger::IsValidDateTag("2026-12-10"));
    CHECK(ActionLedger::IsValidDateTag("2024-02-29"));  // leap year
    CHECK(!ActionLedger::IsValidDateTag("2026-02-29")); // non-leap year
    CHECK(!ActionLedger::IsValidDateTag("../2026-12-10"));
    CHECK(!ActionLedger::IsValidDateTag("2026/12/10"));
    CHECK(!ActionLedger::IsValidDateTag("2026-13-01"));
    CHECK(!ActionLedger::IsValidDateTag("2026-12-32"));
    CHECK(!ActionLedger::IsValidDateTag("2026-1-1"));
    CHECK(!ActionLedger::IsValidDateTag(""));

    const std::string dir = MakeTempDir("validate");
    std::string err;

    {
        ActionLedger ledger;
        ActionLedgerOptions opts;
        opts.formula_version = 1U;
        opts.epoch_id = 3U;
        CHECK(ledger.Open(dir, opts, &err));

        ActionRecord r{1000ULL, 1ULL, 10ULL, 1U, 0U, {}};
        CHECK(!ledger.Append(r, "../evil", 10U, &err));
        CHECK(!ledger.Append(r, "2026-02-29", 10U, &err));
        CHECK(ledger.Append(r, "2026-12-10", 10U, &err));

        // Wrong day_index on same volume rejected
        CHECK(!ledger.Append(ActionRecord{1001ULL, 2ULL, 10ULL, 1U, 0U, {}}, "2026-12-10", 11U, &err));
        // Wrong calendar delta on next day rejected (2026-12-11 should be day_index 11, not 15)
        CHECK(!ledger.Append(ActionRecord{2000ULL, 3ULL, 10ULL, 1U, 0U, {}}, "2026-12-11", 15U, &err));
        CHECK(ledger.Flush(true, &err));
        // Non-compensation tick regression on next day rejected
        CHECK(!ledger.Append(ActionRecord{500ULL, 4ULL, 10ULL, 1U, 0U, {}}, "2026-12-11", 11U, &err));
        // Compensation row on next day allowed even with lower tick
        CHECK(ledger.Append(ActionRecord{500ULL, 4ULL, 10ULL, 1U, kActionFlagIsCompensation, {}}, "2026-12-11", 11U, &err));
        CHECK(ledger.Close(true, &err));
    }

    // Reopen with different formula_version -> historical read ok, appending to same volume REJECTED
    {
        ActionLedger ledger;
        ActionLedgerOptions opts;
        opts.formula_version = 2U;
        opts.epoch_id = 3U;
        CHECK(ledger.Open(dir, opts, &err));
        CHECK(!ledger.Append(ActionRecord{3000ULL, 5ULL, 10ULL, 1U, 0U, {}}, "2026-12-10", 10U, &err));
        CHECK(ledger.Close(true, &err));
    }

    // Reopen with different epoch_id -> appending to same volume REJECTED
    {
        ActionLedger ledger;
        ActionLedgerOptions opts;
        opts.formula_version = 1U;
        opts.epoch_id = 4U;
        CHECK(ledger.Open(dir, opts, &err));
        CHECK(!ledger.Append(ActionRecord{3000ULL, 5ULL, 10ULL, 1U, 0U, {}}, "2026-12-10", 10U, &err));
        CHECK(ledger.Close(true, &err));
    }

    // Tamper volume header flags != 0 (recomputing header CRC) -> Open() MUST reject
    {
        const std::string seg_path = dir + "/2026-12-10.seg";
        const int fd = ::open(seg_path.c_str(), O_RDWR);
        CHECK(fd >= 0);
        uint8_t hdr[32];
        CHECK(::pread(fd, hdr, 32, 0) == 32);
        hdr[6] = 0x01U;  // non-zero flags
        WriteU32LELocal(hdr + 28, Crc32c(hdr, 28));
        CHECK(::pwrite(fd, hdr, 32, 0) == 32);
        ::close(fd);

        ActionLedger ledger;
        CHECK(!ledger.Open(dir, {}, &err));
    }

    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestHeaderValidationVersionEpochDateTagAndTick (ISO date, version/epoch/day_index/flags)\n";
}

// 10. [中3] batch_flush_rows [4000, 16000] clamping, 65535 actor cap & >64 MiB auto-split
void TestBatchClampActorCapAndOversizedAutoSplit() {
    const std::string dir = MakeTempDir("clamp_split");
    std::string err;

    // Verify Clause 28 clamping: <4000 -> 4000, >16000 -> 16000, 0 -> 8000
    {
        ActionLedger l;
        ActionLedgerOptions o;
        o.batch_flush_rows = 100U;
        CHECK(l.Open(dir, o, &err));
        CHECK(l.EffectiveBatchFlushRows() == 4000U);
        CHECK(l.Close(true, &err));

        o.batch_flush_rows = 70000U;
        CHECK(l.Open(dir, o, &err));
        CHECK(l.EffectiveBatchFlushRows() == 16000U);
        CHECK(l.Close(true, &err));

        o.batch_flush_rows = 0U;
        CHECK(l.Open(dir, o, &err));
        CHECK(l.EffectiveBatchFlushRows() == 8000U);
        CHECK(l.Close(true, &err));
    }

    // Verify EncodeBatchPayload enforces 65,535 distinct actor cap
    {
        std::vector<ActionRecord> too_many(65536U);
        for (uint32_t i = 0; i < 65536U; ++i) {
            too_many[i].tick = 100ULL + i;
            too_many[i].op_id = i;
            too_many[i].actor_id = 1000ULL + i;
        }
        std::vector<uint8_t> raw;
        uint64_t ft = 0, mn = 0, mx = 0;
        CHECK(!ActionLedger::EncodeBatchPayload(too_many, raw, ft, mn, mx, &err));
    }

    // Verify >64 MiB accumulated params auto-splits into multiple batches on Flush()
    {
        ActionLedger ledger;
        ActionLedgerOptions opts;
        opts.enable_zstd = false;  // RAW to keep test fast on 80 MiB payload
        CHECK(ledger.Open(dir, opts, &err));

        // Single record > 64 MiB rejected immediately
        ActionRecord huge{1ULL, 1ULL, 1ULL, 1U, 0U, std::vector<uint8_t>(64U * 1024U * 1024U, 0x11U)};
        CHECK(!ledger.Append(huge, "2026-12-10", 10U, &err));

        // 5 records * 16 MiB = 80 MiB > 64 MiB -> auto-splits into >=2 batches
        constexpr size_t kChunk = 16U * 1024U * 1024U;
        for (uint32_t i = 0; i < 5U; ++i) {
            ActionRecord r;
            r.tick = 1000ULL + i;
            r.op_id = 10ULL + i;
            r.actor_id = 500ULL + i;
            r.action_type = 9U;
            r.params.assign(kChunk, static_cast<uint8_t>(0xA0U + i));
            CHECK(ledger.Append(r, "2026-12-10", 10U, &err));
        }
        CHECK(ledger.Flush(true, &err));

        DailyVolumeSummary sum{};
        CHECK(ledger.GetDailySummary("2026-12-10", sum, &err));
        CHECK(sum.action_count == 5U);
        CHECK(sum.batch_count >= 2U);

        uint32_t seen = 0;
        CHECK(ledger.ReplayRange(0, UINT64_MAX, [&](const ActionRecord& r) {
            CHECK(r.params.size() == kChunk);
            CHECK(r.params[0] == static_cast<uint8_t>(0xA0U + seen));
            CHECK(r.params.back() == static_cast<uint8_t>(0xA0U + seen));
            ++seen;
            return true;
        }, &err));
        CHECK(seen == 5U);
        CHECK(ledger.Close(true, &err));
    }

    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestBatchClampActorCapAndOversizedAutoSplit ([4000,16000] clamp, 65535 cap, 80 MiB split)\n";
}

// 11. [中4] flock single-writer exclusive lock prevents multi-instance concurrent Open()
void TestFlockSingleWriterExclusion() {
    const std::string dir = MakeTempDir("flock");
    std::string err;

    ActionLedger l1;
    ActionLedger l2;
    CHECK(l1.Open(dir, {}, &err));
    CHECK(!l2.Open(dir, {}, &err));  // Must fail while l1 holds flock!
    CHECK(l1.Close(true, &err));
    CHECK(l2.Open(dir, {}, &err));   // Must succeed after l1 releases flock!
    CHECK(l2.Close(true, &err));

    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestFlockSingleWriterExclusion (LOCK_EX|LOCK_NB blocks 2nd instance)\n";
}

// 12. [中6] Decode row_count bounds (no bad_alloc) & reject non-zero dict_id / reserved / batch flags
void TestDecodeBoundsAndHeaderFlagsRejection() {
    std::string err;

    // Forged huge expected_rows on tiny payload must return false without bad_alloc
    std::vector<uint8_t> tiny(32, 0x01U);
    std::vector<ActionRecord> out;
    CHECK(!ActionLedger::DecodeBatchPayload(tiny.data(), tiny.size(), UINT32_MAX, 0, out, &err));
    CHECK(!ActionLedger::DecodeBatchPayload(tiny.data(), tiny.size(), 1000000U, 0, out, &err));

    const std::string dir = MakeTempDir("hdr_flags");
    {
        ActionLedger ledger;
        CHECK(ledger.Open(dir, {}, &err));
        CHECK(ledger.Append(ActionRecord{100ULL, 1ULL, 10ULL, 1U, 0U, {1, 2}}, "2026-12-10", 10U, &err));
        CHECK(ledger.Close(true, &err));
    }

    const std::string seg_path = dir + "/2026-12-10.seg";
    const uint64_t fsize = FileSizeOf(seg_path);
    std::vector<uint8_t> orig(fsize);
    {
        const int fd = ::open(seg_path.c_str(), O_RDONLY);
        CHECK(fd >= 0);
        CHECK(::pread(fd, orig.data(), fsize, 0) == static_cast<ssize_t>(fsize));
        ::close(fd);
    }

    auto test_tamper = [&](size_t byte_off, uint8_t val) {
        std::vector<uint8_t> bad = orig;
        bad[32U + byte_off] = val;
        // Recompute batch CRC so only header field validation catches it
        const uint32_t comp_len = ReadU32LELocal(bad.data() + 32U + 20U);
        uint32_t crc = Crc32cInit();
        crc = Crc32cUpdate(crc, bad.data() + 32U, 24);
        crc = Crc32cUpdate(crc, bad.data() + 64U, comp_len);
        WriteU32LELocal(bad.data() + 32U + 24U, Crc32cFinal(crc));
        WriteRawFile(seg_path, bad);

        // Append a second valid batch after it so it's detected as mid-volume/invalid
        ActionLedger ledger;
        // Note: if it's the sole batch at EOF and DeserializeBatchHeader fails, it would be treated
        // as trailing garbage unless we verify DeserializeBatchHeader rejects it. To verify rejection
        // directly, append a valid 2nd batch right after the tampered batch!
        std::vector<uint8_t> two_batches = bad;
        two_batches.insert(two_batches.end(), orig.begin() + 32, orig.end());
        WriteRawFile(seg_path, two_batches);
        CHECK(!ledger.Open(dir, {}, &err));
    };

    test_tamper(0U, 0x01U);   // non-zero batch flags (low byte of magic_flags)
    test_tamper(3U, 0x01U);   // non-zero dict_id
    test_tamper(28U, 0x01U);  // non-zero reserved

    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestDecodeBoundsAndHeaderFlagsRejection (no bad_alloc, non-zero flags/dict_id/reserved rejected)\n";
}

}  // namespace

int main() {
    TestCounterRng();
    TestZigZagAndVarint();
    TestColumnarBatchZstdAndCloseSync();
    TestDailyRolloverCompensationAndActorFilter();
    TestPowerLossTruncationAndIdxRebuild();
    TestFlushFailureAtomicRollbackAndAppendAtomicity();
    TestPartialVolumeHeaderCleanupAndNoEexist();
    TestMidVolumeCorruptionRefusesTruncate();
    TestHeaderValidationVersionEpochDateTagAndTick();
    TestBatchClampActorCapAndOversizedAutoSplit();
    TestFlockSingleWriterExclusion();
    TestDecodeBoundsAndHeaderFlagsRejection();
    std::cout << "ALL 12 ACTION_LEDGER TEST GROUPS PASSED!\n";
    return 0;
}
