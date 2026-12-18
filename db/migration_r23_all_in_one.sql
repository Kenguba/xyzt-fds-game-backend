-- Round 23 全量幂等迁移脚本（可重复执行，严格保留现有 veh_shuto_akari_r / veh_shuto_kai_gt 不重复登记）
-- 包含：
--   1. road_segments 新增四车道关系字段 (lane_count, lane_width_mm) 并将全量有效道路统一升级为四车道 (width_mm >= 14000, 4 x 3.5m)
--   2. 登记 Shikhar 赛博跑车 veh_sports_cyber.jsd（与官方 veh_shuto_akari_r / veh_shuto_kai_gt 并存）
--   3. 登记免费可选赛博女主 char_cyber_heroine.jsd（character_models + living_models）
--   4. 登记 SHUTO 两栋赛博建筑 bld_shuto_tower.jsd / bld_shuto_arcade.jsd（scene_models）

BEGIN;

-- ============================================================================
-- 1. 道路关系表升级为四车道标准（4 车道 x 3500mm = 14000mm）
-- ============================================================================
ALTER TABLE road_segments
  ADD COLUMN IF NOT EXISTS lane_count SMALLINT NOT NULL DEFAULT 4 CHECK (lane_count >= 1 AND lane_count <= 8);
ALTER TABLE road_segments
  ADD COLUMN IF NOT EXISTS lane_width_mm INTEGER NOT NULL DEFAULT 3500 CHECK (lane_width_mm >= 2500);

UPDATE road_segments
SET lane_count = 4,
    lane_width_mm = 3500,
    width_mm = GREATEST(width_mm, 14000)
WHERE deleted_at IS NULL
  AND (lane_count <> 4 OR lane_width_mm <> 3500 OR width_mm < 14000);

-- 同步调整既有车辆的四车道默认车道偏移（内快车道 1.75m / 外车道 5.25m / 两轮外缘 5.90m）
UPDATE vehicle_object_models
SET draw_spec = jsonb_set(
      COALESCE(draw_spec, '{}'::jsonb),
      '{lane_offset}',
      CASE
        WHEN COALESCE(draw_spec->>'kind', 'car') = 'bike' THEN '5.90'::jsonb
        WHEN COALESCE(draw_spec->>'kind', 'car') = 'moped' THEN '5.25'::jsonb
        ELSE '1.75'::jsonb
      END,
      true
    ),
    updated_at = NOW()
WHERE sub_type = 'vehicle';

-- ============================================================================
-- 2. Shikhar 赛博跑车 veh_sports_cyber.jsd（不重复登记 veh_shuto_akari / veh_shuto_kai）
-- ============================================================================
INSERT INTO vehicle_object_models
(model_code,sub_type,name,durability_max,wear_rate,resource_manifest,generator_code,draw_spec,time_seed,change_formula,change_params,enabled,model_format,jsd_path,builder_id,spatial_spec,bbox_spec,model_version)
VALUES
('veh_sports_cyber','vehicle','Shikhar 赛博跑车',320,0.010,
 '{"jsd":"models/jsd/veh_sports_cyber.jsd","source":"shikhar-cyber"}',
 'gen_city_traffic',
 '{"kind":"car","seats":2,"radius":1.55,"target_h":1.25,"max_speed":44,"cruise_min":9.0,"cruise_max":12.8,"lane_offset":1.75,"requires_rider":false,"scissor_doors":true}',
 423,'wear_linear','{"wear_per_km":0.18}',true,'jsd','models/jsd/veh_sports_cyber.jsd','veh_sports_cyber_builder',
 '{"up_axis":"+Y","anchor_rule":"foot_bottom_center","forward_axis":"+Z","height_m":1.25}',
 '{"h":1.25,"l":4.60,"w":1.95,"tol_m":0.05}','1.0.0')
ON CONFLICT (model_code) DO UPDATE SET
 sub_type=EXCLUDED.sub_type,name=EXCLUDED.name,durability_max=EXCLUDED.durability_max,wear_rate=EXCLUDED.wear_rate,
 resource_manifest=EXCLUDED.resource_manifest,generator_code=EXCLUDED.generator_code,draw_spec=EXCLUDED.draw_spec,
 time_seed=EXCLUDED.time_seed,change_formula=EXCLUDED.change_formula,change_params=EXCLUDED.change_params,
 enabled=true,model_format=EXCLUDED.model_format,jsd_path=EXCLUDED.jsd_path,builder_id=EXCLUDED.builder_id,
 spatial_spec=EXCLUDED.spatial_spec,bbox_spec=EXCLUDED.bbox_spec,model_version=EXCLUDED.model_version,updated_at=NOW();

