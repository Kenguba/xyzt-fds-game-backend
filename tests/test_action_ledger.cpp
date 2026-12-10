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
    std::string cmd = "rm -rf '" + dir + "'";
    const int rc = std::system(cmd.c_str());
    (void)rc;
}

void AppendGarbageToFile(const std::string& path, const std::vector<uint8_t>& bytes) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_APPEND);
    CHECK(fd >= 0);
    const ssize_t n = ::write(fd, bytes.data(), bytes.size());
    CHECK(n == static_cast<ssize_t>(bytes.size()));
    ::fdatasync(fd);
    ::close(fd);
}

void TestCounterRng() {
    // Determinism & domain separation
    const uint64_t h1 = CounterRng::Hash64(0x1234ULL, 1ULL, 1000ULL, 42ULL, 0U);
    const uint64_t h2 = CounterRng::Hash64(0x1234ULL, 1ULL, 1000ULL, 42ULL, 0U);
    const uint64_t h3 = CounterRng::Hash64(0x1234ULL, 2ULL, 1000ULL, 42ULL, 0U);
    const uint64_t h4 = CounterRng::Hash64(0x1234ULL, 1ULL, 1000ULL, 42ULL, 1U);
    CHECK(h1 == h2);
    CHECK(h1 != h3);
    CHECK(h1 != h4);

    // Lemire unbiased range check over 100,000 samples into [0, 10)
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
    CHECK(chi2 < 30.0);  // df=9, p=0.0004 critical value ~30

    // 64-bit Lemire range check
    for (uint64_t i = 0; i < 1000; ++i) {
        const uint64_t v = CounterRng::RangeU64(0xFEEDFACEULL, 99ULL, i, i * 3ULL, 0U, 1000003ULL);
        CHECK(v < 1000003ULL);
    }
    CHECK(CounterRng::RangeU32(1, 1, 1, 1, 0, 1) == 0U);
    CHECK(CounterRng::RangeU64(1, 1, 1, 1, 0, 1) == 0ULL);

    std::cout << "[PASS] TestCounterRng (SplitMix64 domain-separated, Lemire chi2="
              << std::fixed << std::setprecision(2) << chi2 << ")\n";
}

void TestZigZagAndVarint() {
    // Clause 28 requirement: normal delta_tick 0..63 occupies exact 1 byte in ZigZag+LEB128
    for (int64_t v = 0; v <= 63; ++v) {
        std::vector<uint8_t> buf;
        EncodeZigZagLEB128(v, buf);
        CHECK(buf.size() == 1U);
        size_t pos = 0;
        int64_t out = 0;
        CHECK(DecodeZigZagLEB128(buf.data(), buf.size(), pos, out));
        CHECK(out == v && pos == 1U);
    }

    // Negative deltas (crash window b compensation) and 64-bit extremes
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

void TestColumnarBatchAndZstdCompression() {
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
        // Compact 4-byte gameplay action parameter (e.g., quantized move/skill target)
        r.params = {
            static_cast<uint8_t>(i & 0xFFU),
            static_cast<uint8_t>((i >> 8U) & 0x0FU),
            static_cast<uint8_t>(r.action_type & 0xFFU),
            0x01U,
        };
        expected.push_back(r);
        CHECK(ledger.Append(r, "2026-12-10", 10U, &err));
    }
    CHECK(ledger.PendingRowCount() == 0U);  // auto-flushed at 16,000 rows

    DailyVolumeSummary sum{};
    CHECK(ledger.GetDailySummary("2026-12-10", sum, &err));
    CHECK(sum.action_count == kRows);
    CHECK(sum.batch_count == 1U);
    CHECK(sum.idx_bytes == 32U);
    const double total_b_per_row = static_cast<double>(sum.seg_bytes + sum.idx_bytes) / kRows;
    CHECK(total_b_per_row < 6.0);  // Zstd L3 columnar compression far smaller than raw

    // Replay all and verify bit-for-bit equality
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
    std::cout << "[PASS] TestColumnarBatchAndZstdCompression (16,000 rows, seg="
              << sum.seg_bytes << " B, idx=" << sum.idx_bytes << " B, "
              << std::fixed << std::setprecision(3) << total_b_per_row << " B/row)\n";
}

