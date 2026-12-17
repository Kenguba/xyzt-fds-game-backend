-- 反重力game 世界模型打通幂等迁移脚本（可重复执行，严格不破坏既有表与用户数据）
-- 覆盖：
--   1. building_models 补齐 694 栋建筑全部类型模板（住宅/商场/办公/仓库/工厂/地标/市政/自定义）
--   2. buildings 表加 model_code 列 + 空间分块索引，并 100% 逐栋回填 694 栋建筑
--   3. 昆仑天宫 (bld_kunlun_palace) 升级为 .jsd 登记并补齐 spatial_spec / bbox_spec
--   4. 高架桥 (viaduct_53_54_55) 登记进 building_models（type=jsd，完整空间定义/包围盒/锚点）并关联 road_segments(#53/#54/#55) 与 model_instances
--   5. 活体 / 载具 / 物件 / 地标实例全部在 model_instances 指向各自模型表，无一例外

BEGIN;

-- 0. 幂等确保 .jsd 登记列存在
DO $$
DECLARE
  tbl TEXT;
BEGIN
  FOREACH tbl IN ARRAY ARRAY['living_models', 'building_models', 'vehicle_object_models'] LOOP
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS model_format TEXT NOT NULL DEFAULT ''glb''', tbl);
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS jsd_path TEXT NOT NULL DEFAULT ''''', tbl);
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS builder_id TEXT NOT NULL DEFAULT ''''', tbl);
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS spatial_spec JSONB NOT NULL DEFAULT ''{}''::jsonb', tbl);
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS bbox_spec JSONB NOT NULL DEFAULT ''{}''::jsonb', tbl);
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS model_version TEXT NOT NULL DEFAULT ''1.0.0''', tbl);
  END LOOP;
END $$;

