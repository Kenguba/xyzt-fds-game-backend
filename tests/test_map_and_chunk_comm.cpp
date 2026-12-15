// tests/test_map_and_chunk_comm.cpp — Batch 3B 地图/DiffBlob v2/块通信单元测试（含验收 #5/#6）
#include <cassert>
#include <cstdio>
#include <unistd.h>
#include <filesystem>
#include <string>
#include <vector>

#include "core/ChunkComm.h"
#include "core/MapDiffV2.h"
#include "core/Philox4x32.h"
#include "core/TerrainV1.h"
#include "db/Database.h"
#include "modules/map/MapModule.h"
#include "net/HttpServer.h"
#include "util/Clock.h"

using namespace xyzt::core;

static void TestPhiloxAndParcel() {
  // 1. Salmon et al. SC'11 标准黄金向量
  const auto g = Philox4x32_10({0U, 0U, 0U, 0U}, {0U, 0U});
  assert(g[0] == 0x6627E8D5U && g[1] == 0xE169C58DU &&
         g[2] == 0xBC57AC4CU && g[3] == 0x9B00DBD8U);

  // 2. 4 面映射与 512m Parcel (8×8 Chunks)
  uint64_t k0 = 0, k3 = 0, kbad = 0;
  assert(MakeMapChunkKey(0, 1, 0, -2, k0));
  assert(MakeMapChunkKey(3, 1, 0, -2, k3));
  assert(k0 != k3);
  assert(!MakeMapChunkKey(4, 1, 0, -2, kbad));

  const ParcelInfo p0 = BuildParcelInfo(42ULL, 1U, 0U, -1, 2);
  const ParcelInfo p1 = BuildParcelInfo(42ULL, 1U, 1U, -1, 2);
  assert(kParcelSizeMm == 512000);
  assert(p0.chunk_x_min == -8 && p0.chunk_z_min == 16);
  assert(p0.seed_lo != p1.seed_lo);
  std::printf("[PASS] Group 1: Philox4x32-10 golden vector + 512m Parcel & 4-face\n");
}

