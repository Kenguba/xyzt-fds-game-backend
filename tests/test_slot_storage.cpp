// tests/test_slot_storage.cpp — 统一一位置一模型存储、跨块原子事务、种子差异墓碑与340栋迁移实测
#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "core/SlotStorage.h"
#include "db/Database.h"
#include "modules/map/MapModule.h"
#include "net/HttpServer.h"
#include "util/Clock.h"

using namespace xyzt::core;

static void TestGroup1ConcurrentRaceAndIdempotency() {
  SlotWorldIndex idx;
  std::string err; bool rep = false;
  assert(idx.ApproveRect(1, 0, 1001, 0, 0, 2, 2, "appr-g1", 16, err, rep) == 200);
  // 禁止无模型空位写入
  SlotMutateReq bad;
  bad.map_id = 1; bad.actor_uid = 1001; bad.op = SlotMutateOp::Put;
  bad.cx = 0; bad.cz = 0; bad.gx = 3; bad.gz = 4; bad.template_id = 0;
  assert(idx.Mutate(bad).http_status == 400);

  // 8 线程并发抢写同一位置：仅 1 线程成功，其余 7 线程 409 slot_occupied
  std::atomic<int> okCnt{0}, conflictCnt{0};
  std::vector<std::thread> ths;
  for (int i = 0; i < 8; ++i) {
    ths.emplace_back([&, i]() {
      SlotMutateReq req;
      req.map_id = 1; req.actor_uid = 1001; req.op = SlotMutateOp::Put;
      req.op_id = "race-" + std::to_string(i);
      req.cx = 0; req.cz = 0; req.gx = 3; req.gz = 4; req.template_id = static_cast<uint16_t>(10 + i);
      auto r = idx.Mutate(req);
      if (r.http_status == 200) ++okCnt;
      else if (r.http_status == 409 && r.code == "slot_occupied") ++conflictCnt;
    });
  }
  for (auto& t : ths) t.join();
  assert(okCnt.load() == 1 && conflictCnt.load() == 7);

  // op_id 幂等重放 + CAS expected_rev 冲突校验
  SlotMutateReq r1;
  r1.map_id = 1; r1.actor_uid = 1001; r1.op = SlotMutateOp::Replace;
  r1.op_id = "rep-1"; r1.expected_rev = 1;
  r1.cx = 0; r1.cz = 0; r1.gx = 3; r1.gz = 4; r1.template_id = 99;
  auto res1 = idx.Mutate(r1);
  assert(res1.http_status == 200 && res1.rev == 2 && !res1.idempotent_replay);
  auto res1_again = idx.Mutate(r1);
  assert(res1_again.http_status == 200 && res1_again.rev == 2 && res1_again.idempotent_replay);

  SlotMutateReq stale = r1;
  stale.op_id = "rep-2"; stale.expected_rev = 1; stale.template_id = 100;
  auto resStale = idx.Mutate(stale);
  assert(resStale.http_status == 409 && resStale.code == "rev_mismatch" && resStale.rev == 2 && resStale.current_template_id == 99);
  std::printf("[PASS] Group 1: 8-thread same-slot race (1 ok, 7x409), template_id>0, op_id idempotency & CAS 409\n");
}