-- 1. 建筑模型表补齐全部建筑类型模板（按 694 栋实际 template_id 语义归类）
INSERT INTO building_models (
  model_code, name, categories, hp_max, collapse_stages, resource_manifest,
  generator_code, draw_spec, time_seed, change_formula, change_params,
  model_format, jsd_path, builder_id, spatial_spec, bbox_spec, model_version
) VALUES
  ('bld_residential_danchi', '团地住宅楼', ARRAY['residential','static','destructible']::TEXT[], 800,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1058,1059,1060,1061]}'::jsonb,
   'gen_city_buildings', '{"building_type":"residential","width_m":14.0,"depth_m":10.0,"height_m":18.0,"floors":5}'::jsonb,
   2001, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_residential_house', '独栋住宅', ARRAY['residential','static','destructible']::TEXT[], 450,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1063,1064,1065,1066,1067]}'::jsonb,
   'gen_city_buildings', '{"building_type":"residential","width_m":9.0,"depth_m":8.5,"height_m":8.0,"floors":2}'::jsonb,
   2002, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_residential_mansion', '多层公寓楼', ARRAY['residential','static','destructible']::TEXT[], 1200,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1071,1072,1073,1074,1075,1076]}'::jsonb,
   'gen_city_buildings', '{"building_type":"residential","width_m":12.0,"depth_m":12.0,"height_m":28.0,"floors":8}'::jsonb,
   2003, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_residential_tower', '高层住宅塔楼', ARRAY['residential','static','destructible']::TEXT[], 2400,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1090]}'::jsonb,
   'gen_city_buildings', '{"building_type":"residential","width_m":12.0,"depth_m":12.0,"height_m":40.0,"floors":13}'::jsonb,
   2004, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_residential_apt', '木构低层公寓', ARRAY['residential','static','destructible']::TEXT[], 500,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1092,1093,1094]}'::jsonb,
   'gen_city_buildings', '{"building_type":"residential","width_m":10.5,"depth_m":7.5,"height_m":7.5,"floors":2}'::jsonb,
   2005, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_residential_suburb', '郊区程序化独栋住宅', ARRAY['residential','interactive','destructible']::TEXT[], 520,
   '{"intact":{"collidable":true,"enterable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"jsd","procedural":"suburb_modular_house","template_ids":[1011,1051]}'::jsonb,
   'gen_city_buildings', '{"building_type":"residential","width_m":12.0,"depth_m":10.0,"height_m":9.5,"floors":2,"enterable_tids":[1011]}'::jsonb,
   2006, 'none', '{}'::jsonb, 'jsd', '', 'suburb_house_builder', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_mixed_shophouse', '商住混合楼', ARRAY['commercial','residential','static']::TEXT[], 750,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1047,1048,1049,1050,1084,1085,1086]}'::jsonb,
   'gen_city_buildings', '{"building_type":"mixed_commercial","width_m":9.5,"depth_m":9.0,"height_m":12.5,"floors":3}'::jsonb,
   2007, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_commercial_shop', '商业街铺与看板店', ARRAY['commercial','static','destructible']::TEXT[], 650,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1001,1002,1003,1004,1005,1006,1007,1008,1010,1055,1056,1068,1069,1070]}'::jsonb,
   'gen_city_buildings', '{"building_type":"commercial_shop","width_m":8.9,"depth_m":5.4,"height_m":6.8,"floors":2}'::jsonb,
   2008, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_commercial_mall', '商场与商业租户楼', ARRAY['commercial','mall','static']::TEXT[], 1800,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1044,1045,1046,1087,1088,1089]}'::jsonb,
   'gen_city_buildings', '{"building_type":"mall","width_m":11.7,"depth_m":11.0,"height_m":24.0,"floors":6}'::jsonb,
   2009, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_commercial_bath', '公共浴场建筑', ARRAY['commercial','facility','static']::TEXT[], 700,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1052,1098]}'::jsonb,
   'gen_city_buildings', '{"building_type":"bathhouse","width_m":6.84,"depth_m":6.84,"height_m":10.0,"floors":2}'::jsonb,
   2010, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_office_tower', '摩天办公写字楼', ARRAY['office','skyscraper','static']::TEXT[], 3200,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1039,1040,1041,1042,1043,1077,1078,1079]}'::jsonb,
   'gen_city_buildings', '{"building_type":"office","width_m":10.4,"depth_m":10.5,"height_m":36.0,"floors":11}'::jsonb,
   2011, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_urban_building', '城市综合商业办公楼', ARRAY['urban','office','static']::TEXT[], 1600,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1012,1013,1014,1015,1016,1017,1018,1019,1020,1021,1022,1023,1024,1025,1026,1027,1028,1029,1030,1031,1032,1033,1034,1035,1036,1037,1038,1081,1082,1083]}'::jsonb,
   'gen_city_buildings', '{"building_type":"urban_complex","width_m":7.6,"depth_m":7.6,"height_m":28.0,"floors":8}'::jsonb,
   2012, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_warehouse_port', '河岸仓库与仓储工坊', ARRAY['warehouse','factory','destructible']::TEXT[], 900,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1009,1091]}'::jsonb,
   'gen_port_buildings', '{"building_type":"warehouse","width_m":11.1,"depth_m":10.1,"height_m":9.0,"floors":1}'::jsonb,
   2013, 'weathering_decay', '{"decay_per_year":0.04}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_warehouse_redbrick', '横滨红砖仓库地标', ARRAY['warehouse','landmark','static']::TEXT[], 5000,
   '{"intact":{"collidable":true}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[2002]}'::jsonb,
   'gen_landmark_buildings', '{"building_type":"warehouse_landmark","width_m":28.0,"depth_m":12.0,"height_m":14.0,"floors":3}'::jsonb,
   2014, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_landmark_tower', '横滨地标塔', ARRAY['office','landmark','static']::TEXT[], 12000,
   '{"intact":{"collidable":true}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[2001]}'::jsonb,
   'gen_landmark_buildings', '{"building_type":"landmark_tower","width_m":28.0,"depth_m":28.0,"height_m":96.0,"floors":30}'::jsonb,
   2015, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_factory_facility', '工厂市政与停车设施', ARRAY['factory','facility','static']::TEXT[], 1100,
   '{"intact":{"collidable":true},"cracked":{"hp_pct":70},"partial":{"hp_pct":35},"ruins":{"hp_pct":0}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[1053,1054,1057,1062,1080,1095,1096,1097]}'::jsonb,
   'gen_city_buildings', '{"building_type":"factory_facility","width_m":10.0,"depth_m":10.0,"height_m":12.0,"floors":3}'::jsonb,
   2016, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  ('bld_custom_placeholder', '自定义占位构件建筑', ARRAY['custom','static']::TEXT[], 300,
   '{"intact":{"collidable":true}}'::jsonb,
   '{"format":"glb","asset_api":"/api/assets/manifest","template_ids":[0,1]}'::jsonb,
   'gen_city_buildings', '{"building_type":"custom","width_m":1.0,"depth_m":1.0,"height_m":1.0,"floors":1}'::jsonb,
   2017, 'none', '{}'::jsonb, 'glb', '', '', '{"anchor_rule":"foot_bottom_center","up_axis":"+Y"}'::jsonb, '{"tol_m":0.05}'::jsonb, '1.0.0'),

  -- 3. 昆仑天宫升级 .jsd 登记并补全空间定义与包围盒
  ('bld_kunlun_palace', '昆仑悬空天宫', ARRAY['static','ambient','interactive','landmark']::TEXT[], 99999,
   '{"intact":{"base_y":120,"deck_y":120.584,"collidable":true}}'::jsonb,
   '{"jsd":"/models/jsd/kunlun_palace.jsd","script":"/zones/wonders-g63.js","zone_key":"sky_changfeng_cloudsea"}'::jsonb,
   'gen_sky_wonders', '{"building_type":"sky_landmark","unified_sky":true,"width_m":48.0,"depth_m":48.0,"height_m":47.0}'::jsonb,
   9001, 'none', '{}'::jsonb,
   'jsd', '/models/jsd/kunlun_palace.jsd', 'kunlun_palace_builder',
   '{"origin":[168,120,286],"start":[168,120,262],"end":[168,120,310],"direction_vector":[0,0,1],"control_points":[[168,120,262],[168,120.584,286],[168,120,310]],"anchor":[168,120,286],"anchor_rule":"foot_bottom_center","up_axis":"+Y","base_y_offset":-2.0,"deck_y":120.584,"deck_half":23.4,"rotation_y_deg":0,"scale":[1,1,1]}'::jsonb,
   '{"min":[144,118,262],"max":[192,165,310],"size":[48,47,48],"tol_m":0.05}'::jsonb,
   '1.0.0'),

  -- 4. 高架桥 viaduct_53_54_55 登记进 building_models（类型 jsd、路径、完整空间定义与包围盒）
  ('viaduct_53_54_55', '高架桥53/54/55', ARRAY['infrastructure','bridge','static']::TEXT[], 99999,
   '{"intact":{"collidable":true,"road_ids":[53,54,55]}}'::jsonb,
   '{"jsd":"/models/jsd/viaduct_53_54_55.jsd","road_ids":[53,54,55]}'::jsonb,
   'gen_city_infrastructure',
   '{"building_type":"viaduct","params":{"segments":[{"id":53,"kind":"ramp","from":[126,0,-44],"to":[126,12,26],"width":9,"deck_h":1.2,"pier_spacing":18},{"id":54,"kind":"elevated_bridge","from":[126,12,26],"to":[220,12,26],"width":10,"deck_h":1.2,"pier_spacing":24},{"id":55,"kind":"ramp","from":[220,12,26],"to":[220,0,86],"width":9,"deck_h":1.2,"pier_spacing":18}],"corner_fillet_radius":18,"parapet_h":0.55,"colors":{"asphalt":3422268,"parapet":12173000,"rail":9082012,"pier":10133670}}}'::jsonb,
   9053, 'none', '{}'::jsonb,
   'jsd', '/models/jsd/viaduct_53_54_55.jsd', 'viaduct_builder',
   '{"origin":[126,0,-44],"start":[126,0,-44],"end":[220,0,86],"control_points":[[126,0,-44],[126,12,26],[220,12,26],[220,0,86]],"direction_vectors":[[0,12,70],[94,0,0],[0,-12,60]],"anchor":[126,0,-44],"anchor_rule":"foot_bottom_center","up_axis":"+Y","base_y_offset":-1.0,"rotation_y_deg":0,"scale":[1,1,1]}'::jsonb,
   '{"min":[121.1,-1.0,-45.0525],"max":[224.9,12.78,86.0],"tol_m":0.05}'::jsonb,
   '1.0.0')
