-- 反重力game 统一模型体系幂等种子数据（可重复执行）
-- 1. 生物模型：5 主角 + 多身高 NPC + 3 类丧尸（高速/慢速/异能）+ 动物 + 时间种子植物
INSERT INTO living_models (
  model_code, sub_type, name, height_m, weight_kg, body_type, hp_max, life_state,
  move_speed, run_speed, fly_speed, jump_speed, attack, defense, base_level, exp_reward,
  role_behavior, resource_manifest, generator_code, draw_spec, time_seed, change_formula, change_params
) VALUES
  ('soldier', 'player', '士兵', 1.72, 72.0, 'athletic', 100, 'alive', 3.2, 6.2, 38.0, 6.4, 18, 10, 1, 0,
   '{"role":"playable","combat":"melee_ranged"}'::jsonb,
   '{"glb":"models/char_hero_soldier.glb","anims":["anim_combat","anim_mocap","anim_ual","anim_climb","anim_ladder"]}'::jsonb,
   'gen_player_spawn', '{"scale":1.0,"unified_key":"char_hero"}'::jsonb, 0, 'none', '{}'::jsonb),
  ('ranger', 'player', '游侠', 1.72, 66.0, 'agile', 100, 'alive', 3.4, 6.6, 38.0, 6.6, 20, 8, 1, 0,
   '{"role":"playable","combat":"agile"}'::jsonb,
   '{"glb":"models/char_ranger.glb","anims":["anim_combat","anim_mocap","anim_ual","anim_climb","anim_ladder"]}'::jsonb,
   'gen_player_spawn', '{"scale":1.0,"unified_key":"char_ranger"}'::jsonb, 0, 'none', '{}'::jsonb),
  ('robert', 'player', '罗伯特', 1.72, 76.0, 'sturdy', 100, 'alive', 3.2, 6.2, 38.0, 6.4, 17, 12, 1, 0,
   '{"role":"playable","combat":"balanced"}'::jsonb,
   '{"glb":"models/char_robert.glb","anims":["anim_mocap","anim_ual","anim_climb","anim_ladder"]}'::jsonb,
   'gen_player_spawn', '{"scale":1.0,"unified_key":"char_robert"}'::jsonb, 0, 'none', '{}'::jsonb),
  ('yuki', 'player', '雪女', 1.68, 54.0, 'slender', 100, 'alive', 3.3, 6.4, 38.0, 6.5, 19, 9, 1, 0,
   '{"role":"playable","combat":"frost"}'::jsonb,
   '{"glb":"models/yuki_npc_sori_ko_01.glb","anims":["anim_ladder"]}'::jsonb,
   'gen_player_spawn', '{"scale":1.0,"unified_key":"char_yuki"}'::jsonb, 0, 'none', '{}'::jsonb),
  ('sky_flyer', 'player', '长风机甲', 2.45, 420.0, 'mecha_heavy', 120, 'alive', 3.8, 7.2, 52.0, 7.2, 32, 22, 1, 0,
   '{"role":"playable","combat":"mecha_flight","vfx":"changfeng_a3"}'::jsonb,
   '{"script":"script:changfeng_mecha","script_id":"changfeng-sky","script_ver":"2.3.0"}'::jsonb,
   'gen_player_spawn', '{"scale":1.0,"unified_key":"changfeng_mecha"}'::jsonb, 0, 'none', '{}'::jsonb),
  ('npc_office_m', 'npc', '横滨上班族', 1.76, 70.0, 'standard', 60, 'alive', 1.8, 3.6, 0.0, 4.0, 4, 3, 1, 0,
   '{"ai":"pedestrian_patrol","flee_on_combat":true}'::jsonb,
   '{"glb":"models/char_robert.glb"}'::jsonb,
   'gen_npc_street', '{"height_variance":0.06}'::jsonb, 101, 'none', '{}'::jsonb),
  ('npc_student_f', 'npc', '港区学生', 1.62, 50.0, 'slender', 50, 'alive', 2.0, 4.0, 0.0, 4.2, 3, 2, 1, 0,
   '{"ai":"pedestrian_patrol","flee_on_combat":true}'::jsonb,
   '{"glb":"models/yuki_npc_sori_ko_01.glb"}'::jsonb,
   'gen_npc_street', '{"height_variance":0.05}'::jsonb, 102, 'none', '{}'::jsonb),
  ('npc_tall_guard', 'npc', '港务警卫', 1.92, 92.0, 'tall_heavy', 140, 'alive', 2.4, 4.8, 0.0, 4.8, 16, 14, 3, 0,
   '{"ai":"guard_patrol","assist_player":true}'::jsonb,
   '{"glb":"models/char_hero_soldier.glb"}'::jsonb,
   'gen_npc_street', '{"scale":1.12}'::jsonb, 103, 'none', '{}'::jsonb),
  ('npc_child', 'npc', '街区孩童', 1.24, 28.0, 'small', 40, 'alive', 2.1, 4.2, 0.0, 3.8, 1, 1, 1, 0,
   '{"ai":"plaza_wander","flee_on_combat":true}'::jsonb,
   '{"glb":"models/yuki_npc_sori_ko_01.glb"}'::jsonb,
   'gen_npc_street', '{"scale":0.74}'::jsonb, 104, 'none', '{}'::jsonb),
  ('zombie_runner', 'hostile_zombie_fast', '疾走丧尸', 1.70, 58.0, 'gaunt', 80, 'alive', 4.6, 7.8, 0.0, 5.5, 18, 4, 2, 35,
   '{"ai":"aggro_chase","aggro_range_m":28,"attack_cd_s":0.9}'::jsonb,
   '{"glb":"models/char_ranger.glb","tint":"#4d6b53"}'::jsonb,
   'gen_zombie_wave', '{"pool_key":"zombie_fast"}'::jsonb, 201, 'night_enrage', '{"night_atk_mult":1.35}'::jsonb),
  ('zombie_walker', 'hostile_zombie_slow', '重装行尸', 1.84, 96.0, 'bulky', 180, 'alive', 1.9, 3.1, 0.0, 3.2, 24, 14, 3, 50,
   '{"ai":"aggro_tank","aggro_range_m":20,"attack_cd_s":1.6}'::jsonb,
   '{"glb":"models/char_robert.glb","tint":"#3d4f44"}'::jsonb,
   'gen_zombie_wave', '{"pool_key":"zombie_slow"}'::jsonb, 202, 'none', '{}'::jsonb),
  ('zombie_spitter', 'hostile_zombie_ability', '酸液异能尸', 1.66, 52.0, 'mutated', 110, 'alive', 2.8, 4.8, 0.0, 4.6, 28, 6, 4, 75,
   '{"ai":"ranged_spit","ability":"acid_bolt","range_m":18,"cd_s":3.2}'::jsonb,
   '{"glb":"models/char_hero_soldier.glb","tint":"#5f7a2c"}'::jsonb,
   'gen_zombie_wave', '{"pool_key":"zombie_ability"}'::jsonb, 203, 'periodic_surge', '{"period_sec":300,"dmg_mult":1.2}'::jsonb),
  ('animal_whale', 'animal', '横滨湾蓝鲸', 6.50, 48000.0, 'aquatic_giant', 2000, 'alive', 4.5, 8.0, 0.0, 6.0, 0, 40, 10, 0,
   '{"ai":"bay_breach_cycle","cycle_sec":11}'::jsonb,
   '{"procedural":"whale_trial"}'::jsonb,
   'gen_bay_whale', '{"x":144,"breach_y":4.6}'::jsonb, 301, 'tide_cycle', '{"period_sec":660}'::jsonb),
  ('plant_sakura_tree', 'plant', '街区樱花树', 6.20, 850.0, 'tree', 300, 'alive', 0.0, 0.0, 0.0, 0.0, 0, 20, 1, 0,
   '{"season_sensitive":true}'::jsonb,
   '{"procedural":"sakura_instanced"}'::jsonb,
   'gen_flora_seasonal', '{"species":"sakura"}'::jsonb, 20260401, 'seasonal_growth',
   '{"cycle_days":365,"bloom_day":95,"growth_rate_per_day":0.0025,"max_scale":1.45}'::jsonb)
