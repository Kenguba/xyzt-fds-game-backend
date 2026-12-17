-- Round 18/20 模块C：北郊翠岭（中心 -80,-470 半径 75m 顶高 +26m，种子 20261218 确定性展开；瘦身去 100 条静态实例行）
INSERT INTO terrain_zones(id,zone_type,min_x_mm,max_x_mm,min_z_mm,max_z_mm,
  base_y_mm,peak_y_mm,blend_mm,water_surface_mm,water_bed_mm,priority,params,
  surface_mode,recipe_ver,layout_seed,surface_flags) VALUES
(8,'hill',-155000,-5000,-545000,-395000,0,26000,18000,NULL,NULL,30,
 '{"name":"north_emerald_hill","center_m":[-80,0,-470],"radius_m":75,"peak_m":26,"seed":20261218,"tree_count":64,"rock_count":36,"style_variant":"camp_lush"}'::jsonb,
 'rgb_splat_v1',1,20261218,7)
ON CONFLICT (id) DO UPDATE SET
  map_id=0,formula_ver=1,zone_type=EXCLUDED.zone_type,min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,
  min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,base_y_mm=EXCLUDED.base_y_mm,peak_y_mm=EXCLUDED.peak_y_mm,
  blend_mm=EXCLUDED.blend_mm,priority=EXCLUDED.priority,params=EXCLUDED.params,
  surface_mode=EXCLUDED.surface_mode,recipe_ver=EXCLUDED.recipe_ver,layout_seed=EXCLUDED.layout_seed,
  surface_flags=EXCLUDED.surface_flags,deleted_at=NULL;

-- 补齐北郊山松/山栎 jsd_path 与 spatial_spec（符合 MODEL_JSD_SPEC）
INSERT INTO living_models(model_code,sub_type,name,height_m,weight_kg,body_type,hp_max,move_speed,run_speed,jump_speed,attack,defense,model_format,jsd_path,builder_id,spatial_spec,bbox_spec) VALUES
('plant_tree_pine_hill','plant','北郊山松',7.2,920,'tree',300,0,0,0,0,20,'jsd','/models/jsd/grass_macro_north.jsd','plant_tree_pine_hill','{"anchor_rule":"foot_bottom_center","up_axis":"+Y","origin":[0,0,0],"trunk_r":0.28,"crown_r":1.75,"height_m":7.2}'::jsonb,'{"r":0.55,"h":7.2}'::jsonb),
('plant_tree_oak_hill','plant','北郊山栎',6.4,860,'tree',300,0,0,0,0,20,'jsd','/models/jsd/grass_macro_north.jsd','plant_tree_oak_hill','{"anchor_rule":"foot_bottom_center","up_axis":"+Y","origin":[0,0,0],"trunk_r":0.32,"crown_r":2.05,"height_m":6.4}'::jsonb,'{"r":0.60,"h":6.4}'::jsonb)
ON CONFLICT (model_code) DO UPDATE SET
  name=EXCLUDED.name,height_m=EXCLUDED.height_m,jsd_path=EXCLUDED.jsd_path,
  spatial_spec=EXCLUDED.spatial_spec,bbox_spec=EXCLUDED.bbox_spec,updated_at=NOW();

INSERT INTO vehicle_object_models(model_code,sub_type,name,durability_max,wear_rate,model_format,jsd_path,builder_id,spatial_spec,bbox_spec) VALUES
('prop_rock_granite_hill','prop','北郊花岗巨岩',500,0,'jsd','/models/jsd/grass_macro_north.jsd','prop_rock_granite_hill','{"anchor_rule":"foot_bottom_center","up_axis":"+Y","origin":[0,0,0],"radius_m":1.15,"height_m":1.65}'::jsonb,'{"r":1.15,"h":1.65}'::jsonb),
('prop_rock_cluster_hill','prop','北郊山坡碎石堆',400,0,'jsd','/models/jsd/grass_macro_north.jsd','prop_rock_cluster_hill','{"anchor_rule":"foot_bottom_center","up_axis":"+Y","origin":[0,0,0],"radius_m":0.95,"height_m":0.95}'::jsonb,'{"r":0.95,"h":0.95}'::jsonb)
ON CONFLICT (model_code) DO UPDATE SET
  name=EXCLUDED.name,jsd_path=EXCLUDED.jsd_path,spatial_spec=EXCLUDED.spatial_spec,bbox_spec=EXCLUDED.bbox_spec,updated_at=NOW();

-- 清理旧版 100 条预展开静态实例（改由 seed=20261218 确定性展开，仅存玩家变更）
DELETE FROM model_instances WHERE zone_key='north_emerald_hill' AND (instance_key LIKE 'hill_nh_tree_%' OR instance_key LIKE 'hill_nh_rock_%');