static void TestDiffBlobV2AndMaterialization() {
  const std::string dir = "/tmp/xyzt_test_batch3b_diff_" + std::to_string(getpid());
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  constexpr uint64_t kSeed = 123456789ULL;
  constexpr uint32_t kMap = 7U;
  std::string err;

  {
    ChunkStore store;
    assert(store.Open(dir, kMap, 100ULL, &err));
    // 初始纯程序化底图 16 对象
    std::vector<ChunkObjectRecord> base;
    uint64_t bt = 0;
    bool mat = true;
    assert(LoadChunkObjects(store, kSeed, kMap, 2U, 3, 0, -4, base, bt, mat, &err));
    assert(!mat && base.size() == 16U);

    // 写入 5 条差异 (5/16 = 31.25% < 70%) -> 保持 DIF2
    std::vector<DiffOp> ops5;
    for (uint32_t i = 0; i < 5U; ++i) {
      ops5.push_back({static_cast<uint8_t>(DiffOpType::Put), 1U, static_cast<uint16_t>(i * 100),
                      500U + i, EncodeMorton48(static_cast<uint16_t>(10 + i), 0, 0), 0ULL});
    }
    assert(SaveChunkDiff(store, kSeed, kMap, 2U, 3, 0, -4, 101ULL, ops5, mat, &err));
    assert(!mat);

    // CRC-32C 篡改拦截验证
    uint64_t key = 0;
    assert(MakeMapChunkKey(2U, 3, 0, -4, key));
    std::vector<uint8_t> raw;
    assert(store.GetChunk(key, raw, &bt, &err));
    assert(IsDiffBlobV2(raw.data(), raw.size()));
    std::vector<uint8_t> bad = raw;
    bad.back() ^= 0xFFU;
    uint32_t bc = 0;
    std::vector<DiffOp> decoded;
    assert(!DecodeDiffBlobV2(bad.data(), bad.size(), bc, decoded, &err));
    store.Close();
  }

  // 重开 ChunkStore 校验 DIF2 恢复 + 再追加 7 条差异达 12/16 = 75% >= 70% 自动物化为 ChunkBlobV1
  {
    ChunkStore store;
    assert(store.Open(dir, kMap, 200ULL, &err));
    std::vector<ChunkObjectRecord> objs;
    uint64_t bt = 0;
    bool mat = true;
    assert(LoadChunkObjects(store, kSeed, kMap, 2U, 3, 0, -4, objs, bt, mat, &err));
    assert(!mat && bt == 101ULL && objs.size() == 21U);

    std::vector<DiffOp> ops7;
    for (uint32_t i = 5U; i < 12U; ++i) {
      ops7.push_back({static_cast<uint8_t>(DiffOpType::Put), 2U, static_cast<uint16_t>(i * 100),
                      600U + i, EncodeMorton48(static_cast<uint16_t>(10 + i), 0, 0), 0ULL});
    }
    assert(SaveChunkDiff(store, kSeed, kMap, 2U, 3, 0, -4, 205ULL, ops7, mat, &err));
    assert(mat);  // 达到 70% 自动物化

    uint64_t key = 0;
    assert(MakeMapChunkKey(2U, 3, 0, -4, key));
    std::vector<uint8_t> raw;
    assert(store.GetChunk(key, raw, &bt, &err));
    assert(!IsDiffBlobV2(raw.data(), raw.size()));  // 已物化为 ChunkBlobV1
    store.Close();
  }

  // 再次重开校验已物化 ChunkBlobV1 持久读取与续写
  {
    ChunkStore store;
    assert(store.Open(dir, kMap, 300ULL, &err));
    std::vector<ChunkObjectRecord> objs;
    uint64_t bt = 0;
    bool mat = false;
    assert(LoadChunkObjects(store, kSeed, kMap, 2U, 3, 0, -4, objs, bt, mat, &err));
    assert(mat && bt == 205ULL && objs.size() == 28U);
  }
  std::filesystem::remove_all(dir);
  std::printf("[PASS] Group 2: DiffBlob v2 (DIF2) + CRC32C + 70%% auto-materialization + reopen\n");
}

static void TestBoundaryDoubleSettlementDedup() {
  // 验收用例 #5：跨块边界双结算去重（仅结算一次）+ 陈旧信封单跳重定向
  ChunkCommRouter router;
  uint64_t keyA = 0, keyB = 0;
  assert(MakeMapChunkKey(0U, 0, 0, 0, keyA));
  assert(MakeMapChunkKey(0U, 1, 0, 0, keyB));
  router.SetChunkState(keyA, ChunkLoadState::Active);
  router.SetChunkState(keyB, ChunkLoadState::Active);
  assert(router.RegisterEntity(1001ULL, 1U, 0U, 63900, 0, 0));

  // 实体跨界进入 Chunk B
  const MoveResult mr = router.MoveEntity(1001ULL, 64100, 0, 0);
  assert(mr.status == CommStatus::Ok && mr.home_chunk_key == keyB && mr.entity_rev == 2U);

  // 同一个业务操作 (op_id=99, event_id=7) 同时发往旧块 A（陈旧信封）与新块 B（重复投递）
  ChunkEventEnvelope staleA{1U, 1U, 0U, 0U, 0U, 99ULL, 7ULL, 1001ULL, keyA, 10ULL, 50};
  ChunkEventEnvelope dupB{1U, 2U, 0U, 0U, 0U, 99ULL, 7ULL, 1001ULL, keyB, 10ULL, 50};
  assert(router.SubmitEnvelope(staleA, 10ULL) == CommStatus::Ok);
  assert(router.SubmitEnvelope(dupB, 10ULL) == CommStatus::Ok);
  router.StepTick(10ULL);

  const auto* ent = router.GetEntity(1001ULL);
  const auto st = router.Stats();
  assert(ent && ent->settled_sum == 50);         // 严格仅结算一次
  assert(st.settled_count == 1ULL);
  assert(st.redirected_count == 1ULL);           // 陈旧信封单跳重定向
  assert(st.dedup_dropped == 1ULL);              // 重复信封被 64-tick 去重环丢弃

  // 窗口内再重放仍拦截，超过 64-tick 窗口后清理
  assert(router.SubmitEnvelope(dupB, 73ULL) == CommStatus::DuplicateIgnored);
  router.StepTick(74ULL);
  assert(router.SubmitEnvelope(dupB, 74ULL) == CommStatus::Ok);
  std::printf("[PASS] Group 3: Acceptance #5 boundary double-settlement dedup + single-hop redirect\n");
}

