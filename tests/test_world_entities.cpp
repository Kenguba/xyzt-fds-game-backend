// tests/test_world_entities.cpp — Phase 1 结构化统一世界总账、砖块建坏修、白名单修复配方与跨Chunk包围盒登记验收单测
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include "core/WorldEntities.h"

using namespace xyzt::core;
using namespace xyzt::building;

static void TestSlotMigrationRoundTrip() {
  uint64_t ck = 0;
  uint16_t slot = 0;
  assert(WorldMmToSlot(0, 0, 12000, 8000, 16000, ck, slot));
  StoredSlot orig;
  orig.rec.local_slot = slot;
  orig.rec.template_id = 42;
  orig.rec.yaw_u8 = 64;
  orig.rec.scale_u8 = 120;
  orig.rec.flags_u8 = kSlotFlagAnchor | kSlotFlagEnterable;
  orig.owner_uid = 777;
  orig.anchor_chunk_key = ck;
  orig.anchor_local_slot = slot;
  orig.span_x = 3; orig.span_z = 2; orig.span_y = 4;
  orig.rev = 9;
  orig.updated_tick = 12345;
  orig.rec.rev_u16 = 9;

  WorldEntityRow e = SlotToWorldEntity(1, ck, orig, 5001);
  assert(e.entity_type == EntityType::Building);
  assert(e.local_slot == slot);
  assert(e.local_x_mm == 12000 && e.local_y_mm == 8000 && e.local_z_mm == 16000);
  StoredSlot back;
  assert(WorldEntityToSlot(e, back));
  assert(back.rec.local_slot == orig.rec.local_slot);
  assert(back.rec.template_id == orig.rec.template_id);
  assert(back.rec.yaw_u8 == orig.rec.yaw_u8);
  assert(back.rec.scale_u8 == orig.rec.scale_u8);
  assert(back.rec.flags_u8 == orig.rec.flags_u8);
  assert(back.owner_uid == orig.owner_uid);
  assert(back.anchor_chunk_key == orig.anchor_chunk_key);
  assert(back.anchor_local_slot == orig.anchor_local_slot);
  assert(back.span_x == orig.span_x && back.span_z == orig.span_z && back.span_y == orig.span_y);
  assert(back.rev == orig.rev && back.updated_tick == orig.updated_tick);
  std::cout << "[PASS] TestSlotMigrationRoundTrip (world_slots <-> world_entities lossless)\n";
}