ON CONFLICT (model_code) DO UPDATE SET
  name = EXCLUDED.name,
  categories = EXCLUDED.categories,
  hp_max = EXCLUDED.hp_max,
  collapse_stages = EXCLUDED.collapse_stages,
  resource_manifest = EXCLUDED.resource_manifest,
  generator_code = EXCLUDED.generator_code,
  draw_spec = EXCLUDED.draw_spec,
  time_seed = EXCLUDED.time_seed,
  change_formula = EXCLUDED.change_formula,
  change_params = EXCLUDED.change_params,
  model_format = EXCLUDED.model_format,
  jsd_path = EXCLUDED.jsd_path,
  builder_id = EXCLUDED.builder_id,
  spatial_spec = EXCLUDED.spatial_spec,
  bbox_spec = EXCLUDED.bbox_spec,
  model_version = EXCLUDED.model_version,
  enabled = TRUE,
  updated_at = NOW();

-- 补齐对应生成器（幂等）
INSERT INTO model_generators (
  generator_code, target_table, model_code, zone_key, trigger_mode, interval_sec, max_active, spawn_formula, formula_params
) VALUES
  ('gen_city_buildings', 'building_models', 'bld_urban_building', 'yokohama_core', 'manual', 0, 500, 'fixed_anchor', '{}'::jsonb),
  ('gen_city_infrastructure', 'building_models', 'viaduct_53_54_55', 'yokohama_core', 'manual', 0, 16, 'fixed_anchor', '{"road_ids":[53,54,55]}'::jsonb)
