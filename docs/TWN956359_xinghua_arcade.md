# TWN956359 杏花商业街（第1批落地说明）

## 1. 区域登记（DB-First，全库驱动）
- **region_code**: `TWN956359`（`world_regions` 唯一主表登记）
- **canonical_input**: `m0|JP-14|TWN|xinghua-arcade|rect|cx=240000,cz=480000,w=240000,d=200000|v1`
- **hash_hex**: `8be992a56f8775e37262b9bd598f418008815f07664b4c879c8196a4787099b8`
- **边界（mm）**: `x=[120000, 360000]`，`z=[380000, 580000]`（中心 `(240m, 480m)`，面积 `240m × 200m`）
- **经纬度（udeg）**: 中心 `(35450642, 139634033)`，`lat=[35449744, 35451540]`，`lng=[139632709, 139635356]`
- **整区开关**: 软删除 `UPDATE world_regions SET deleted_at=NOW() WHERE region_code='TWN956359'` 后，`/api/regions` 不再返回该区，前端 `window.__xinghuaArcade.sync()` 自动释放整区组并恢复横滨写实状态。

## 2. 8 款二游商业街模型目录（先登记、后生成）
全部挂在 `frontend/models/jsd/xinghua_arcade_kit.jsd`，通过 `db/migration_xinghua_arcade_twn956359.sql` 写入库表：
1. `building_models`（4 款）: `bld_xh_machia_2f` (12×8.4×10m)、`bld_xh_cafe_corner` (14×9.2×12m)、`bld_xh_arcade_gallery` (16×10×10m)、`bld_xh_bookshop_3f` (12×12×11m)
2. `vehicle_object_models`（4 款）: `prop_xh_apricot_tree` (5.6×6.2×5.6m)、`prop_xh_neon_sign` (1.8×4.2×0.8m)、`prop_xh_street_lamp` (1×4.8×1m)、`prop_xh_awning_stall` (4.4×2.9×2.8m)
3. `scene_model_placements`: 共 24 条摆放记录，全部通过 `SELECT id FROM world_regions WHERE region_code='TWN956359'` 绑定整数 `region_id`，前端零硬编码坐标。
4. `ModelModule.cpp`: `POST /api/scene/placements` 在 `rid==0 && rcode.empty()` 时按 `(pos_x_mm, pos_z_mm)` 自动匹配 `world_regions` 边界归属 `region_id`。

## 3. 交互与性能约束
- **草地重叠挖孔**: `grass_macro_north.jsd` 的 `computeHoleMask` 读取 `ex.rects`（由 `game.html` 从 DB 区域边界注入 `window.__regionExRects`），自动对 `TWN956359` 做 4m 边距重叠挖孔。
- **二游风格 + 分级描边**: 进入 `TWN956359` 切换赛璐珞材质与樱花雾效/曝光，Inverted-Hull 描边**仅作用于主角、当前载具与 20m 内最近聚焦物体**，离开区域立即恢复横滨写实大气参数并隐藏描边。
- **DrawCalls 控制**: 整条街 24 处摆放按 7 种 `MeshToonMaterial` 合并为 ≤7 个 `InstancedMesh`。
- **预览与选用入库**: `characters.html` 支持 8 款 `.jsd` 预览、3 套风格切换（春日杏花 / 暮光霓虹 / 晴空糖果）及默认归属 `TWN956359` 的入库保存。