static void TestBrickLifecycleAndRecipeSecurity() {
  WorldEntityIndex idx;
  uint64_t home_ck = 0, dummy = 0;
  assert(WorldMmToChunkAndLocal(0, 0, 8000, 0, 8000, home_ck, dummy));

  WorldEntityRow host;
  host.map_id = 1; host.chunk_key = home_ck; host.entity_id = 1001;
  host.entity_type = EntityType::Building; host.local_slot = 10;
  host.template_id = 7; host.owner_uid = 88; host.hp_permille = 600;
  host.state_flags = kEntityFlagDamaged;
  std::string err;
  assert(idx.UpsertBuilding(host, false, 0, {}, err) == 200);

  // 同位置重复建筑写默认 409 拒绝
  WorldEntityRow dup = host;
  dup.entity_id = 1002;
  assert(idx.UpsertBuilding(dup, false, 0, {}, err) == 409);

  // 逐块建墙 -> 打坏 -> 修复 -> 并发 CAS 409
  uint32_t bslot = 0;
  assert(PackBrickSlot(3, 2, 5, bslot));
  WorldEntityRow b;
  assert(idx.MutateBrick(1, 1001, bslot, 11, "place", 0, 0, 88, false, 100, b, err) == 200);
  assert(b.chunk_key == home_ck && b.parent_id == 1001 && b.rev == 1 && b.hp_permille == 1000);
  // 同宿主同砖槽重复建 -> 409
  assert(idx.MutateBrick(1, 1001, bslot, 11, "place", 0, 0, 88, false, 101, b, err) == 409);
  // 打坏（rev 1 -> 2）
  assert(idx.MutateBrick(1, 1001, bslot, 11, "damage", 400, 1, 88, false, 102, b, err) == 200);
  assert(b.hp_permille == 600 && b.rev == 2 && (b.state_flags & kEntityFlagDamaged));
  // 过期 expected_rev=1 并发修 -> 409
  assert(idx.MutateBrick(1, 1001, bslot, 11, "repair", 400, 1, 88, false, 103, b, err) == 409);
  // 合法修复配方校验 + SHA-256 去重
  RepairRecipe rec1, rec2, saved1, saved2;
  const std::string good_json =
      "{\"version\":1,\"duration_ticks\":40,"
      "\"materials\":[{\"item_id\":101,\"qty\":5}],"
      "\"steps\":[{\"op\":\"restore_hp\",\"target_hp\":1000,\"delay_ticks\":10},"
      "{\"op\":\"replace_brick\",\"target_hp\":1000,\"delay_ticks\":20}]}";
  assert(ValidateRepairRecipeJson(good_json, 7, rec1, err));
  assert(ValidateRepairRecipeJson(good_json, 7, rec2, err));
  assert(rec1.sha256 == rec2.sha256 && rec1.sha256.size() == 64);
  assert(idx.RegisterRecipe(rec1, saved1));
  assert(idx.RegisterRecipe(rec2, saved2));
  assert(saved1.recipe_id == saved2.recipe_id);

  // 非法/注入配方一律 400 拒绝
  RepairRecipe bad;
  assert(!ValidateRepairRecipeJson("{\"version\":1,\"steps\":[{\"op\":\"eval(1)\"}]}", 7, bad, err));
  assert(!ValidateRepairRecipeJson("{\"version\":1,\"code\":\"<script>alert(1)</script>\",\"steps\":[]}", 7, bad, err));
  assert(!ValidateRepairRecipeJson("{\"version\":1,\"sql\":\"DROP TABLE world_entities\",\"steps\":[]}", 7, bad, err));
  assert(!ValidateRepairRecipeJson("{\"version\":1,\"steps\":[{\"op\":\"run_wasm\",\"target_hp\":1000}]}", 7, bad, err));

  // 执行白名单配方修复宿主与受损砖块
  size_t restored = 0;
  assert(idx.ApplyRepair(1, 1001, saved1.recipe_id, 88, false, 110, restored, err) == 200);
  assert(restored == 1);

  // 删建筑级联清空砖块 -> 0 孤儿
  size_t purged = 0;
  assert(idx.DeleteHostCascade(1, 1001, 88, false, 0, 120, purged, err) == 200);
  assert(purged == 1);
  assert(idx.CountByParentAndType(1, 1001, EntityType::Brick) == 0);
  std::cout << "[PASS] TestBrickLifecycleAndRecipeSecurity (place/damage/repair/CAS409/injection-reject/0-orphan)\n";
}