ON CONFLICT (model_code) DO UPDATE SET
  sub_type=EXCLUDED.sub_type, name=EXCLUDED.name, height_m=EXCLUDED.height_m, weight_kg=EXCLUDED.weight_kg,
  body_type=EXCLUDED.body_type, hp_max=EXCLUDED.hp_max, move_speed=EXCLUDED.move_speed, run_speed=EXCLUDED.run_speed,
  fly_speed=EXCLUDED.fly_speed, jump_speed=EXCLUDED.jump_speed, attack=EXCLUDED.attack, defense=EXCLUDED.defense,
  role_behavior=EXCLUDED.role_behavior, resource_manifest=EXCLUDED.resource_manifest, generator_code=EXCLUDED.generator_code,
  draw_spec=EXCLUDED.draw_spec, time_seed=EXCLUDED.time_seed, change_formula=EXCLUDED.change_formula,
  change_params=EXCLUDED.change_params, enabled=TRUE, updated_at=NOW();

-- 2. 建筑模型（支持多分类标签、可坍塌 4 阶段几何/碰撞映射、时间老化公式）
INSERT INTO building_models (
  model_code, name, categories, hp_max, collapse_stages, resource_manifest,
  generator_code, draw_spec, time_seed, change_formula, change_params
) VALUES
  ('bld_enterable_house_2f', '双层可进入街屋', ARRAY['interactive','destructible','collapsible']::TEXT[], 600,
   '{"intact":{"height_m":6.3,"collidable":true,"enterable":true},"cracked":{"hp_pct":70,"height_m":6.3,"crack_level":1,"collidable":true},"partial":{"hp_pct":35,"height_m":3.4,"debris":true,"collidable":true},"ruins":{"hp_pct":0,"height_m":0.95,"debris":true,"enterable":false,"walkable_rubble":true}}'::jsonb,
   '{"procedural":"landmark_enterable_2f","anchor":[-196,0,18]}'::jsonb,
   'gen_landmark_buildings', '{"shared_pool":true}'::jsonb, 1001, 'weathering_decay', '{"decay_per_year":0.02}'::jsonb),
  ('bld_wooden_stairs_12', '12级室外木楼梯', ARRAY['static','interactive']::TEXT[], 400,
   '{"intact":{"steps":12,"y0":0,"y1":3.15,"collidable":true}}'::jsonb,
   '{"procedural":"exterior_wood_stairs_12","anchor":[-187,0,20.7]}'::jsonb,
   'gen_landmark_buildings', '{"stair_ramps":true,"handrails":true}'::jsonb, 1002, 'none', '{}'::jsonb),
  ('bld_old_warehouse', '港区老旧仓库', ARRAY['aging','destructible','collapsible']::TEXT[], 450,
   '{"intact":{"height_m":7.5,"collidable":true},"cracked":{"hp_pct":70,"height_m":7.5,"rust":0.45},"partial":{"hp_pct":35,"height_m":4.1,"debris":true},"ruins":{"hp_pct":0,"height_m":1.1,"debris":true,"walkable_rubble":true}}'::jsonb,
   '{"procedural":"warehouse_collapsible"}'::jsonb,
   'gen_port_buildings', '{"shared_pool":true}'::jsonb, 20200101, 'weathering_decay',
   '{"decay_per_year":0.06,"max_rust":0.92,"hp_loss_per_year":8}'::jsonb),
  ('bld_kunlun_palace', '昆仑悬空天宫', ARRAY['static','ambient','interactive']::TEXT[], 99999,
   '{"intact":{"base_y":120,"deck_y":120.584,"collidable":true}}'::jsonb,
   '{"script":"/zones/wonders-g63.js","zone_key":"sky_changfeng_cloudsea"}'::jsonb,
   'gen_sky_wonders', '{"unified_sky":true}'::jsonb, 9001, 'none', '{}'::jsonb)