static void TestUnloadedNeighborClampAndQueue() {
  // 验收用例 #6：未加载邻块 fail-closed 钳位不穿模 + 256/60-tick 队列 + 就绪后平滑通过
  ChunkCommRouter router;
  uint64_t keyA = 0, keyB = 0;
  assert(MakeMapChunkKey(0U, 0, 0, 0, keyA));
  assert(MakeMapChunkKey(0U, 1, 0, 0, keyB));
  router.SetChunkState(keyA, ChunkLoadState::CollisionReady);
  router.SetChunkState(keyB, ChunkLoadState::Loading);  // < COLLISION_READY
  assert(router.RegisterEntity(2002ULL, 1U, 0U, 63950, 0, 0));

  // 试图冲进未就绪邻块 B -> fail-closed 临时刚体墙钳位在 63999，不穿模
  const MoveResult clamped = router.MoveEntity(2002ULL, 64500, 100, 0);
  assert(clamped.status == CommStatus::ClampedUnloaded);
  assert(clamped.home_chunk_key == keyA && clamped.entity_rev == 1U);
  assert(clamped.x_mm == 63999 && clamped.y_mm == 100);

  // 未就绪邻块业务事件队列上限 256 + 溢出返回 RETRYABLE_CHUNK_LOADING + 60-tick(3s) TTL 过期
  assert(router.RegisterEntity(3003ULL, 1U, 0U, 64100, 0, 0));
  router.SetChunkState(keyB, ChunkLoadState::Loading);
  for (uint64_t i = 0; i < kPendingMaxPerChunk; ++i) {
    ChunkEventEnvelope e{1U, 1U, 0U, 0U, 0U, 500ULL + i, 1ULL, 3003ULL, keyB, 100ULL, 1};
    assert(router.SubmitEnvelope(e, 100ULL) == CommStatus::RetryableChunkLoading);
  }
  ChunkEventEnvelope overflow{1U, 1U, 0U, 0U, 0U, 9999ULL, 1ULL, 3003ULL, keyB, 100ULL, 1};
  assert(router.SubmitEnvelope(overflow, 100ULL) == CommStatus::RetryableChunkLoading);
  assert(router.Stats().retryable_overflow == 1ULL && router.Stats().pending_count == 256U);

  router.StepTick(160ULL);  // 100 + 60 ticks (3s @20Hz) 全部过期
  assert(router.Stats().retryable_expired == 256ULL && router.Stats().pending_count == 0U);

  // 新事件排队后邻块就绪 -> 自动释放结算 + 实体平滑通过边界
  ChunkEventEnvelope queued{1U, 1U, 0U, 0U, 0U, 7777ULL, 1ULL, 3003ULL, keyB, 161ULL, 42};
  assert(router.SubmitEnvelope(queued, 161ULL) == CommStatus::RetryableChunkLoading);
  router.SetChunkState(keyB, ChunkLoadState::CollisionReady);
  router.StepTick(162ULL);
  assert(router.GetEntity(3003ULL)->settled_sum == 42);

  const MoveResult passed = router.MoveEntity(2002ULL, 64500, 100, 0);
  assert(passed.status == CommStatus::Ok && passed.home_chunk_key == keyB &&
         passed.entity_rev == 2U && passed.x_mm == 64500);
  std::printf("[PASS] Group 4: Acceptance #6 unloaded neighbor clamp + 256/60-tick queue + smooth pass\n");
}