static void TestCrossChunkOverlapFaceIsolationAndAoiDedup() {
  std::string err;
  // 1. 150m 大船（150m x 30m x 35m）轴对齐 + 45 度斜放（保守世界 AABB 9 块 -> 8 overlap_ref，不做 OBB 裁剪）
  BuildingEntry ship;
  ship.id = 9001; ship.map_id = 1; ship.face_id = 0; ship.owner_uid = 1; ship.template_id = 500;
  ship.tf.anchor_x_mm = 70000; ship.tf.anchor_y_mm = 0; ship.tf.anchor_z_mm = 70000;
  ship.tf.yaw_mdeg = 45000;  // 45 度
  ship.world_aabb = {70000 - 63640, 0, 70000 - 63640, 70000 + 63640, 35000, 70000 + 63640};  // 127.28m 方形包围盒
  uint64_t dummy = 0;
  assert(WorldMmToChunkAndLocal(0, ship.face_id, ship.tf.anchor_x_mm, ship.tf.anchor_y_mm, ship.tf.anchor_z_mm,
                                ship.home_chunk, dummy));
  std::vector<WorldEntityRow> refs;
  assert(BuildOverlapRefsForBuilding(ship, refs, err));
  // [6360..133640] 覆盖 Chunk 0, 1, 2 -> 3x3 = 9 块，除 HOME(1,0,1) 外正好 8 条 overlap_ref
  assert(refs.size() == 8);
  for (const auto& r : refs) {
    assert(r.entity_type == EntityType::OverlapRef);
    assert(r.entity_id == ship.id && r.parent_id == ship.id);  // 定版：entity_id == parent_id，禁负派生 id
    assert(UnpackChunkKey(r.chunk_key).parent_prefix == 0);
  }

  // 2. 边界口径：AABB max 恰压 64000mm 边界 -> [min, max] 双闭区间包含 Chunk 1
  BuildingEntry edge = ship;
  edge.id = 9002; edge.tf.anchor_x_mm = 60000; edge.tf.anchor_z_mm = 10000;
  edge.world_aabb = {56000, 0, 6000, 64000, 8000, 14000};
  assert(WorldMmToChunkAndLocal(0, 0, edge.tf.anchor_x_mm, edge.tf.anchor_y_mm, edge.tf.anchor_z_mm, edge.home_chunk, dummy));
  assert(BuildOverlapRefsForBuilding(edge, refs, err));
  assert(refs.size() == 1);  // 骑线小屋精确登记 1 条邻块引用

  // 3. 单模型超 256m 拒绝（普通 group_id=0）
  BuildingEntry giant = ship;
  giant.id = 9003; giant.group_id = 0;
  giant.world_aabb = {0, 0, 0, 300000, 20000, 40000};
  assert(!BuildOverlapRefsForBuilding(giant, refs, err));
  assert(err == "span_limit_256m");

  // 4. 跨面隔离：face_id=1 绝不串入 face_id=0
  BuildingEntry face1 = ship;
  face1.id = 9004; face1.face_id = 1;
  assert(WorldMmToChunkAndLocal(0, 1, face1.tf.anchor_x_mm, face1.tf.anchor_y_mm, face1.tf.anchor_z_mm, face1.home_chunk, dummy));
  std::vector<WorldEntityRow> refs_f1;
  assert(BuildOverlapRefsForBuilding(face1, refs_f1, err));
  assert(refs_f1.size() == 8);
  for (const auto& r : refs_f1) assert(UnpackChunkKey(r.chunk_key).parent_prefix == 1);

  // 5. AOI 从邻块拉取（不含 HOME 块）补齐大船本体且去重仅返回 1 份；删大船后邻块 overlap_ref 零残留
  WorldEntityIndex idx;
  assert(BuildOverlapRefsForBuilding(ship, refs, err));
  WorldEntityRow ship_row;
  ship_row.map_id = 1; ship_row.chunk_key = ship.home_chunk; ship_row.entity_id = ship.id;
  ship_row.entity_type = EntityType::Building; ship_row.local_slot = 5; ship_row.owner_uid = 1;
  assert(idx.UpsertBuilding(ship_row, false, 0, refs, err) == 200);

  // 只查邻块 (0,0,0) 和 (0,0,1)，故意不查 HOME(1,0,1)
  uint64_t nb1 = 0, nb2 = 0;
  assert(MakeChunkKey(0, 0, 0, 0, 0, nb1));
  assert(MakeChunkKey(0, 0, 0, 0, 1, nb2));
  auto aoi = idx.QueryAoiChunks(1, {nb1, nb2});
  assert(aoi.entities.size() == 1);  // 两个邻块都挂了引用，但去重后只下发 1 份大船本体！
  assert(aoi.entities[0].entity_id == ship.id);
  assert(!aoi.etag.empty());

  // 并发 CAS 409：rev=1 更新成功变 rev=2，旧 rev=1 再改返回 409
  assert(idx.UpsertBuilding(ship_row, true, 1, refs, err) == 200);
  assert(idx.UpsertBuilding(ship_row, true, 1, refs, err) == 409);

  // 删大船 -> 8 条邻块 overlap_ref 全部物理清空，0 残留
  size_t purged = 0;
  assert(idx.DeleteHostCascade(1, ship.id, 1, false, 2, 200, purged, err) == 200);
  assert(purged == 8);
  assert(idx.CountByParentAndType(1, ship.id, EntityType::OverlapRef) == 0);
  std::cout << "[PASS] TestCrossChunkOverlapFaceIsolationAndAoiDedup (150m-45deg=8refs, edge=1ref, >256m-reject, face-isolated, AOI-dedup=1, delete-0-orphan)\n";
}

int main() {
  TestSlotMigrationRoundTrip();
  TestBrickLifecycleAndRecipeSecurity();
  TestCrossChunkOverlapFaceIsolationAndAoiDedup();
  std::cout << "ALL test_world_entities PASSED!\n";
  return 0;
}