ON CONFLICT (generator_code) DO UPDATE SET
  target_table = EXCLUDED.target_table,
  model_code = EXCLUDED.model_code,
  zone_key = EXCLUDED.zone_key,
  formula_params = EXCLUDED.formula_params,
  enabled = TRUE,
  updated_at = NOW();

-- 2. 地图表 buildings 加 model_code 列与空间索引，并 100% 逐栋回填 694 栋建筑
ALTER TABLE buildings ADD COLUMN IF NOT EXISTS model_code TEXT NOT NULL DEFAULT '';
CREATE INDEX IF NOT EXISTS idx_buildings_model_code ON buildings (map_id, model_code) WHERE deleted_at IS NULL;
CREATE INDEX IF NOT EXISTS idx_buildings_spatial_xz ON buildings (map_id, anchor_x_mm, anchor_z_mm) WHERE deleted_at IS NULL;

UPDATE buildings
SET model_code = CASE
  WHEN template_id IN (1058, 1059, 1060, 1061) THEN 'bld_residential_danchi'
  WHEN template_id IN (1063, 1064, 1065, 1066, 1067) THEN 'bld_residential_house'
  WHEN template_id IN (1071, 1072, 1073, 1074, 1075, 1076) THEN 'bld_residential_mansion'
  WHEN template_id = 1090 THEN 'bld_residential_tower'
  WHEN template_id IN (1092, 1093, 1094) THEN 'bld_residential_apt'
  WHEN template_id IN (1011, 1051) THEN 'bld_residential_suburb'
  WHEN template_id IN (1047, 1048, 1049, 1050, 1084, 1085, 1086) THEN 'bld_mixed_shophouse'
  WHEN template_id IN (1001, 1002, 1003, 1004, 1005, 1006, 1007, 1008, 1010, 1055, 1056, 1068, 1069, 1070) THEN 'bld_commercial_shop'
  WHEN template_id IN (1044, 1045, 1046, 1087, 1088, 1089) THEN 'bld_commercial_mall'
  WHEN template_id IN (1052, 1098) THEN 'bld_commercial_bath'
  WHEN template_id IN (1039, 1040, 1041, 1042, 1043, 1077, 1078, 1079) THEN 'bld_office_tower'
  WHEN template_id IN (1012, 1013, 1014, 1015, 1016, 1017, 1018, 1019, 1020, 1021, 1022, 1023, 1024, 1025, 1026, 1027, 1028, 1029, 1030, 1031, 1032, 1033, 1034, 1035, 1036, 1037, 1038, 1081, 1082, 1083) THEN 'bld_urban_building'
  WHEN template_id IN (1009, 1091) THEN 'bld_warehouse_port'
  WHEN template_id = 2002 THEN 'bld_warehouse_redbrick'
  WHEN template_id = 2001 THEN 'bld_landmark_tower'
  WHEN template_id IN (1053, 1054, 1057, 1062, 1080, 1095, 1096, 1097) THEN 'bld_factory_facility'
  WHEN template_id IN (0, 1) THEN 'bld_custom_placeholder'
  ELSE 'bld_urban_building'
