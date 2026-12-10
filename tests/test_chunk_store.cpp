#include "../server/src/core/ChunkBlob.h"
#include "../server/src/core/ChunkKey.h"
#include "../server/src/core/ChunkStore.h"
#include "../server/src/core/Crc32c.h"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace xyzt::core;

namespace {

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " (" << #cond << ")\n"; \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

std::string MakeTempDir(const std::string& tag) {
    std::string tmpl = "/tmp/xyzt_item1_" + tag + "_XXXXXX";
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

void TestCrc32c() {
    // RFC 3720 / iSCSI canonical CRC-32C check value for ASCII "123456789" is 0xE3069283.
    const char* vec = "123456789";
    const uint32_t c = Crc32c(vec, 9);
    CHECK(c == 0xE3069283U);

    // Incremental update must match one-shot.
    uint32_t inc = Crc32cInit();
    inc = Crc32cUpdate(inc, vec, 4);
    inc = Crc32cUpdate(inc, vec + 4, 5);
    CHECK(Crc32cFinal(inc) == 0xE3069283U);

    // Empty input CRC-32C == 0.
    CHECK(Crc32c("", 0) == 0U);
    std::cout << "[PASS] TestCrc32c (RFC3720=0xE3069283, incremental, empty)\n";
}

void TestChunkKeyAndMorton() {
    // Boundary coordinates + nested layer_depth & parent_prefix
    const struct {
        uint8_t depth;
        uint16_t prefix;
        int32_t cx, cy, cz;
    } cases[] = {
        {0, 0, 0, 0, 0},
        {0, 0, -32768, -32768, -32768},
        {15, 4095, 32767, 32767, 32767},
        {3, 1234, -17, 42, -999},
    };
    for (const auto& tc : cases) {
        uint64_t k = 0;
        CHECK(MakeChunkKey(tc.depth, tc.prefix, tc.cx, tc.cy, tc.cz, k));
        const ChunkKeyParts p = UnpackChunkKey(k);
        CHECK(p.layer_depth == tc.depth);
        CHECK(p.parent_prefix == tc.prefix);
        CHECK(p.cx == tc.cx && p.cy == tc.cy && p.cz == tc.cz);
    }

    // Out-of-range rejection (parent_prefix exhaustion & coord bounds)
    uint64_t bad = 0;
    CHECK(!MakeChunkKey(16, 0, 0, 0, 0, bad));
    CHECK(!MakeChunkKey(0, 4096, 0, 0, 0, bad));
    CHECK(!MakeChunkKey(0, 0, -32769, 0, 0, bad));
    CHECK(!MakeChunkKey(0, 0, 0, 32768, 0, bad));

    // World mm <-> (ChunkKey, local_morton48) round-trip including negative coords
    const int64_t coords[][3] = {
        {0, 0, 0},
        {63999, 63999, 63999},
        {-1, -1, -1},
        {-64000, -64001, 128005},
        {1000000000LL, -2000000000LL, 333333333LL},
    };
    for (const auto& c : coords) {
        uint64_t ck = 0;
        uint64_t lm = 0;
        CHECK(WorldMmToChunkAndLocal(1, 77, c[0], c[1], c[2], ck, lm));
        int64_t rx = 0, ry = 0, rz = 0;
        ChunkAndLocalToWorldMm(ck, lm, rx, ry, rz);
        CHECK(rx == c[0] && ry == c[1] && rz == c[2]);
    }

    // 27-neighbor enumeration
    uint64_t center = 0;
    CHECK(MakeChunkKey(0, 0, 10, -5, 2, center));
    std::array<uint64_t, 27> nbrs{};
    CHECK(CollectNeighbors27(center, nbrs) == 27U);

    // Corner has 8 valid neighbors
    uint64_t corner = 0;
    CHECK(MakeChunkKey(0, 0, -32768, -32768, -32768, corner));
    CHECK(CollectNeighbors27(corner, nbrs) == 8U);

    std::cout << "[PASS] TestChunkKeyAndMorton (64-bit layout, bounds, mm round-trip, 27-neighbors)\n";
}

void TestChunkBlobPalettesAndDeltaBitmap() {
    std::mt19937_64 rng(20261210ULL);
    const size_t palette_targets[] = {1, 12, 128, 300};
    const uint8_t expected_bits[] = {0, 4, 8, 16};

    for (size_t t = 0; t < 4; ++t) {
        const size_t unique_tpl = palette_targets[t];
        const size_t obj_count = (unique_tpl > 244) ? 500 : 244;
        std::vector<ChunkObjectRecord> objs;
        objs.reserve(obj_count);

        for (size_t i = 0; i < obj_count; ++i) {
            ChunkObjectRecord r{};
            r.morton48 = EncodeMorton48(static_cast<uint16_t>(rng() % 64000),
                                        static_cast<uint16_t>(rng() % 64000),
                                        static_cast<uint16_t>(rng() % 64000));
            r.template_id = 1000U + static_cast<uint32_t>(i % unique_tpl);
            r.yaw_u16 = static_cast<uint16_t>(rng() & 0xFFFFU);
            r.scale_state = static_cast<uint8_t>(rng() & 0xFFU);
            // Half cases all-zero delta_t (O(1) fast path), half with sparse non-zero delta_t.
            r.delta_t = (t % 2 == 0) ? 0ULL : ((i % 7 == 0) ? (rng() % 1000000ULL + 1ULL) : 0ULL);
            objs.push_back(r);
        }

        std::vector<uint8_t> blob;
        std::string err;
        CHECK(EncodeChunkBlobV1(objs, blob, &err));

        ChunkBlobHeader hdr{};
        std::vector<ChunkObjectRecord> decoded;
        CHECK(DecodeChunkBlobV1(blob.data(), blob.size(), decoded, &hdr, &err));
        CHECK(hdr.blob_version == 1U);
        CHECK(hdr.palette_bits == expected_bits[t]);
        CHECK(hdr.object_count == obj_count);
        CHECK(hdr.palette_count == unique_tpl);
        CHECK(decoded.size() == obj_count);
        if (t % 2 == 0) {
            CHECK((hdr.flags & kChunkBlobFlagHasAnyDelta) == 0U);
        } else {
            CHECK((hdr.flags & kChunkBlobFlagHasAnyDelta) != 0U);
        }

        // Verify sorted ascending morton48 & zero-allocation binary search
        for (size_t i = 1; i < decoded.size(); ++i) {
            CHECK(decoded[i - 1].morton48 <= decoded[i].morton48);
        }
        size_t found_idx = 0;
        CHECK(BinarySearchMorton48(blob.data(), blob.size(), decoded[obj_count / 2].morton48, found_idx));
        CHECK(decoded[found_idx].morton48 == decoded[obj_count / 2].morton48);
    }

    // Empty chunk (0 objects) round-trip
    std::vector<ChunkObjectRecord> empty_objs;
    std::vector<uint8_t> empty_blob;
    std::vector<ChunkObjectRecord> empty_dec;
    CHECK(EncodeChunkBlobV1(empty_objs, empty_blob));
    CHECK(empty_blob.size() == 16U);
    CHECK(DecodeChunkBlobV1(empty_blob.data(), empty_blob.size(), empty_dec));
    CHECK(empty_dec.empty());

    std::cout << "[PASS] TestChunkBlobPalettesAndDeltaBitmap (0/4/8/16-bit, has_delta bitmap, binary search)\n";
}

void TestChunkStoreCrudRotationAndConcurrentPread() {
    const std::string dir = MakeTempDir("crud");
    ChunkStore store;
    std::string err;
    CHECK(store.Open(dir, 0U, 100ULL, &err));

    // Empty hot segment rotation must be skipped (convergence rule 4)
    CHECK(store.RotateHotSegment(200ULL, true, &err));
    CHECK(store.Stats().segment_count == 1U);
    CHECK(store.Stats().active_hot_file_id == 1U);

    // Insert 4,096 chunks (~244 objects each -> ~1,000,000 objects? Use 244 objs for 256 chunks
    // and verify exact 64 B/chunk overhead across 4,096 chunks!)
    std::vector<ChunkObjectRecord> sample_objs(244);
    for (size_t i = 0; i < 244; ++i) {
        sample_objs[i].morton48 = EncodeMorton48(static_cast<uint16_t>(i * 250), 1000, 2000);
        sample_objs[i].template_id = 10U + static_cast<uint32_t>(i % 16);
        sample_objs[i].yaw_u16 = static_cast<uint16_t>(i * 100);
        sample_objs[i].scale_state = 1U;
        sample_objs[i].delta_t = 0U;
    }
    std::vector<uint8_t> sample_blob;
    CHECK(EncodeChunkBlobV1(sample_objs, sample_blob, &err));

    constexpr size_t kNumChunks = 4096;
    std::vector<uint64_t> keys(kNumChunks);
    for (size_t i = 0; i < kNumChunks; ++i) {
        const int32_t cx = static_cast<int32_t>(i % 16);
        const int32_t cy = static_cast<int32_t>((i / 16) % 16);
        const int32_t cz = static_cast<int32_t>(i / 256);
        CHECK(MakeChunkKey(0, 0, cx, cy, cz, keys[i]));
        CHECK(store.PutChunk(keys[i], 1000ULL + i, sample_blob.data(),
                             static_cast<uint32_t>(sample_blob.size()), false, &err));
    }
    CHECK(store.SyncHot(&err));

    // Verify exact per-chunk disk overhead: 32 B record header + 32 B hint = 64 B/chunk
    struct stat chk_st{}, hint_st{};
    CHECK(::stat((dir + "/seg_000001.chk").c_str(), &chk_st) == 0);
    CHECK(::stat((dir + "/seg_000001.hint").c_str(), &hint_st) == 0);
    const uint64_t total_payload = static_cast<uint64_t>(kNumChunks) * sample_blob.size();
    const uint64_t total_disk = static_cast<uint64_t>(chk_st.st_size) + static_cast<uint64_t>(hint_st.st_size);
    const double overhead_per_chunk =
        static_cast<double>(total_disk - total_payload) / static_cast<double>(kNumChunks);
    const double bytes_per_obj =
        static_cast<double>(total_disk) / static_cast<double>(kNumChunks * 244ULL);
    CHECK(overhead_per_chunk <= 64.02);

    // Concurrent multi-threaded pread while rotating & updating
    CHECK(store.RotateHotSegment(5000ULL, true, &err));
    CHECK(store.Stats().segment_count == 2U);
    CHECK(store.Stats().active_hot_file_id == 2U);

    // Overwrite chunk 0 and delete chunk 1 in segment 2
    std::vector<uint8_t> updated_blob = sample_blob;
    sample_objs[0].yaw_u16 = 54321U;
    CHECK(EncodeChunkBlobV1(sample_objs, updated_blob, &err));
    CHECK(store.PutChunk(keys[0], 6000ULL, updated_blob.data(),
                         static_cast<uint32_t>(updated_blob.size()), true, &err));
    CHECK(store.DeleteChunk(keys[1], 6001ULL, true, &err));

    std::atomic<bool> ok{true};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t) {
        readers.emplace_back([&, t]() {
            std::vector<uint8_t> got;
            uint64_t bt = 0;
            for (size_t i = static_cast<size_t>(t); i < kNumChunks; i += 4) {
                if (i == 1) {
                    if (store.Contains(keys[1])) {
                        ok.store(false);
                    }
                    continue;
                }
                if (!store.GetChunk(keys[i], got, &bt, nullptr)) {
                    ok.store(false);
                    return;
                }
                if (i == 0) {
                    if (bt != 6000ULL || got != updated_blob) {
                        ok.store(false);
                        return;
                    }
                } else if (bt != 1000ULL + i || got != sample_blob) {
                    ok.store(false);
                    return;
                }
            }
        });
    }
    for (auto& th : readers) {
        th.join();
    }
    CHECK(ok.load());

    store.Close();
    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestChunkStoreCrudRotationAndConcurrentPread (4096 chunks, overhead="
              << overhead_per_chunk << " B/chunk, " << bytes_per_obj << " B/obj, 4-thread pread)\n";
}

void TestPowerLossTruncationHintRebuildAndOrphanCleanup() {
    const std::string dir = MakeTempDir("recovery");
    std::string err;

    std::vector<ChunkObjectRecord> objs(8);
    for (size_t i = 0; i < 8; ++i) {
        objs[i].morton48 = EncodeMorton48(static_cast<uint16_t>(i * 100), 10, 20);
        objs[i].template_id = 42U;
        objs[i].yaw_u16 = static_cast<uint16_t>(i);
        objs[i].scale_state = 1U;
    }
    std::vector<uint8_t> blob;
    CHECK(EncodeChunkBlobV1(objs, blob, &err));

    std::vector<uint64_t> keys(64);
    {
        ChunkStore store;
        CHECK(store.Open(dir, 7U, 10ULL, &err));
        for (size_t i = 0; i < keys.size(); ++i) {
            CHECK(MakeChunkKey(0, 0, static_cast<int32_t>(i), 0, 0, keys[i]));
            CHECK(store.PutChunk(keys[i], 100ULL + i, blob.data(),
                                 static_cast<uint32_t>(blob.size()), false, &err));
        }
        CHECK(store.SyncHot(&err));
        store.Close();
    }

    // 1. Inject trailing partial/corrupt bytes into seg_000001.chk (simulating power-loss mid-write)
    const std::string chk_path = dir + "/seg_000001.chk";
    const std::string hint_path = dir + "/seg_000001.hint";
    std::vector<uint8_t> garbage(57, 0xA5U);
    garbage[5] = 0xFFU;  // corrupt header/payload
    AppendGarbageToFile(chk_path, garbage);

    // 2. Corrupt/truncate .hint (lagging behind .chk)
    CHECK(::truncate(hint_path.c_str(), 100) == 0);

    // 3. Drop orphan segment files not in MANIFEST
    {
        std::ofstream orphan1(dir + "/seg_000099.chk", std::ios::binary);
        orphan1 << "orphan";
        std::ofstream orphan2(dir + "/seg_000099.hint", std::ios::binary);
        orphan2 << "orphan";
        std::ofstream orphan3(dir + "/MANIFEST.tmp", std::ios::binary);
        orphan3 << "partial";
    }

    // Reopen and verify automatic recovery: tail truncated, .hint rebuilt from .chk, orphans cleaned
    {
        ChunkStore store;
        CHECK(store.Open(dir, 7U, 20ULL, &err));
        const auto rec = store.RecoveryStats();
        CHECK(rec.truncated_bytes == garbage.size());
        CHECK(rec.rebuilt_hints == 1U);
        CHECK(rec.cleaned_orphans == 3U);
        CHECK(store.Stats().live_chunks == keys.size());

        for (size_t i = 0; i < keys.size(); ++i) {
            std::vector<uint8_t> got;
            uint64_t bt = 0;
            CHECK(store.GetChunk(keys[i], got, &bt, &err));
            CHECK(bt == 100ULL + i);
            CHECK(got == blob);
        }
        store.Close();
    }

    // 4. Delete .hint completely and verify rebuild from .chk
    CHECK(::unlink(hint_path.c_str()) == 0);
    {
        ChunkStore store;
        CHECK(store.Open(dir, 7U, 30ULL, &err));
        CHECK(store.RecoveryStats().rebuilt_hints == 1U);
        CHECK(store.Stats().live_chunks == keys.size());
        store.Close();
    }

    // 5. Reopen cleanly: zero truncation, zero hint rebuilds
    {
        ChunkStore store;
        CHECK(store.Open(dir, 7U, 40ULL, &err));
        CHECK(store.RecoveryStats().truncated_bytes == 0ULL);
        CHECK(store.RecoveryStats().rebuilt_hints == 0U);
        CHECK(store.Stats().live_chunks == keys.size());
        store.Close();
    }

    RemoveDirRecursive(dir);
    std::cout << "[PASS] TestPowerLossTruncationHintRebuildAndOrphanCleanup (57B tail cut, .hint mismatch/missing rebuild, 3 orphans cleaned)\n";
}

}  // namespace

int main() {
    TestCrc32c();
    TestChunkKeyAndMorton();
    TestChunkBlobPalettesAndDeltaBitmap();
    TestChunkStoreCrudRotationAndConcurrentPread();
    TestPowerLossTruncationHintRebuildAndOrphanCleanup();
    std::cout << "ALL ITEM-1 CHUNKSTORE TESTS PASSED.\n";
    return 0;
}