static void TestGroup2CrossChunkAtomicLargeBuilding() {
  SlotWorldIndex idx;
  std::string err; bool rep = false;
  assert(idx.ApproveRect(1, 0, 2001, 0, 0, 3, 2, "appr-g2", 16, err, rep) == 200);

  // 2x2 大建筑横跨 Chunk (0,0) 与 (1,0)：gx=15, gz=5 -> (0,0):(15,5),(15,6) + (1,0):(0,5),(0,6)
  SlotMutateReq put;
  put.map_id = 1; put.actor_uid = 2001; put.op = SlotMutateOp::Put; put.op_id = "big-put";
  put.cx = 0; put.cz = 0; put.gx = 15; put.gz = 5; put.template_id = 501;
  put.span_x = 2; put.span_z = 2; put.span_y = 1;
  assert(idx.Mutate(put).http_status == 200);

  uint64_t ck0 = 0, ck1 = 0;
  MakeMapChunkKey(0, 0, 0, 0, ck0);
  MakeMapChunkKey(0, 1, 0, 0, ck1);
  assert(idx.GetChunkDiffSlots(1, ck0).size() == 2);
  assert(idx.GetChunkDiffSlots(1, ck1).size() == 2);

  // 在跨块占用格 (1,0):(0,6) 上叠放必须被拒 409
  SlotMutateReq overlap;
  overlap.map_id = 1; overlap.actor_uid = 2001; overlap.op = SlotMutateOp::Put; overlap.op_id = "ov-1";
  overlap.cx = 1; overlap.cz = 0; overlap.gx = 0; overlap.gz = 6; overlap.template_id = 502;
  assert(idx.Mutate(overlap).http_status == 409);

  // 跨块原子移动至 (1,0):(15,5) 跨 (1,0) & (2,0)
  SlotMutateReq mv;
  mv.map_id = 1; mv.actor_uid = 2001; mv.op = SlotMutateOp::Move; mv.op_id = "big-mv";
  mv.cx = 0; mv.cz = 0; mv.gx = 15; mv.gz = 5;
  mv.dst_cx = 1; mv.dst_cz = 0; mv.dst_gx = 15; mv.dst_gz = 5;
  assert(idx.Mutate(mv).http_status == 200);
  assert(idx.GetChunkDiffSlots(1, ck0).empty());

  // 原子删除：两块全部清理，零幽灵占用
  SlotMutateReq del;
  del.map_id = 1; del.actor_uid = 2001; del.op = SlotMutateOp::Delete; del.op_id = "big-del";
  del.cx = 1; del.cz = 0; del.gx = 15; del.gz = 5;
  assert(idx.Mutate(del).http_status == 200);
  uint64_t ck2 = 0; MakeMapChunkKey(0, 2, 0, 0, ck2);
  assert(idx.GetChunkDiffSlots(1, ck1).empty());
  assert(idx.GetChunkDiffSlots(1, ck2).empty());
  assert(idx.ModifiedChunkCount() == 0);
  std::printf("[PASS] Group 2: Cross-chunk 2x2 large building atomic put/overlap-409/move/delete (0 ghost cells)\n");
}

static void TestGroup3MultiFloorAndMultiLayer() {
  SlotWorldIndex idx;
  std::string err; bool rep = false;
  assert(idx.ApproveRect(1, 0, 3001, 0, 0, 1, 1, "appr-g3", 16, err, rep) == 200);

  auto putCell = [&](uint8_t layer, int8_t floor, uint16_t tid, const char* op) {
    SlotMutateReq r;
    r.map_id = 1; r.actor_uid = 3001; r.op = SlotMutateOp::Put; r.op_id = op;
    r.cx = 0; r.cz = 0; r.layer = layer; r.floor_idx = floor; r.gx = 7; r.gz = 7; r.template_id = tid;
    return idx.Mutate(r).http_status;
  };
  // 同 (gx=7,gz=7) 地下 B1 + 地面 F0 + 二层 F1 共存
  assert(putCell(0, -1, 101, "f-b1") == 200);
  assert(putCell(0, 0, 102, "f-0") == 200);
  assert(putCell(0, 1, 103, "f-1") == 200);
  // 同层同格冲突 409
  assert(putCell(0, 0, 104, "f-0-dup") == 409);
  // 物件/植被/街具层共存不与建筑层冲突
  assert(putCell(static_cast<uint8_t>(SlotLayer::Prop), 0, 201, "l-prop") == 200);
  assert(putCell(static_cast<uint8_t>(SlotLayer::Foliage), 0, 301, "l-tree") == 200);
  assert(putCell(static_cast<uint8_t>(SlotLayer::Street), 0, 401, "l-lamp") == 200);
  std::printf("[PASS] Group 3: Same-xz multi-floor (B1/F0/F1) & multi-layer coexistence + duplicate 409\n");
}