END
WHERE deleted_at IS NULL AND (model_code = '' OR model_code IS NULL);

-- 道路表加 model_code 并将高架桥段 #53/#54/#55 指向 viaduct_53_54_55
ALTER TABLE road_segments ADD COLUMN IF NOT EXISTS model_code TEXT NOT NULL DEFAULT '';
UPDATE road_segments SET model_code = 'viaduct_53_54_55' WHERE id IN (53, 54, 55) AND model_code <> 'viaduct_53_54_55';

-- 补齐 living_models 第 6 主角 runner_woman（确保与 character_models 6 角色同源）
INSERT INTO living_models (
  model_code, sub_type, name, height_m, weight_kg, body_type, hp_max, life_state,
  move_speed, run_speed, fly_speed, jump_speed, attack, defense, base_level, exp_reward,
  role_behavior, resource_manifest, generator_code, draw_spec, time_seed, change_formula, change_params
) VALUES (
  'runner_woman', 'player', '跑者', 1.70, 56.0, 'agile', 100, 'alive',
  3.6, 7.0, 38.0, 6.8, 18, 9, 1, 0,
  '{"role":"playable","combat":"agile_runner"}'::jsonb,
  '{"glb":"models/cand/007_vinish_runner-woman.glb","anims":["anim_combat","anim_ual2","anim_climb","anim_ladder"]}'::jsonb,
  'gen_player_spawn', '{"scale":1.0,"unified_key":"char_runner_woman"}'::jsonb, 0, 'none', '{}'::jsonb
) ON CONFLICT (model_code) DO UPDATE SET
  name = EXCLUDED.name, resource_manifest = EXCLUDED.resource_manifest,
  draw_spec = EXCLUDED.draw_spec, enabled = TRUE, updated_at = NOW();

-- 5. 地图世界实例表 model_instances 空间索引与全量活体/载具/物件/地标/高架桥指向模型表（无一例外）
CREATE INDEX IF NOT EXISTS idx_model_instances_spatial_xz ON model_instances (pos_x, pos_z);