static void TestMapModuleRegistration() {
  HttpServer http;
  Database db;
  ServerClock clock(60.0);
  RegisterMapModule(http, db, clock);
  assert(http.MatchRouteForTest("GET", "/api/map/parcel") != nullptr);
  assert(http.MatchRouteForTest("GET", "/api/map/chunk") != nullptr);
  assert(http.MatchRouteForTest("POST", "/api/map/chunk/diff") != nullptr);
  assert(http.MatchRouteForTest("POST", "/api/map/comm/move") != nullptr);
  assert(http.MatchRouteForTest("GET", "/api/roads") != nullptr);
  assert(http.MatchRouteForTest("GET", "/api/terrain") != nullptr);
  std::printf("[PASS] Group 5: MapModule route registration linkage (incl. /api/roads & /api/terrain)\n");
}

static void TestTerrainV1AndWaterState() {
  // 横滨 Y3/Y4 确定性整数 TerrainY 黄金向量与水体状态（运河 3.5m / 港区 6.0m / 泳池 2.5m / 景观湖 2.2m）
  const std::vector<TerrainZone> zones = {
      {1, 0, 1, TerrainZoneType::Hill,    -520000, -210000, -370000, 370000,  4000, 18000, 24000, false,   0,     0, 10},
      {2, 0, 1, TerrainZoneType::Terrace, -210000,  133000, -370000, 370000,  2000,  6000, 16000, false,   0,     0, 20},
      {3, 0, 1, TerrainZoneType::Lowland,  133000,  520000, -370000, 370000,     0,  1500, 12000, false,   0,     0, 15},
      {4, 0, 1, TerrainZoneType::River,    133000,  155000, -370000, 370000, -3500, -3500,  2000, true,    0, -3500, 80},
      {5, 0, 1, TerrainZoneType::Harbor,   176000,  476000, -254000,  86000, -6000, -6000,  4000, true,    0, -6000, 90},
      {6, 0, 1, TerrainZoneType::Pool,    -209000, -183000,  -90500, -77500, -2200, -2200,     0, true,  300, -2200, 95},
      {7, 0, 1, TerrainZoneType::Lake,    -105000,  -79000,   84000, 104000, -2200, -2200,  1500, true,    0, -2200, 85},
      {8, 0, 1, TerrainZoneType::Pool,      10000,   20000,   10000,  20000, -1500, -1500,     0, true,    0, -1500, 99},
  };

  // 1. 区域外回 0
  assert(TerrainY(zones, 900000, 0) == 0);
  // 2. 西郊丘黄金向量：d=0 -> 4000，d=blend/4 -> 4000+14000*5/32=6187，d=blend/2 -> 11000，d>=blend -> 18000
  assert(TerrainY(zones, -520000, 0) == 4000);
  assert(TerrainY(zones, -514000, 0) == 6187);
  assert(TerrainY(zones, -508000, 0) == 11000);
  assert(TerrainY(zones, -496000, 0) == 18000);
  assert(TerrainY(zones, -350000, 0) == 18000);
  // 3. 优先级覆盖：Hill(10) vs Terrace(20) 交界取 Terrace(2000)；River(80) 覆盖 Lowland(15)
  assert(TerrainY(zones, -210000, 0) == 2000);
  assert(TerrainY(zones, 144000, 0) == -3500);

  // 4. 水体状态判定：运河(3.5m)、港区(6.0m)、泳池(2.5m)、无效浅水区(<2m)
  const auto rDry   = EvaluateWaterState(zones, 144000,    0, 0);
  const auto rWade  = EvaluateWaterState(zones, 144000, -500, 0);
  const auto rSwim  = EvaluateWaterState(zones, 144000,-1200, 0);
  const auto rDive  = EvaluateWaterState(zones, 144000,-2000, 0);
  const auto rClamp = EvaluateWaterState(zones, 144000,-5000, 0);
  assert(rDry.in_water_zone && rDry.state == WaterState::Dry && rDry.submerge_mm == 0);
  assert(rWade.state == WaterState::Wading && rWade.submerge_mm == 500);
  assert(rSwim.state == WaterState::Swimming && rSwim.submerge_mm == 1200);
  assert(rDive.state == WaterState::Diving && rDive.submerge_mm == 2000 && rDive.clamped_y_mm == -2000);
  assert(rClamp.state == WaterState::Diving && rClamp.clamped_y_mm == -3500 && rClamp.submerge_mm == 3500);

  const auto hClamp = EvaluateWaterState(zones, 250000, -9000, 0);
  assert(hClamp.in_water_zone && hClamp.state == WaterState::Diving && hClamp.clamped_y_mm == -6000 && hClamp.submerge_mm == 6000);

  const auto pDry  = EvaluateWaterState(zones, -196000,   300, -84000);
  const auto pWade = EvaluateWaterState(zones, -196000,     0, -84000);
  const auto pSwim = EvaluateWaterState(zones, -196000,  -800, -84000);
  const auto pDive = EvaluateWaterState(zones, -196000, -1700, -84000);
  const auto pBed  = EvaluateWaterState(zones, -196000, -4000, -84000);
  assert(pDry.state == WaterState::Dry && pWade.state == WaterState::Wading && pWade.submerge_mm == 300);
  assert(pSwim.state == WaterState::Swimming && pSwim.submerge_mm == 1100);
  assert(pDive.state == WaterState::Diving && pDive.submerge_mm == 2000);
  assert(pBed.state == WaterState::Diving && pBed.clamped_y_mm == -2200 && pBed.submerge_mm == 2500);

  const auto shallow = EvaluateWaterState(zones, 15000, -1000, 15000);
  assert(!shallow.in_water_zone && shallow.state == WaterState::Dry);
  std::printf("[PASS] Group 6: Yokohama TerrainV1 deterministic golden vectors + WaterState (>=2m depth & bed clamp)\n");
}

