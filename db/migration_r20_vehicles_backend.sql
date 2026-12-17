-- Round 20: 车辆后端化（8个车辆模型全登记 vehicle_object_models + gen_city_traffic 参数化 24汽车+6单车+6摩托=36辆）
-- 幂等可重复执行；veh_city_taxi 已有记录原位补齐字段不重复建

INSERT INTO vehicle_object_models (
  model_code, sub_type, name, durability_max, wear_rate, resource_manifest,
  generator_code, draw_spec, time_seed, change_formula, change_params,
  model_format, bbox_spec
) VALUES
  ('veh_car', 'vehicle', '轿车', 240, 0.015,
   '{"glb":"models/veh_car.glb","bytes":47800}'::jsonb,
   'gen_city_traffic',
   '{"kind":"car","target_h":1.5,"seats":4,"max_speed":22,"cruise_min":7.5,"cruise_max":10.3,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb,
   401, 'wear_linear', '{"wear_per_km":0.25}'::jsonb,
   'glb', '{"w":1.74,"h":1.72,"l":3.50}'::jsonb),

  ('veh_taxi', 'vehicle', '黑色出租车', 250, 0.015,
   '{"glb":"models/veh_taxi.glb","bytes":10084}'::jsonb,
   'gen_city_traffic',
   '{"kind":"car","target_h":1.5,"seats":4,"max_speed":22,"cruise_min":7.5,"cruise_max":10.3,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb,
   402, 'wear_linear', '{"wear_per_km":0.25}'::jsonb,
   'glb', '{"w":1.82,"h":1.69,"l":4.40}'::jsonb),

  ('veh_city_taxi', 'vehicle', '蓝色横滨出租车', 250, 0.015,
   '{"glb":"models/kn_taxi.glb","bytes":25700}'::jsonb,
   'gen_city_traffic',
   '{"kind":"car","target_h":1.5,"seats":4,"max_speed":26,"cruise_min":7.5,"cruise_max":10.3,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb,
   401, 'wear_linear', '{"wear_per_km":0.25}'::jsonb,
   'glb', '{"w":1.50,"h":1.50,"l":2.75}'::jsonb),

  ('veh_kei_van', 'vehicle', '白色轻型面包车', 260, 0.014,
   '{"glb":"models/veh_kei_van.glb","bytes":10216}'::jsonb,
   'gen_city_traffic',
   '{"kind":"car","target_h":1.9,"seats":4,"max_speed":20,"cruise_min":7.2,"cruise_max":9.8,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb,
   403, 'wear_linear', '{"wear_per_km":0.24}'::jsonb,
   'glb', '{"w":1.76,"h":1.87,"l":3.23}'::jsonb),

  ('veh_truck', 'vehicle', '红色皮卡', 320, 0.012,
   '{"glb":"models/veh_truck.glb","bytes":25716}'::jsonb,
   'gen_city_traffic',
   '{"kind":"car","target_h":2.5,"seats":2,"max_speed":20,"cruise_min":7.0,"cruise_max":9.6,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb,
   404, 'wear_linear', '{"wear_per_km":0.20}'::jsonb,
   'glb', '{"w":1.50,"h":1.30,"l":2.95}'::jsonb),

  ('kn_truck_flat', 'vehicle', '米色平板皮卡', 300, 0.012,
   '{"glb":"models/kn_truck_flat.glb","bytes":27672}'::jsonb,
   'gen_city_traffic',
   '{"kind":"car","target_h":1.7,"seats":2,"max_speed":20,"cruise_min":7.0,"cruise_max":9.6,"lane_offset":1.8,"radius":1.55,"requires_rider":false}'::jsonb,
   405, 'wear_linear', '{"wear_per_km":0.20}'::jsonb,
   'glb', '{"w":1.50,"h":1.30,"l":2.75}'::jsonb),

  ('pf_bicycle', 'vehicle', '带车筐单车', 90, 0.010,
   '{"glb":"models/pf_bicycle.glb","bytes":8652}'::jsonb,
   'gen_city_traffic',
   '{"kind":"bike","target_h":1.05,"seats":1,"max_speed":11,"cruise_min":7.2,"cruise_max":8.0,"lane_offset":3.1,"radius":0.75,"requires_rider":true}'::jsonb,
   406, 'wear_linear', '{"wear_per_km":0.15}'::jsonb,
   'glb', '{"w":0.64,"h":1.04,"l":1.69}'::jsonb),

  ('pf_moped', 'vehicle', '绿色外卖摩托', 140, 0.012,
   '{"glb":"models/pf_moped.glb","bytes":9868}'::jsonb,
   'gen_city_traffic',
   '{"kind":"moped","target_h":1.15,"seats":1,"max_speed":14,"cruise_min":11.8,"cruise_max":14.0,"lane_offset":2.7,"radius":0.75,"requires_rider":true}'::jsonb,
   407, 'wear_linear', '{"wear_per_km":0.18}'::jsonb,
   'glb', '{"w":0.66,"h":1.33,"l":1.80}'::jsonb)
ON CONFLICT (model_code) DO UPDATE SET
  sub_type = EXCLUDED.sub_type,
  name = EXCLUDED.name,
  durability_max = EXCLUDED.durability_max,
  wear_rate = EXCLUDED.wear_rate,
  resource_manifest = EXCLUDED.resource_manifest,
  generator_code = EXCLUDED.generator_code,
  draw_spec = EXCLUDED.draw_spec,
  time_seed = EXCLUDED.time_seed,
  change_formula = EXCLUDED.change_formula,
  change_params = EXCLUDED.change_params,
  model_format = EXCLUDED.model_format,
  bbox_spec = EXCLUDED.bbox_spec,
  enabled = TRUE,
  updated_at = NOW();

-- 更新交通生成器参数：汽车 12->24，单车 6，摩托 6，合计 36（后续增减只改后端表）
INSERT INTO model_generators (
  generator_code, target_table, model_code, zone_key, trigger_mode, interval_sec, max_active, spawn_formula, formula_params
) VALUES (
  'gen_city_traffic', 'vehicle_object_models', 'veh_city_taxi', 'yokohama_core', 'schedule', 30, 36, 'road_spline',
  '{"car_count":24,"bike_count":6,"moped_count":6,"total":36,"seed":20261218,"car_models":["veh_car","veh_taxi","veh_city_taxi","veh_kei_van","veh_truck","kn_truck_flat"],"bike_model":"pf_bicycle","moped_model":"pf_moped","rider_models":["char_woman","char_office","char_runner","char_worker","char_nurse","char_doctor"]}'::jsonb
)
ON CONFLICT (generator_code) DO UPDATE SET
  max_active = EXCLUDED.max_active,
  spawn_formula = EXCLUDED.spawn_formula,
  formula_params = EXCLUDED.formula_params,
  enabled = TRUE,
  updated_at = NOW();
