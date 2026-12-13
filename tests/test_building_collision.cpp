// tests/test_building_collision.cpp — Batch 3A 建筑 + 正方体包 + 碰撞一期验收单测
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

#include "core/CollisionV1.h"
#include "core/CubeTree.h"
#include "db/Database.h"
#include "modules/building/BuildingIndex.h"
#include "modules/building/BuildingModule.h"
#include "net/HttpServer.h"
#include "util/Clock.h"

using namespace xyzt::core;
using namespace xyzt::building;

// 验收用例 1：L 形院墙 — 拐角内侧行走不空气墙，实体墙面阻挡
static void TestLShapedCourtyardNoAirWall() {
    BuildingIndex idx;
    BuildingEntry b;
    b.id = 1;
    b.map_id = 0;
    b.tf = {0, 0, 0, 0, 1000};
    // 北墙沿 X: x in [0, 10000], z in [9000, 10000], y in [0, 3000]
    PartSpec north{5000, 1500, 9500, 5000, 1500, 500, 0, static_cast<uint8_t>(ShapeType::Box), 0, kSolid, 0xFFFFFFFFu};
    // 东墙沿 Z: x in [9000, 10000], z in [0, 10000], y in [0, 3000]
    PartSpec east{9500, 1500, 5000, 500, 1500, 5000, 0, static_cast<uint8_t>(ShapeType::Box), 0, kSolid, 0xFFFFFFFFu};
    std::string err;
    assert(BuildCubeTree({north, east}, b.tree, err));
    assert(idx.Upsert(std::move(b), err));

    // 角色在 L 形拐角内侧空地 (3000, 900, 3000) -> (4000, 900, 4000)：位于根包围盒内但不在两面墙内 -> 0 空气墙
    Vec3Mm half{300, 900, 300};
    auto rOpen = idx.SweepDynamicBox(100, 0, 10, 0, 0xFFFFFFFFu, {3000, 900, 3000}, {4000, 900, 4000}, half);
    assert(!rOpen.hit);

    // 角色撞向北墙 (5000, 900, 8000) -> (5000, 900, 9500) -> 实体阻挡命中
    auto rHit = idx.SweepDynamicBox(101, 0, 10, 0, 0xFFFFFFFFu, {5000, 900, 8000}, {5000, 900, 9500}, half);
    assert(rHit.hit && rHit.entity_b == 1);
    std::cout << "[PASS] TestLShapedCourtyardNoAirWall (concave corner clear, solid wall blocks)\n";
}

// 验收用例 2：45° 斜墙 — 角色走过世界 AABB 内但旋转 OBB 外不触发误碰，穿墙命中
static void TestRotated45DegWallAabbInsideObbOutside() {
    BuildingIndex idx;
    BuildingEntry b;
    b.id = 2;
    b.map_id = 0;
    b.tf = {20000, 0, 20000, 45000, 1000};  // 绕 Y 轴旋转 45° (45000 mdeg)
    // 局部长墙：长 10m (hx=5000), 高 3m (hy=1500), 厚 0.4m (hz=200)
    PartSpec wall{0, 1500, 0, 5000, 1500, 200, 0, static_cast<uint8_t>(ShapeType::Box), 0, kSolid, 0xFFFFFFFFu};
    std::string err;
    assert(BuildCubeTree({wall}, b.tree, err));
    assert(idx.Upsert(std::move(b), err));

    // 世界 AABB 覆盖约 [20000-3680, 20000+3680]^2；点 (22000, 900, 18000) 位于世界 AABB 内，
    // 但距 45° 墙面法向距离约 2828mm >> (200 + 300*sqrt(2))，必须不误碰！
    Vec3Mm half{300, 900, 300};
    auto rMiss = idx.SweepDynamicBox(200, 0, 11, 0, 0xFFFFFFFFu, {22000, 900, 18000}, {22000, 900, 18000}, half);
    assert(!rMiss.hit);

    // 直接贴墙中心 (20000, 900, 20000) -> OBB SAT 15 轴命中
    auto rHit = idx.SweepDynamicBox(201, 0, 11, 0, 0xFFFFFFFFu, {20000, 900, 20000}, {20000, 900, 20000}, half);
    assert(rHit.hit && rHit.entity_b == 2);
    std::cout << "[PASS] TestRotated45DegWallAabbInsideObbOutside (AABB-in/OBB-out clear, OBB-in hits)\n";
}

