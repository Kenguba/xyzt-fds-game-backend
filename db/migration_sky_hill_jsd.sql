-- Round 18 模块A：JS山体与天空物 .jsd 登记入后端 building_models + model_instances（幂等可重跑）
INSERT INTO building_models (
  model_code, name, categories, hp_max, collapse_stages, resource_manifest,
  generator_code, draw_spec, model_format, jsd_path, builder_id, spatial_spec, bbox_spec, model_version
) VALUES
('bld_sky_pandora_mountain','潘多拉悬浮山',ARRAY['static','sky','walkable']::TEXT[],99999,'{}'::jsonb,
 '{"script":"/zones/wonders-g63.js","zone_key":"sky_changfeng_cloudsea"}'::jsonb,'gen_sky_wonders',
 '{"size":44,"base_y":140,"deck_y":140.15}'::jsonb,'jsd','/models/jsd/sky_pandora_mountain.jsd','sky_pandora_builder',
 '{"origin":[360,140,420],"deck_y":140.15,"deck_half":21.4,"anchor_rule":"foot_bottom_center"}'::jsonb,
 '{"min":[338,128,398],"max":[382,174,442]}'::jsonb,'1.0.0'),
('bld_sky_trisolaris_fleet','三体第一舰队',ARRAY['static','sky','walkable']::TEXT[],99999,'{}'::jsonb,
 '{"script":"/zones/wonders-g63.js","zone_key":"sky_changfeng_cloudsea"}'::jsonb,'gen_sky_wonders',
 '{"size":64,"base_y":200,"deck_y":200.15}'::jsonb,'jsd','/models/jsd/sky_trisolaris_fleet.jsd','sky_trisolaris_builder',
 '{"origin":[168,200,358],"deck_y":200.15,"deck_half":31.2,"anchor_rule":"foot_bottom_center"}'::jsonb,
 '{"min":[136,196,326],"max":[200,224,390]}'::jsonb,'1.0.0'),
('bld_sky_navigator_station','领航员号',ARRAY['static','sky','walkable']::TEXT[],99999,'{}'::jsonb,
 '{"script":"/zones/wonders-g63.js","zone_key":"sky_changfeng_cloudsea"}'::jsonb,'gen_sky_wonders',
 '{"size":56,"base_y":250,"deck_y":250.15}'::jsonb,'jsd','/models/jsd/sky_navigator_station.jsd','sky_navigator_builder',
 '{"origin":[168,250,432],"deck_y":250.15,"deck_half":27.2,"anchor_rule":"foot_bottom_center"}'::jsonb,
 '{"min":[140,246,404],"max":[196,278,460]}'::jsonb,'1.0.0'),
('bld_sky_halo_dome','万里星环穹顶',ARRAY['static','sky','walkable']::TEXT[],99999,'{}'::jsonb,
 '{"script":"/zones/wonders-g63.js","zone_key":"sky_changfeng_cloudsea"}'::jsonb,'gen_sky_wonders',
 '{"size":72,"base_y":300,"deck_y":300.15}'::jsonb,'jsd','/models/jsd/sky_halo_dome.jsd','sky_halo_builder',
 '{"origin":[168,300,512],"deck_y":300.15,"deck_half":35.2,"anchor_rule":"foot_bottom_center"}'::jsonb,
 '{"min":[132,296,476],"max":[204,344,548]}'::jsonb,'1.0.0'),
('bld_sky_changfeng_mountain','长风主浮空山',ARRAY['static','sky','walkable']::TEXT[],99999,'{}'::jsonb,
 '{"script":"/sky/changfeng-sky.js","zone_key":"sky_changfeng_cloudsea"}'::jsonb,'gen_sky_wonders',
 '{"main_mountain_base_y":80,"cruise_alt":360}'::jsonb,'jsd','/models/jsd/sky_changfeng_mountain.jsd','sky_changfeng_mountain_builder',
 '{"origin":[40,80,-8],"deck_y":360,"deck_half":90,"anchor_rule":"foot_bottom_center"}'::jsonb,
 '{"min":[-220,80,-268],"max":[300,420,252]}'::jsonb,'1.0.0')
ON CONFLICT (model_code) DO UPDATE SET
  name=EXCLUDED.name, categories=EXCLUDED.categories, resource_manifest=EXCLUDED.resource_manifest,
  draw_spec=EXCLUDED.draw_spec, model_format=EXCLUDED.model_format, jsd_path=EXCLUDED.jsd_path,
  builder_id=EXCLUDED.builder_id, spatial_spec=EXCLUDED.spatial_spec, bbox_spec=EXCLUDED.bbox_spec,
  model_version=EXCLUDED.model_version, updated_at=NOW();

INSERT INTO model_instances (instance_key, model_table, model_code, zone_key, pos_x, pos_y, pos_z, yaw, scale, hp, hp_max, state_json) VALUES
('sky_inst_pandora','building_models','bld_sky_pandora_mountain','sky_changfeng_cloudsea',360,140,420,0,1.0,99999,99999,'{"deck_y":140.15,"deck_half":21.4}'::jsonb),
('sky_inst_trisolaris','building_models','bld_sky_trisolaris_fleet','sky_changfeng_cloudsea',168,200,358,0,1.0,99999,99999,'{"deck_y":200.15,"deck_half":31.2}'::jsonb),
('sky_inst_navigator','building_models','bld_sky_navigator_station','sky_changfeng_cloudsea',168,250,432,0,1.0,99999,99999,'{"deck_y":250.15,"deck_half":27.2}'::jsonb),
('sky_inst_halo','building_models','bld_sky_halo_dome','sky_changfeng_cloudsea',168,300,512,0,1.0,99999,99999,'{"deck_y":300.15,"deck_half":35.2}'::jsonb),
('sky_inst_changfeng_mnt','building_models','bld_sky_changfeng_mountain','sky_changfeng_cloudsea',40,80,-8,0,1.0,99999,99999,'{"deck_y":360,"deck_half":90}'::jsonb)
ON CONFLICT (instance_key) DO UPDATE SET
  pos_x=EXCLUDED.pos_x, pos_y=EXCLUDED.pos_y, pos_z=EXCLUDED.pos_z, state_json=EXCLUDED.state_json, updated_at=NOW();