static void TestGroup4ThreeSeedsAndTombstone() {
  auto sFix = GenerateProceduralSlots(0x58595A5446445331ULL, 1, 0, 5, 0, 5, SeedMode::Fixed, 0, 8);
  auto sRnd = GenerateProceduralSlots(0x58595A5446445331ULL, 1, 0, 5, 0, 5, SeedMode::Random, 0, 8);
  auto sTim = GenerateProceduralSlots(0x58595A5446445331ULL, 1, 0, 5, 0, 5, SeedMode::TimeEpoch, 20261213, 8);
  assert(!sFix.empty() && sFix[0].local_slot != sRnd[0].local_slot && sFix[0].local_slot != sTim[0].local_slot);

  SlotWorldIndex idx;
  std::string err; bool rep = false;
  assert(idx.ApproveRect(1, 0, 4001, 5, 5, 1, 1, "appr-g4", 16, err, rep) == 200);
  // 未改动块存储为 0
  uint64_t ck = 0; MakeMapChunkKey(0, 5, 0, 5, ck);
  assert(idx.GetChunkDiffSlots(1, ck).empty());

  // 删除一个程序生成建筑 -> 仅写 1 行墓碑差异，合并后该建筑消失
  uint8_t lay = 0, gx = 0, gz = 0; int8_t fl = 0;
  UnpackLocalSlot(sFix[0].local_slot, lay, fl, gx, gz);
  SlotMutateReq del;
  del.map_id = 1; del.actor_uid = 4001; del.op = SlotMutateOp::Delete; del.op_id = "tomb-1";
  del.cx = 5; del.cz = 5; del.layer = lay; del.floor_idx = fl; del.gx = gx; del.gz = gz;
  assert(idx.Mutate(del).http_status == 200);
  auto diffs = idx.GetChunkDiffSlots(1, ck);
  assert(diffs.size() == 1 && (diffs[0].flags_u8 & kSlotFlagTombstone) && diffs[0].template_id == 0);
  auto merged = idx.BuildMergedChunkSlots(1, 0, 5, 5, SeedMode::Fixed, 0);
  assert(merged.size() == sFix.size() - 1);
  for (const auto& m : merged) assert(m.local_slot != sFix[0].local_slot);
  std::printf("[PASS] Group 4: 3 seed modes (Fixed/Random/Time), unmodified=0B, deletion tombstone hides procedural slot\n");
}

static void TestGroup5ApprovalCompressionAndQuota() {
  SlotWorldIndex idx;
  std::string err; bool rep = false;
  // 100x100 = 10,000 连续 Chunk 仅占 1 行区间批准记录
  assert(idx.ApproveRect(1, 0, 9999, 0, 0, 100, 100, "appr-10k", 0, err, rep) == 200);
  assert(idx.ApprovalRowCount() == 1);
  assert(idx.IsApproved(1, 0, 99, 99) && !idx.IsApproved(1, 0, 100, 99));
  // 幂等重放
  assert(idx.ApproveRect(1, 0, 9999, 0, 0, 100, 100, "appr-10k", 0, err, rep) == 200 && rep);
  // 重叠拒绝 409
  assert(idx.ApproveRect(1, 0, 8888, 50, 50, 2, 2, "appr-ov", 16, err, rep) == 409);
  // 超额度拒绝 403
  assert(idx.ApproveRect(1, 0, 7777, 200, 200, 5, 5, "appr-q", 16, err, rep) == 403);
  std::printf("[PASS] Group 5: 10,000 contiguous chunks compressed into 1 approval row, idempotency, 409 overlap & 403 quota\n");
}