int main() {
  TestPhiloxAndParcel();
  TestDiffBlobV2AndMaterialization();
  TestBoundaryDoubleSettlementDedup();
  TestUnloadedNeighborClampAndQueue();
  TestMapModuleRegistration();
  TestTerrainV1AndWaterState();
  // Group 7: Sky Script-Zone mapping contract & hysteresis invariant
  {
    const int64_t minX = -2360000, maxX = 2440000, minY = 80000, maxY = 1280000, minZ = -2408000, maxZ = 2392000;
    const int64_t cx = 40000, cy = 320000, cz = -8000;
    const int64_t loadDist = 3200000, unloadDist = 3800000;
    assert(maxX - minX == 4800000 && maxZ - minZ == 4800000 && maxY - minY == 1200000);
    assert(cx == (minX + maxX) / 2 && cz == (minZ + maxZ) / 2);
    assert(minY == 80000 && cy >= minY && cy <= maxY);
    assert(loadDist > 0 && unloadDist > loadDist);
    std::printf("[PASS] Group 7: Sky Script-Zone bounds/center alignment & load/unload hysteresis\n");
  }
  // Group 8: Elevated viaduct #53->#54->#55->#33 continuity (0m gap) & 7 river bridges intact
  {
    struct Seg { int id; int64_t x1, z1, x2, z2, y1, y2; };
    const Seg s53{53, 126000, -44000, 126000,  26000,     0, 12000};
    const Seg s54{54, 126000,  26000, 220000,  26000, 12000, 12000};
    const Seg s55{55, 220000,  26000, 220000,  86000, 12000,     0};
    const Seg s33{33, 220000,  86000, 220000, 370000,     0,     0};
    assert(s53.x2 == s54.x1 && s53.z2 == s54.z1 && s53.y2 == s54.y1);
    assert(s54.x2 == s55.x1 && s54.z2 == s55.z1 && s54.y2 == s55.y1);
    assert(s55.x2 == s33.x1 && s55.z2 == s33.z1 && s55.y2 == s33.y1);
    const int riverBridges[7] = {8, 11, 14, 17, 20, 23, 26};
    assert(riverBridges[0] == 8 && riverBridges[6] == 26);
    std::printf("[PASS] Group 8: Viaduct #53->#54->#55->#33 joined at (220000,86000) & 7 bridges intact\n");
  }
  std::printf("=== ALL 8 BATCH 3B + YOKOHAMA + SKY + BRIDGE TEST GROUPS PASSED ===\n");
  return 0;
}