ON CONFLICT (model_code) DO UPDATE SET
  name=EXCLUDED.name, categories=EXCLUDED.categories, hp_max=EXCLUDED.hp_max,
  collapse_stages=EXCLUDED.collapse_stages, resource_manifest=EXCLUDED.resource_manifest,
  generator_code=EXCLUDED.generator_code, draw_spec=EXCLUDED.draw_spec,
  time_seed=EXCLUDED.time_seed, change_formula=EXCLUDED.change_formula,
  change_params=EXCLUDED.change_params, enabled=TRUE, updated_at=NOW();

-- 3. 载具与物体模型
INSERT INTO vehicle_object_models (
  model_code, sub_type, name, durability_max, wear_rate, resource_manifest,
  generator_code, draw_spec, time_seed, change_formula, change_params
) VALUES
  ('veh_car', 'vehicle', '轿车', 240, 0.015, '{"glb":"models/veh_car.glb","bytes":47800}'::jsonb,
   'gen_city_traffic', '{"kind":"car","target_h":1.5,"seats":4,"max_speed":22,"cruise_min":7.5,"cruise_max":10.3,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb, 401, 'wear_linear', '{"wear_per_km":0.25}'::jsonb),
  ('veh_taxi', 'vehicle', '黑色出租车', 250, 0.015, '{"glb":"models/veh_taxi.glb","bytes":10084}'::jsonb,
   'gen_city_traffic', '{"kind":"car","target_h":1.5,"seats":4,"max_speed":22,"cruise_min":7.5,"cruise_max":10.3,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb, 402, 'wear_linear', '{"wear_per_km":0.25}'::jsonb),
  ('veh_city_taxi', 'vehicle', '蓝色横滨出租车', 250, 0.015, '{"glb":"models/kn_taxi.glb","bytes":25700}'::jsonb,
   'gen_city_traffic', '{"kind":"car","target_h":1.5,"seats":4,"max_speed":26,"cruise_min":7.5,"cruise_max":10.3,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb, 401, 'wear_linear', '{"wear_per_km":0.25}'::jsonb),
  ('veh_kei_van', 'vehicle', '白色轻型面包车', 260, 0.014, '{"glb":"models/veh_kei_van.glb","bytes":10216}'::jsonb,
   'gen_city_traffic', '{"kind":"car","target_h":1.9,"seats":4,"max_speed":20,"cruise_min":7.2,"cruise_max":9.8,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb, 403, 'wear_linear', '{"wear_per_km":0.24}'::jsonb),
  ('veh_truck', 'vehicle', '红色皮卡', 320, 0.012, '{"glb":"models/veh_truck.glb","bytes":25716}'::jsonb,
   'gen_city_traffic', '{"kind":"car","target_h":2.5,"seats":2,"max_speed":20,"cruise_min":7.0,"cruise_max":9.6,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb, 404, 'wear_linear', '{"wear_per_km":0.20}'::jsonb),
  ('kn_truck_flat', 'vehicle', '米色平板皮卡', 300, 0.012, '{"glb":"models/kn_truck_flat.glb","bytes":27672}'::jsonb,
   'gen_city_traffic', '{"kind":"car","target_h":1.7,"seats":2,"max_speed":20,"cruise_min":7.0,"cruise_max":9.6,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb, 405, 'wear_linear', '{"wear_per_km":0.20}'::jsonb),
  ('pf_bicycle', 'vehicle', '带车筐单车', 90, 0.010, '{"glb":"models/pf_bicycle.glb","bytes":8652}'::jsonb,
   'gen_city_traffic', '{"kind":"bike","target_h":1.05,"seats":1,"max_speed":11,"cruise_min":7.2,"cruise_max":8.0,"lane_offset":3.1,"radius":0.75,"requires_rider":true}'::jsonb, 406, 'wear_linear', '{"wear_per_km":0.15}'::jsonb),
  ('pf_moped', 'vehicle', '绿色外卖摩托', 140, 0.012, '{"glb":"models/pf_moped.glb","bytes":9868}'::jsonb,
   'gen_city_traffic', '{"kind":"moped","target_h":1.15,"seats":1,"max_speed":14,"cruise_min":11.8,"cruise_max":14.0,"lane_offset":2.7,"radius":0.75,"requires_rider":true}'::jsonb, 407, 'wear_linear', '{"wear_per_km":0.18}'::jsonb),
  ('obj_street_barrel', 'prop', '港区油桶', 40, 0.0, '{"procedural":"barrel_explosive"}'::jsonb,
   'gen_port_props', '{"blast_radius_m":6.5,"blast_impulse":18}'::jsonb, 402, 'none', '{}'::jsonb)
ON CONFLICT (model_code) DO UPDATE SET
  sub_type=EXCLUDED.sub_type, name=EXCLUDED.name, durability_max=EXCLUDED.durability_max,
  wear_rate=EXCLUDED.wear_rate, resource_manifest=EXCLUDED.resource_manifest,
  generator_code=EXCLUDED.generator_code, draw_spec=EXCLUDED.draw_spec,
  time_seed=EXCLUDED.time_seed, change_formula=EXCLUDED.change_formula,
  change_params=EXCLUDED.change_params, enabled=TRUE, updated_at=NOW();

-- 4. 后端生成器注册表
INSERT INTO model_generators (
  generator_code, target_table, model_code, zone_key, trigger_mode, interval_sec, max_active, spawn_formula, formula_params
) VALUES
  ('gen_player_spawn', 'living_models', 'sky_flyer', 'yokohama_core', 'manual', 0, 500, 'per_account_instance', '{"spawn":[-20,0,3.4]}'::jsonb),
  ('gen_npc_street', 'living_models', 'npc_office_m', 'yokohama_core', 'zone_enter', 120, 48, 'density_by_road', '{"count":16}'::jsonb),
  ('gen_zombie_wave', 'living_models', 'zombie_runner', 'port_quarantine', 'wave', 45, 24, 'wave_ramp', '{"base_count":4,"per_wave":2}'::jsonb),
  ('gen_bay_whale', 'living_models', 'animal_whale', 'yokohama_bay', 'schedule', 0, 1, 'singleton', '{"x":144,"z":24}'::jsonb),
  ('gen_flora_seasonal', 'living_models', 'plant_sakura_tree', 'yokohama_core', 'schedule', 3600, 120, 'seasonal_grid', '{"seed_offset":2026}'::jsonb),
  ('gen_landmark_buildings', 'building_models', 'bld_enterable_house_2f', 'yokohama_core', 'manual', 0, 4, 'fixed_anchor', '{"anchor":[-196,0,18]}'::jsonb),
  ('gen_port_buildings', 'building_models', 'bld_old_warehouse', 'port_quarantine', 'manual', 0, 8, 'fixed_anchor', '{"anchor":[-160,0,-40]}'::jsonb),
  ('gen_sky_wonders', 'building_models', 'bld_kunlun_palace', 'sky_changfeng_cloudsea', 'zone_enter', 0, 1, 'singleton', '{"anchor":[168,120,286]}'::jsonb),
  ('gen_city_traffic', 'vehicle_object_models', 'veh_city_taxi', 'yokohama_core', 'schedule', 30, 36, 'road_spline', '{"car_count":24,"bike_count":6,"moped_count":6,"total":36,"seed":20261218,"car_models":["veh_car","veh_taxi","veh_city_taxi","veh_kei_van","veh_truck","kn_truck_flat"],"bike_model":"pf_bicycle","moped_model":"pf_moped","rider_models":["char_woman","char_office","char_runner","char_worker","char_nurse","char_doctor"]}'::jsonb),
  ('gen_port_props', 'vehicle_object_models', 'obj_street_barrel', 'port_quarantine', 'zone_enter', 180, 30, 'cluster', '{"count":6}'::jsonb)
ON CONFLICT (generator_code) DO UPDATE SET
  target_table=EXCLUDED.target_table, model_code=EXCLUDED.model_code, zone_key=EXCLUDED.zone_key,
  trigger_mode=EXCLUDED.trigger_mode, interval_sec=EXCLUDED.interval_sec, max_active=EXCLUDED.max_active,
  spawn_formula=EXCLUDED.spawn_formula, formula_params=EXCLUDED.formula_params, enabled=TRUE, updated_at=NOW();