// 验收用例 3：17/65 Chunk 超限 400 + 256 构件硬顶 + ShapeType 3..5 拒 unsupported_shape_v1
static void TestHardCapsAndUnsupportedShapes() {
    std::string err;
    CubeTree ct;

    // ShapeType 3(Capsule) / 4(Convex) / 5(Mesh) 必须回 unsupported_shape_v1
    for (uint8_t st : {uint8_t{3}, uint8_t{4}, uint8_t{5}}) {
        PartSpec p{0, 0, 0, 500, 500, 500, 0, st, 0, kSolid, 0xFFFFFFFFu};
        assert(!BuildCubeTree({p}, ct, err));
        assert(err == "unsupported_shape_v1");
    }

    // 257 构件超限拒绝
    std::vector<PartSpec> tooMany(257, PartSpec{0, 0, 0, 100, 100, 100, 0, 1, 0, kSolid, 0xFFFFFFFFu});
    assert(!BuildCubeTree(tooMany, ct, err));
    assert(err == "too_many_parts");

    BuildingIndex idx;
    // 普通建筑 17 个 2D Chunk 柱 (17 x 1)：跨 x=[1000, 17*64000 - 1000] -> 拒绝
    {
        BuildingEntry b;
        b.id = 10; b.group_id = 0; b.tf = {0, 0, 0, 0, 1000};
        PartSpec p{544000, 1000, 1000, 543000, 1000, 500, 0, 1, 0, kSolid, 0xFFFFFFFFu};  // x in [1000, 1087000] -> cx 0..16 = 17 chunks
        assert(BuildCubeTree({p}, b.tree, err));
        assert(!idx.Upsert(std::move(b), err));
        assert(err == "building_chunk_limit_exceeded");
    }
    // 普通建筑 16 个 2D Chunk 柱 (4 x 4) -> 允许
    {
        BuildingEntry b;
        b.id = 11; b.group_id = 0; b.tf = {0, 0, 0, 0, 1000};
        PartSpec p{128000, 1000, 128000, 120000, 1000, 120000, 0, 1, 0, kSolid, 0xFFFFFFFFu}; // cx 0..3, cz 0..3 = 16 chunks
        assert(BuildCubeTree({p}, b.tree, err));
        assert(idx.Upsert(std::move(b), err));
    }
    // 地标（group_id > 0）65 个 2D Chunk 柱 (13 x 5 = 65) -> 拒绝
    {
        BuildingEntry b;
        b.id = 12; b.group_id = 99; b.tf = {0, 0, 0, 0, 1000};
        // x in [1000, 12*64000 + 1000] (13 cols), z in [1000, 4*64000 + 1000] (5 cols) => 65 cols
        PartSpec p{385000, 1000, 129000, 384000, 1000, 128000, 0, 1, 0, kSolid, 0xFFFFFFFFu};
        assert(BuildCubeTree({p}, b.tree, err));
        assert(!idx.Upsert(std::move(b), err));
        assert(err == "landmark_chunk_limit_exceeded");
    }
    // 地标（group_id > 0）64 个 2D Chunk 柱 (8 x 8 = 64) -> 允许
    {
        BuildingEntry b;
        b.id = 13; b.group_id = 99; b.tf = {0, 0, 0, 0, 1000};
        PartSpec p{256000, 1000, 256000, 240000, 1000, 240000, 0, 1, 0, kSolid, 0xFFFFFFFFu}; // cx 0..7, cz 0..7 = 64 cols
        assert(BuildCubeTree({p}, b.tree, err));
        assert(idx.Upsert(std::move(b), err));
    }
    std::cout << "[PASS] TestHardCapsAndUnsupportedShapes (17/65 chunk reject, 16/64 accept, 256 parts, ShapeType 3..5)\n";
}