void TestDailyRolloverCompensationAndActorFilter() {
    const std::string dir = MakeTempDir("rollover");
    ActionLedger ledger;
    ActionLedgerOptions opts;
    opts.batch_flush_rows = 100U;
    opts.formula_version = 2U;
    opts.epoch_id = 1U;
    std::string err;
    CHECK(ledger.Open(dir, opts, &err));

    // Day 1: 150 rows (1 auto-flushed batch of 100 + 50 pending flushed on day rollover)
    for (uint32_t i = 0; i < 150U; ++i) {
        ActionRecord r;
        r.tick = 1000ULL + i;
        r.op_id = 1ULL + i;
        r.actor_id = (i < 100U) ? 1001ULL : 2002ULL;
        r.action_type = 10U;
        r.flags = 0U;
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
    // Forced flush below 4,000 rows (simulates checkpoint/shutdown)
    CHECK(ledger.Flush(true, &err));

    const auto vols = ledger.ListVolumes();
    CHECK(vols.size() == 2U);
    CHECK(vols[0] == "2026-12-09" && vols[1] == "2026-12-10");

    // Verify negative delta_tick compensation row is found by range [1940, 1960]
    std::vector<ActionRecord> comp_hits;
    CHECK(ledger.ReplayRange(1940ULL, 1960ULL, [&](const ActionRecord& r) {
        comp_hits.push_back(r);
        return true;
    }, &err));
    CHECK(comp_hits.size() == 1U);
    CHECK(comp_hits[0].tick == 1950ULL && comp_hits[0].op_id == 199ULL);
    CHECK((comp_hits[0].flags & kActionFlagIsCompensation) != 0U);
    CHECK((comp_hits[0].flags & kActionFlagRequiresAudit) != 0U);

    // Verify actor-filtered replay (simulates reported account review / freeze extraction)
    std::unordered_set<uint64_t> target_actors = {2002ULL, 3003ULL};
    std::vector<ActionRecord> actor_hits;
    CHECK(ledger.ReplayForActors(0ULL, UINT64_MAX, target_actors, [&](const ActionRecord& r) {
        actor_hits.push_back(r);
        return true;
    }, &err));
    CHECK(actor_hits.size() == 52U);  // 50 from actor 2002 + 2 from actor 3003

    CHECK(ledger.Close(true, &err));
    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestDailyRolloverCompensationAndActorFilter (2 days, negative delta_tick, actor prune)\n";
}

void TestPowerLossTruncationAndIdxRebuild() {
    const std::string dir = MakeTempDir("recovery");
    std::string err;

    {
        ActionLedger ledger;
        ActionLedgerOptions opts;
        opts.batch_flush_rows = 50U;
        CHECK(ledger.Open(dir, opts, &err));
        for (uint32_t i = 0; i < 120U; ++i) {
            ActionRecord r{5000ULL + i, 1000ULL + i, 777ULL + (i % 5U), 3U, 0U, {1, 2}};
            CHECK(ledger.Append(r, "2026-12-10", 10U, &err));
        }
        CHECK(ledger.Close(true, &err));  // 3 batches: 50 + 50 + 20 = 120 rows
    }

    const std::string seg_path = dir + "/2026-12-10.seg";
    const std::string idx_path = dir + "/2026-12-10.idx";

    // Inject 73 bytes of torn-write trailing garbage into .seg and delete .idx
    std::vector<uint8_t> garbage(73, 0xEEU);
    garbage[1] = kLedgerBatchMagicByte;  // fake magic to test CRC/length rejection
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

    // Corrupt .idx content (wrong byte) while .seg is clean -> must auto-rebuild from .seg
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

void TestActorTableOverflowAutoFlush() {
    const std::string dir = MakeTempDir("actor_cap");
    ActionLedger ledger;
    ActionLedgerOptions opts;
    opts.batch_flush_rows = 70000U;  // larger than 65,535 distinct actor cap
    std::string err;
    CHECK(ledger.Open(dir, opts, &err));

    constexpr uint32_t kTotal = 65600U;
    for (uint32_t i = 0; i < kTotal; ++i) {
        ActionRecord r{100ULL + i, 1ULL + i, 1000000ULL + i, 1U, 0U, {}};
        CHECK(ledger.Append(r, "2026-12-10", 10U, &err));
    }
    CHECK(ledger.Flush(true, &err));

    DailyVolumeSummary sum{};
    CHECK(ledger.GetDailySummary("2026-12-10", sum, &err));
    CHECK(sum.action_count == kTotal);
    CHECK(sum.batch_count == 2U);  // auto-split at 65,535 distinct actors + remaining 65

    uint32_t count = 0;
    CHECK(ledger.ReplayRange(0, UINT64_MAX, [&](const ActionRecord& r) {
        CHECK(r.actor_id == 1000000ULL + count);
        ++count;
        return true;
    }, &err));
    CHECK(count == kTotal);

    CHECK(ledger.Close(true, &err));
    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestActorTableOverflowAutoFlush (65,600 distinct actors auto-split into 2 batches)\n";
}

}  // namespace

int main() {
    TestCounterRng();
    TestZigZagAndVarint();
    TestColumnarBatchAndZstdCompression();
    TestDailyRolloverCompensationAndActorFilter();
    TestPowerLossTruncationAndIdxRebuild();
    TestActorTableOverflowAutoFlush();
    std::cout << "ALL 6 ACTION_LEDGER TEST GROUPS PASSED!\n";
    return 0;
}