static void TestGroup6Migration340AndBenchmark() {
  // 构造 340 栋真实风格 buildings.json（分布于 10 个 64m Chunk，每块 34 栋）
  constexpr int kTotal = 340, kChunks = 10, kPerChunk = 34;
  std::string json = "[";
  std::vector<std::vector<SlotRecord>> perChunk(kChunks);
  for (int i = 0; i < kTotal; ++i) {
    int c = i / kPerChunk, k = i % kPerChunk;
    uint8_t gx = static_cast<uint8_t>((k * 5) % 16);
    uint8_t gz = static_cast<uint8_t>(((k * 5) / 16) * 2 + (k % 2));
    uint16_t ls = 0;
    PackLocalSlot(0, 0, gx, gz, ls);
    uint16_t tid = static_cast<uint16_t>(1 + (i % 24));
    uint8_t yaw = static_cast<uint8_t>((i * 17) & 0xFF);
    uint8_t sc = static_cast<uint8_t>(90 + (i % 25));
    uint8_t flg = static_cast<uint8_t>(kSlotFlagAnchor | kSlotFlagGroundSnap | ((i % 3 == 0) ? kSlotFlagEnterable : 0));
    perChunk[c].push_back({ls, tid, yaw, sc, flg, 1U});

    char item[256];
    std::snprintf(item, sizeof(item),
                  "%s{\"id\":\"b_%04d\",\"type\":\"house_type_%02d\",\"template_id\":%u,"
                  "\"x\":%d,\"y\":0,\"z\":%d,\"yaw\":%.2f,\"scale\":%.2f,\"floors\":2,\"enterable\":%s,\"state\":\"normal\"}",
                  i ? "," : "", i + 1, (i % 24) + 1, tid,
                  c * 64000 + gx * 4000, gz * 4000, yaw * (360.0 / 256.0), sc / 100.0,
                  (i % 3 == 0) ? "true" : "false");
    json += item;
  }
  json += "]";

  size_t totalBlobBytes = 0, totalRawBytes = 0;
  for (int c = 0; c < kChunks; ++c) {
    std::vector<uint8_t> blob, rawBlob, decBlob;
    assert(EncodeSlotBlobV3(perChunk[c], 0, blob, true));
    assert(EncodeSlotBlobV3(perChunk[c], 0, rawBlob, false));
    totalBlobBytes += blob.size();
    totalRawBytes += rawBlob.size();

    // 往返无损对账
    std::vector<SlotRecord> dec;
    assert(DecodeSlotBlobV3(blob.data(), blob.size(), dec));
    std::vector<SlotRecord> sorted = perChunk[c];
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.local_slot < b.local_slot; });
    assert(dec.size() == sorted.size());
    for (size_t j = 0; j < sorted.size(); ++j) {
      assert(dec[j].local_slot == sorted[j].local_slot && dec[j].template_id == sorted[j].template_id &&
             dec[j].yaw_u8 == sorted[j].yaw_u8 && dec[j].scale_u8 == sorted[j].scale_u8 &&
             dec[j].flags_u8 == sorted[j].flags_u8 && dec[j].rev_u16 == sorted[j].rev_u16);
    }
  }
  const double jsonPerBld = static_cast<double>(json.size()) / kTotal;
  const double rawPerBld = static_cast<double>(totalRawBytes - kChunks * kSlotBlobHeaderSize) / kTotal;
  const double zstdPerBld = static_cast<double>(totalBlobBytes) / kTotal;
  const double avgChunkBlob = static_cast<double>(totalBlobBytes) / kChunks;
  std::printf("[BENCH] 340 buildings JSON=%zu B (%.2f B/bld) -> SLT3 raw=%zu B (%.2f B/bld) -> SLT3+Zstd=%zu B (%.2f B/bld, %.1fx smaller, avg chunk=%.1f B)\n",
              json.size(), jsonPerBld, totalRawBytes, rawPerBld, totalBlobBytes, zstdPerBld,
              jsonPerBld / zstdPerBld, avgChunkBlob);
  std::printf("[EXTRAP] 10k blds=%.2f KiB | 1M blds=%.2f MiB | 100M blds=%.2f MiB | 10k chunks(34/c)=%.2f MiB | 1M chunks(34/c)=%.2f MiB\n",
              (zstdPerBld * 1e4) / 1024.0, (zstdPerBld * 1e6) / (1024.0 * 1024.0),
              (zstdPerBld * 1e8) / (1024.0 * 1024.0),
              (avgChunkBlob * 1e4) / (1024.0 * 1024.0), (avgChunkBlob * 1e6) / (1024.0 * 1024.0));
  assert(zstdPerBld < 12.0);
  std::printf("[PASS] Group 6: 340-building migration lossless round-trip & storage benchmark verified\n");
}

static void TestGroup7RouteLinkage() {
  HttpServer http;
  Database db;
  ServerClock clock(60.0);
  RegisterMapModule(http, db, clock);
  assert(http.MatchRouteForTest("GET", "/api/map/parcel") != nullptr);
  assert(http.MatchRouteForTest("GET", "/api/map/chunk") != nullptr);
  assert(http.MatchRouteForTest("POST", "/api/map/chunk/diff") != nullptr);
  assert(http.MatchRouteForTest("POST", "/api/map/comm/move") != nullptr);
  assert(http.MatchRouteForTest("POST", "/api/chunks/approve") != nullptr);
  assert(http.MatchRouteForTest("GET", "/api/chunks/aoi") != nullptr);
  assert(http.MatchRouteForTest("POST", "/api/slots/mutate") != nullptr);
  std::printf("[PASS] Group 7: MapModule 7 routes registration linkage (4 legacy + 3 unified slot/chunk)\n");
}

int main() {
  TestGroup1ConcurrentRaceAndIdempotency();
  TestGroup2CrossChunkAtomicLargeBuilding();
  TestGroup3MultiFloorAndMultiLayer();
  TestGroup4ThreeSeedsAndTombstone();
  TestGroup5ApprovalCompressionAndQuota();
  TestGroup6Migration340AndBenchmark();
  TestGroup7RouteLinkage();
  std::printf("=== ALL 7 UNIFIED SLOT STORAGE TEST GROUPS PASSED ===\n");
  return 0;
}
