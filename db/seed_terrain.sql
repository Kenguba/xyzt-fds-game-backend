-- 地形与水域参数区种子（map_id=0，formula_ver=1，全程整数毫米；幂等 upsert 可重复执行）
-- 陆地三阶起伏（西郊丘移至城外西郊避免遮挡西区住宅/中城台地/港湾低地）+ 四处水域（均满足 water_surface_mm - water_bed_mm >= 2000）
INSERT INTO terrain_zones(id,zone_type,min_x_mm,max_x_mm,min_z_mm,max_z_mm,
  base_y_mm,peak_y_mm,blend_mm,water_surface_mm,water_bed_mm,priority,params) VALUES
(1,'hill',   -700000,-540000,-335000, 335000, 4000,18000,24000,NULL,NULL,10,'{"name":"west_hill"}'),
(2,'terrace',-210000, 133000,-370000, 370000, 2000, 6000,16000,NULL,NULL,20,'{"name":"midtown_terrace"}'),
(3,'lowland', 133000, 520000,-370000, 370000,    0, 1500,12000,NULL,NULL,15,'{"name":"harbor_lowland"}'),
(4,'river',   133000, 155000,-370000, 370000,-3500,-3500, 2000,   0,-3500,80,'{"name":"canal_river"}'),
(5,'harbor',  176000, 476000,-254000,  86000,-6000,-6000, 4000,   0,-6000,90,'{"name":"yokohama_harbor"}'),
(6,'pool',   -209000,-183000, -90500, -77500,-2200,-2200,    0, 300,-2200,95,'{"name":"stadium_pool"}'),
(7,'lake',   -105000, -79000,  84000, 104000,-2200,-2200, 1500,   0,-2200,85,'{"name":"landscape_lake"}')
ON CONFLICT(id) DO UPDATE SET
  map_id=0,formula_ver=1,zone_type=EXCLUDED.zone_type,
  min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,
  base_y_mm=EXCLUDED.base_y_mm,peak_y_mm=EXCLUDED.peak_y_mm,blend_mm=EXCLUDED.blend_mm,
  water_surface_mm=EXCLUDED.water_surface_mm,water_bed_mm=EXCLUDED.water_bed_mm,
  priority=EXCLUDED.priority,params=EXCLUDED.params,deleted_at=NULL;