-- ============================================================================
-- 3. 赛博女主 char_cyber_heroine.jsd（免费可选主角）
-- ============================================================================
-- character_models 现行列为 model_asset（无 role/glb_url），我方合入时按现行表结构修正
INSERT INTO character_models (code, name, model_asset, base_hp, move_speed, sort_order, enabled, pricing_tier, price, height_m, unified_model_key)
VALUES ('char_cyber_heroine', '赛博女主·星霓', 'models/jsd/char_cyber_heroine.jsd', 110, 4.6, 70, true, 'free', 0, 1.70, 'char_cyber_heroine')
ON CONFLICT (code) DO UPDATE SET
 name=EXCLUDED.name, model_asset=EXCLUDED.model_asset,
 base_hp=EXCLUDED.base_hp, move_speed=EXCLUDED.move_speed, enabled=true,
 pricing_tier='free', price=0, height_m=EXCLUDED.height_m, unified_model_key=EXCLUDED.unified_model_key, updated_at=NOW();

INSERT INTO living_models
(model_code,sub_type,name,resource_manifest,generator_code,draw_spec,time_seed,enabled,pricing_tier,price,model_format,jsd_path,builder_id,spatial_spec,bbox_spec,model_version)
VALUES
('char_cyber_heroine','player','赛博女主·星霓',
 '{"jsd":"models/jsd/char_cyber_heroine.jsd","source":"shikhar-cyber"}',
 'gen_player_hero',
 '{"role":"player","base_hp":110,"move_speed":4.6,"target_h":1.70}',
 424,true,'free',0,'jsd','models/jsd/char_cyber_heroine.jsd','char_cyber_heroine_builder',
 '{"up_axis":"+Y","anchor_rule":"foot_bottom_center","forward_axis":"+Z","height_m":1.70}',
 '{"h":1.70,"l":0.36,"w":0.58,"tol_m":0.05}','1.0.0')
ON CONFLICT (model_code) DO UPDATE SET
 sub_type=EXCLUDED.sub_type,name=EXCLUDED.name,resource_manifest=EXCLUDED.resource_manifest,
 draw_spec=EXCLUDED.draw_spec,enabled=true,pricing_tier='free',price=0,
 model_format=EXCLUDED.model_format,jsd_path=EXCLUDED.jsd_path,builder_id=EXCLUDED.builder_id,
 spatial_spec=EXCLUDED.spatial_spec,bbox_spec=EXCLUDED.bbox_spec,model_version=EXCLUDED.model_version,updated_at=NOW();

-- ============================================================================
-- 4. SHUTO 两栋赛博建筑 .jsd（scene_models）
-- ============================================================================
INSERT INTO building_models
(model_code,name,categories,hp_max,resource_manifest,generator_code,draw_spec,time_seed,enabled,model_format,jsd_path,builder_id,spatial_spec,bbox_spec,model_version)
VALUES
('bld_shuto_tower','SHUTO 霓虹商厦',ARRAY['commercial','static'],1200,
 '{"jsd":"models/jsd/bld_shuto_tower.jsd","source":"shuto-edenfall"}',
 'gen_city_building',
 '{"kind":"commercial","floors":12,"neon":true}',
 425,true,'jsd','models/jsd/bld_shuto_tower.jsd','bld_shuto_tower_builder',
 '{"up_axis":"+Y","anchor_rule":"foot_bottom_center","forward_axis":"+Z","height_m":46}',
 '{"h":46,"l":16,"w":18,"tol_m":0.1}','1.0.0'),
('bld_shuto_arcade','SHUTO 赛博游艺馆',ARRAY['commercial','static'],600,
 '{"jsd":"models/jsd/bld_shuto_arcade.jsd","source":"shuto-edenfall"}',
 'gen_city_building',
 '{"kind":"commercial","floors":4,"neon":true}',
 426,true,'jsd','models/jsd/bld_shuto_arcade.jsd','bld_shuto_arcade_builder',
 '{"up_axis":"+Y","anchor_rule":"foot_bottom_center","forward_axis":"+Z","height_m":18}',
 '{"h":18,"l":14,"w":16,"tol_m":0.1}','1.0.0')
ON CONFLICT (model_code) DO UPDATE SET
 name=EXCLUDED.name,categories=EXCLUDED.categories,hp_max=EXCLUDED.hp_max,resource_manifest=EXCLUDED.resource_manifest,
 draw_spec=EXCLUDED.draw_spec,enabled=true,model_format=EXCLUDED.model_format,jsd_path=EXCLUDED.jsd_path,
 builder_id=EXCLUDED.builder_id,spatial_spec=EXCLUDED.spatial_spec,bbox_spec=EXCLUDED.bbox_spec,
 model_version=EXCLUDED.model_version,updated_at=NOW();

COMMIT;
