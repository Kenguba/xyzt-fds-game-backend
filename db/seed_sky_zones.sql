-- 天空区域脚本映射种子（幂等）：划定城市上方 4800m x 4800m x [80m,1280m] 独立天空区域
-- 中心 (40m, 320m, -8m) 与地面城市中心 (40m, 0m, -8m) 严格对齐；主山山底离地 80m（80000mm）
-- 后端仅下发脚本映射与加载/卸载滞回条件，不将程序化风景转成模型模板
INSERT INTO script_zones (
 id, map_id, zone_key, zone_type,
 min_x_mm, max_x_mm, min_y_mm, max_y_mm, min_z_mm, max_z_mm,
 center_x_mm, center_y_mm, center_z_mm, altitude_layer,
 script_id, script_ver, entry_url, css_url, entry_export, sha256,
 load_dist_mm, unload_dist_mm, load_min_y_mm, unload_min_y_mm, priority, params
) VALUES (
 1, 0, 'sky_changfeng_cloudsea', 'sky',
 -2360000, 2440000, 80000, 1280000, -2408000, 2392000,
 40000, 320000, -8000, 1,
 'changfeng-sky-world', '2.3.0', '/sky/changfeng-sky.js', '/sky/changfeng-sky.css', 'mountSkyZone', '2755d318c8e95414ba1dbf06ac1b7b1b7be1c9533229e33c02e4404514ad0be2',
 3200000, 3800000, 0, -1000000, 100,
 '{"main_mountain_base_y_mm":80000,"sky_y_offset_mm":420000,"cloud_base_y_mm":110000,"cloud_top_y_mm":420000,"cloud_renderer":"webgl2_3d_volumetric_and_webgpu_1to1","golden_tower_offset_mm":[1120000,340000,-720000],"cruise_alt_mm":360000,"hero_spawn_ground_mm":[40000,0,120000],"hero_presets":["changfeng_white","qingya_jade","xuantie_dark"]}'::jsonb
)
ON CONFLICT (id) DO UPDATE SET
 zone_key=EXCLUDED.zone_key, zone_type=EXCLUDED.zone_type,
 min_x_mm=EXCLUDED.min_x_mm, max_x_mm=EXCLUDED.max_x_mm,
 min_y_mm=EXCLUDED.min_y_mm, max_y_mm=EXCLUDED.max_y_mm,
 min_z_mm=EXCLUDED.min_z_mm, max_z_mm=EXCLUDED.max_z_mm,
 center_x_mm=EXCLUDED.center_x_mm, center_y_mm=EXCLUDED.center_y_mm, center_z_mm=EXCLUDED.center_z_mm,
 altitude_layer=EXCLUDED.altitude_layer,
 script_id=EXCLUDED.script_id, script_ver=EXCLUDED.script_ver,
 entry_url=EXCLUDED.entry_url, css_url=EXCLUDED.css_url, entry_export=EXCLUDED.entry_export, sha256=EXCLUDED.sha256,
 load_dist_mm=EXCLUDED.load_dist_mm, unload_dist_mm=EXCLUDED.unload_dist_mm,
 load_min_y_mm=EXCLUDED.load_min_y_mm, unload_min_y_mm=EXCLUDED.unload_min_y_mm,
 priority=EXCLUDED.priority, params=EXCLUDED.params, deleted_at=NULL;