INSERT INTO model_instances (
  instance_key, model_table, model_code, zone_key, owner_uid,
  pos_x, pos_y, pos_z, yaw, scale, hp, hp_max, life_state, collapse_stage, state_json
) VALUES
  ('inst_viaduct_53_54_55', 'building_models', 'viaduct_53_54_55', 'yokohama_core', 0,
   126.0, 0.0, -44.0, 0.0, 1.0, 99999, 99999, 'alive', 'intact',
   '{"road_ids":[53,54,55],"model_format":"jsd","jsd_path":"/models/jsd/viaduct_53_54_55.jsd"}'::jsonb),
  ('inst_kunlun_palace', 'building_models', 'bld_kunlun_palace', 'sky_changfeng_cloudsea', 0,
   168.0, 120.0, 286.0, 0.0, 1.0, 99999, 99999, 'alive', 'intact',
   '{"model_format":"jsd","jsd_path":"/models/jsd/kunlun_palace.jsd","deck_y":120.584}'::jsonb),
  ('inst_landmark_house_2f', 'building_models', 'bld_enterable_house_2f', 'yokohama_core', 0,
   -196.0, 0.0, 18.0, 0.0, 1.0, 600, 600, 'alive', 'intact', '{}'::jsonb),
  ('inst_landmark_stairs_12', 'building_models', 'bld_wooden_stairs_12', 'yokohama_core', 0,
   -187.0, 0.0, 20.7, 0.0, 1.0, 400, 400, 'alive', 'intact', '{}'::jsonb),
  ('inst_port_warehouse_01', 'building_models', 'bld_old_warehouse', 'port_quarantine', 0,
   -160.0, 0.0, -40.0, 0.0, 1.0, 450, 450, 'alive', 'intact', '{}'::jsonb),
  ('inst_bay_whale_01', 'living_models', 'animal_whale', 'yokohama_bay', 0,
   144.0, 0.0, 24.0, 0.0, 1.0, 2000, 2000, 'alive', 'intact', '{}'::jsonb),
  ('inst_sakura_tree_01', 'living_models', 'plant_sakura_tree', 'yokohama_core', 0,
   -12.0, 0.0, 10.0, 0.0, 1.0, 300, 300, 'alive', 'intact', '{}'::jsonb),
  ('inst_npc_office_01', 'living_models', 'npc_office_m', 'yokohama_core', 0,
   -18.0, 0.0, 4.0, 0.0, 1.0, 60, 60, 'alive', 'intact', '{}'::jsonb),
  ('inst_npc_student_01', 'living_models', 'npc_student_f', 'yokohama_core', 0,
   -14.0, 0.0, 6.0, 0.0, 1.0, 50, 50, 'alive', 'intact', '{}'::jsonb),
  ('inst_npc_guard_01', 'living_models', 'npc_tall_guard', 'yokohama_core', 0,
   120.0, 0.0, 0.0, 0.0, 1.0, 140, 140, 'alive', 'intact', '{}'::jsonb),
  ('inst_zombie_runner_01', 'living_models', 'zombie_runner', 'port_quarantine', 0,
   -155.0, 0.0, -35.0, 0.0, 1.0, 80, 80, 'alive', 'intact', '{}'::jsonb),
  ('inst_taxi_01', 'vehicle_object_models', 'veh_city_taxi', 'yokohama_core', 0,
   -10.0, 0.0, 0.0, 0.0, 1.0, 250, 250, 'alive', 'intact', '{}'::jsonb),
  ('inst_barrel_01', 'vehicle_object_models', 'obj_street_barrel', 'port_quarantine', 0,
   -158.0, 0.0, -38.0, 0.0, 1.0, 40, 40, 'alive', 'intact', '{}'::jsonb)
ON CONFLICT (instance_key) DO UPDATE SET
  model_table = EXCLUDED.model_table,
  model_code = EXCLUDED.model_code,
  zone_key = EXCLUDED.zone_key,
  pos_x = EXCLUDED.pos_x,
  pos_y = EXCLUDED.pos_y,
  pos_z = EXCLUDED.pos_z,
  state_json = EXCLUDED.state_json,
  updated_at = NOW();

COMMIT;