// 验收用例 4：200mm 薄墙 + 20 m/s（单 tick 1000mm 位移）高速扫掠，0 穿墙
static void TestThinWall200mmHighSpeed20msZeroTunneling() {
    BuildingIndex idx;
    BuildingEntry b;
    b.id = 30;
    b.map_id = 0;
    b.tf = {0, 0, 0, 0, 1000};
    // 200mm 薄墙：x in [4900, 5100] (hx=100), y in [0, 3000], z in [-5000, 5000]
    PartSpec thinWall{5000, 1500, 0, 100, 1500, 5000, 0, 1, 0, kSolid, 0xFFFFFFFFu};
    std::string err;
    assert(BuildCubeTree({thinWall}, b.tree, err));
    assert(idx.Upsert(std::move(b), err));

    // 动态投射物/冲刺体（半宽 50mm）从 x=4500 单 tick 冲到 x=5500（位移 1000mm = 20m/s @20Hz，起点终点均在墙外！）
    Vec3Mm projHalf{50, 50, 50};
    auto r = idx.SweepDynamicBox(300, 0, 99, 0, 0xFFFFFFFFu, {4500, 1500, 0}, {5500, 1500, 0}, projHalf);
    assert(r.hit && r.entity_b == 30);
    // 撞击点应在 x=4850（4900 - 50），即位移 350/1000 = 0.35 * kQ30
    assert(r.toi_q30 > (kQ30 * 34 / 100) && r.toi_q30 < (kQ30 * 36 / 100));
    std::cout << "[PASS] TestThinWall200mmHighSpeed20msZeroTunneling (200mm wall @ 20m/s, toi_q30=" << r.toi_q30 << ")\n";
}

// 验收用例 5：Blob CRC-32C 往返校验、宽相静静跳过与 (min,max) 排序、路由注册
static void TestBlobCrcBroadPhasePairsAndRoutes() {
    PartSpec p1{1000, 500, 0, 400, 500, 400, 15000, 1, 0, kSolid, 0xFFFFFFFFu};
    PartSpec p2{-1000, 500, 0, 300, 300, 300, 0, 2, 0, kSolid, 0xFFFFFFFFu};
    std::string err;
    CubeTree ct;
    assert(BuildCubeTree({p1, p2}, ct, err));

    auto pb = EncodePartsBlob({p1, p2});
    std::vector<PartSpec> pbOut;
    assert(DecodePartsBlob(pb.data(), pb.size(), pbOut) && pbOut.size() == 2);
    pb.back() ^= 0xFFu;
    assert(!DecodePartsBlob(pb.data(), pb.size(), pbOut));  // CRC 篡改必拒

    auto tb = EncodeCubeTreeBlob(ct);
    CubeTree ctOut;
    assert(DecodeCubeTreeBlob(tb.data(), tb.size(), ctOut) && ctOut.nodes.size() == ct.nodes.size());
    tb.back() ^= 0x01u;
    assert(!DecodeCubeTreeBlob(tb.data(), tb.size(), ctOut));

    // 宽相配对：静静跳过，动静/动动按 (min, max) 升序稳定排序
    std::vector<BroadPhaseBody> bodies = {
        {50, true, 0, 0xFFFFFFFFu, {0, 0, 0, 1000, 1000, 1000}},
        {60, true, 0, 0xFFFFFFFFu, {0, 0, 0, 1000, 1000, 1000}},
        {10, false, 0, 0xFFFFFFFFu, {100, 100, 100, 500, 500, 500}},
        {5, false, 0, 0xFFFFFFFFu, {200, 200, 200, 600, 600, 600}},
    };
    auto pairs = BuildSortedPairs(bodies);
    // 有效对：(5,10), (5,50), (5,60), (10,50), (10,60)；(50,60) 静静必须跳过！
    assert(pairs.size() == 5);
    assert(pairs[0] == std::make_pair(uint64_t{5}, uint64_t{10}));
    assert(pairs[4] == std::make_pair(uint64_t{10}, uint64_t{60}));

    HttpServer http;
    Database db;
    ServerClock clk(60.0);
    RegisterBuildingModule(http, db, clk);
    assert(http.MatchRouteForTest("POST", "/api/buildings") != nullptr);
    assert(http.MatchRouteForTest("GET", "/api/buildings") != nullptr);
    assert(http.MatchRouteForTest("DELETE", "/api/buildings/123") != nullptr);
    assert(http.MatchRouteForTest("POST", "/api/buildings/collide") != nullptr);
    std::cout << "[PASS] TestBlobCrcBroadPhasePairsAndRoutes (CRC32C, static-static skip, sorted pairs, routes)\n";
}

int main() {
    TestLShapedCourtyardNoAirWall();
    TestRotated45DegWallAabbInsideObbOutside();
    TestHardCapsAndUnsupportedShapes();
    TestThinWall200mmHighSpeed20msZeroTunneling();
    TestBlobCrcBroadPhasePairsAndRoutes();
    std::cout << "ALL 5 BATCH-3A BUILDING & COLLISION V1 TEST GROUPS PASSED!\n";
    return 0;
}
