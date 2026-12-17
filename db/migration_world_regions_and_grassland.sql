-- Round 20 (game草地): 世界地图层级+ISO国家省份+9位SHA-256区域登记+5.6倍大草地(.jsd)+模型选型入库+拆楼稀疏快照
-- 全程幂等可重跑，严格保护既有 694 栋建筑、55 条道路、天空区与用户数据
ALTER TABLE player_characters DROP CONSTRAINT IF EXISTS player_characters_account_id_fkey;
ALTER TABLE buildings ADD COLUMN IF NOT EXISTS model_code TEXT NOT NULL DEFAULT '';
ALTER TABLE buildings ADD COLUMN IF NOT EXISTS region_id INTEGER NOT NULL DEFAULT 0;
CREATE INDEX IF NOT EXISTS idx_buildings_region ON buildings (map_id, region_id) WHERE deleted_at IS NULL;
ALTER TABLE model_instances ADD COLUMN IF NOT EXISTS region_id INTEGER NOT NULL DEFAULT 0;
CREATE INDEX IF NOT EXISTS idx_model_instances_region ON model_instances(region_id, model_code);
ALTER TABLE terrain_zones DROP CONSTRAINT IF EXISTS terrain_zones_zone_type_check;
ALTER TABLE terrain_zones ADD CONSTRAINT terrain_zones_zone_type_check CHECK(zone_type IN ('land','hill','terrace','lowland','river','sea','harbor','pool','lake','breakwater','camp','grassland'));
ALTER TABLE terrain_zones ADD COLUMN IF NOT EXISTS surface_mode TEXT NOT NULL DEFAULT 'solid';
ALTER TABLE terrain_zones ADD COLUMN IF NOT EXISTS recipe_ver SMALLINT NOT NULL DEFAULT 1;
ALTER TABLE terrain_zones ADD COLUMN IF NOT EXISTS layout_seed INTEGER NOT NULL DEFAULT 0;
ALTER TABLE terrain_zones ADD COLUMN IF NOT EXISTS surface_flags INTEGER NOT NULL DEFAULT 0;
ALTER TABLE terrain_zones ADD COLUMN IF NOT EXISTS splat_asset_id BIGINT;
ALTER TABLE terrain_zones ADD COLUMN IF NOT EXISTS region_id INTEGER NOT NULL DEFAULT 0;
ALTER TABLE model_events DROP CONSTRAINT IF EXISTS model_events_event_type_check;
ALTER TABLE model_events ADD CONSTRAINT model_events_event_type_check CHECK (event_type IN ('damage','destroy','collapse','blast_fly','blast_hit','attack','repair','revert','reset'));
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS tick BIGINT NOT NULL DEFAULT 0;
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS actor_uid BIGINT NOT NULL DEFAULT 0;
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS building_id BIGINT NOT NULL DEFAULT 0;
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS model_code TEXT NOT NULL DEFAULT '';
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS tool_code TEXT NOT NULL DEFAULT '';
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS hit_x_mm BIGINT NOT NULL DEFAULT 0;
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS hit_y_mm BIGINT NOT NULL DEFAULT 0;
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS hit_z_mm BIGINT NOT NULL DEFAULT 0;
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS pre_rev BIGINT NOT NULL DEFAULT 0;
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS post_rev BIGINT NOT NULL DEFAULT 0;
ALTER TABLE model_events ADD COLUMN IF NOT EXISTS reverts_event_id BIGINT NOT NULL DEFAULT 0;
CREATE INDEX IF NOT EXISTS idx_model_events_tick_brin ON model_events USING BRIN (tick);
ALTER TABLE model_ledger ADD COLUMN IF NOT EXISTS tick BIGINT NOT NULL DEFAULT 0;
ALTER TABLE model_ledger ADD COLUMN IF NOT EXISTS building_id BIGINT NOT NULL DEFAULT 0;

-- 1. 登记 m0 现实地理锚点（横滨港未来21：35.454954°N, 139.631386°E，1 unit = 1m，北向=-Z）
INSERT INTO world_geo_anchors(map_id,anchor_name,country_code,subdivision_code,origin_lat_udeg,origin_lng_udeg,meters_per_unit,north_sign)
VALUES (0,'Yokohama Minato Mirai 21','JP','JP-14',35454954,139631386,1.0,-1)
ON CONFLICT (map_id) DO UPDATE SET anchor_name=EXCLUDED.anchor_name,origin_lat_udeg=EXCLUDED.origin_lat_udeg,origin_lng_udeg=EXCLUDED.origin_lng_udeg,north_sign=EXCLUDED.north_sign,updated_at=NOW();

-- 2. 登记 JP-14 首批 7 个冻结哈希编号区域
INSERT INTO world_regions(map_id,region_code,parent_region_id,country_code,subdivision_code,prefix,region_name,display_name,shape,center_x_mm,center_z_mm,width_mm,depth_mm,radius_mm,peak_y_mm,min_x_mm,max_x_mm,min_z_mm,max_z_mm,center_lat_udeg,center_lng_udeg,min_lat_udeg,max_lat_udeg,min_lng_udeg,max_lng_udeg,canonical_input,hash_hex,priority,params) VALUES (0,'CTY068027',NULL,'JP','JP-14','CTY','yokohama','横滨城区','rect',-25000,-8000,923000,675000,0,0,-486500,436500,-345500,329500,35455026,139631110,35451994,35458058,139626021,139636200,'m0|JP-14|CTY|yokohama|rect|cx=-25000,cz=-8000,w=923000,d=675000,rmax=571000|v1','2b6688a3647bd491babaec8db153aecbb032271eb0be46cee6669a253670b8d2',50,'{"area_m2":623025,"buildings_ref":694}'::jsonb) ON CONFLICT (region_code) DO UPDATE SET display_name=EXCLUDED.display_name,parent_region_id=EXCLUDED.parent_region_id,min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,center_lat_udeg=EXCLUDED.center_lat_udeg,center_lng_udeg=EXCLUDED.center_lng_udeg,priority=EXCLUDED.priority,params=EXCLUDED.params,updated_at=NOW();
INSERT INTO world_regions(map_id,region_code,parent_region_id,country_code,subdivision_code,prefix,region_name,display_name,shape,center_x_mm,center_z_mm,width_mm,depth_mm,radius_mm,peak_y_mm,min_x_mm,max_x_mm,min_z_mm,max_z_mm,center_lat_udeg,center_lng_udeg,min_lat_udeg,max_lat_udeg,min_lng_udeg,max_lng_udeg,canonical_input,hash_hex,priority,params) VALUES (0,'GRS076179',NULL,'JP','JP-14','GRS','grassland-north','北郊大草地','circle',-80000,-470000,2100000,2100000,1050000,0,-1130000,970000,-1520000,580000,35459176,139630504,35449744,35468608,139618924,139642083,'m0|JP-14|GRS|grassland-north|circle|cx=-80000,cz=-470000,r=1050000,d=2100000|v1','d9e545a36c53c6f590991cb36b7a0d409d786058a3e25f17cccc8cd00a19bab6',10,'{"area_m2":3463606,"city_ratio":5.56,"hole_punch":true,"style_variant":"camp_lush"}'::jsonb) ON CONFLICT (region_code) DO UPDATE SET display_name=EXCLUDED.display_name,parent_region_id=EXCLUDED.parent_region_id,min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,center_lat_udeg=EXCLUDED.center_lat_udeg,center_lng_udeg=EXCLUDED.center_lng_udeg,priority=EXCLUDED.priority,params=EXCLUDED.params,updated_at=NOW();
INSERT INTO world_regions(map_id,region_code,parent_region_id,country_code,subdivision_code,prefix,region_name,display_name,shape,center_x_mm,center_z_mm,width_mm,depth_mm,radius_mm,peak_y_mm,min_x_mm,max_x_mm,min_z_mm,max_z_mm,center_lat_udeg,center_lng_udeg,min_lat_udeg,max_lat_udeg,min_lng_udeg,max_lng_udeg,canonical_input,hash_hex,priority,params) VALUES (0,'HIL255734',(SELECT id FROM world_regions WHERE region_code='GRS076179'),'JP','JP-14','HIL','grassland-north.hill','北郊翠岭','circle',-80000,-470000,150000,150000,75000,26000,-155000,-5000,-545000,-395000,35459176,139630504,35458502,35459850,139629677,139631331,'m0|JP-14|HIL|grassland-north.hill|circle|cx=-80000,cz=-470000,r=75000,peak=26000|v1','55350a3ad636ae66b4b3a815a730c5c7fd1ec93b5134aae597670064dc6549c5',30,'{"area_m2":17671,"seed":20261218,"tree_count":64,"rock_count":36}'::jsonb) ON CONFLICT (region_code) DO UPDATE SET display_name=EXCLUDED.display_name,parent_region_id=EXCLUDED.parent_region_id,min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,center_lat_udeg=EXCLUDED.center_lat_udeg,center_lng_udeg=EXCLUDED.center_lng_udeg,priority=EXCLUDED.priority,params=EXCLUDED.params,updated_at=NOW();
INSERT INTO world_regions(map_id,region_code,parent_region_id,country_code,subdivision_code,prefix,region_name,display_name,shape,center_x_mm,center_z_mm,width_mm,depth_mm,radius_mm,peak_y_mm,min_x_mm,max_x_mm,min_z_mm,max_z_mm,center_lat_udeg,center_lng_udeg,min_lat_udeg,max_lat_udeg,min_lng_udeg,max_lng_udeg,canonical_input,hash_hex,priority,params) VALUES (0,'HAR553490',NULL,'JP','JP-14','HAR','harbor','横滨港湾','rect',326000,-84000,300000,340000,0,0,176000,476000,-254000,86000,35455709,139634981,35454181,35457236,139633327,139636635,'m0|JP-14|HAR|harbor|rect|cx=326000,cz=-84000,w=300000,d=340000|v1','914affffad121dd8eef35f25bd5f95a28a072dd0a937d02321b676fe6a0666ad',90,'{"area_m2":102000,"water":true}'::jsonb) ON CONFLICT (region_code) DO UPDATE SET display_name=EXCLUDED.display_name,parent_region_id=EXCLUDED.parent_region_id,min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,center_lat_udeg=EXCLUDED.center_lat_udeg,center_lng_udeg=EXCLUDED.center_lng_udeg,priority=EXCLUDED.priority,params=EXCLUDED.params,updated_at=NOW();
INSERT INTO world_regions(map_id,region_code,parent_region_id,country_code,subdivision_code,prefix,region_name,display_name,shape,center_x_mm,center_z_mm,width_mm,depth_mm,radius_mm,peak_y_mm,min_x_mm,max_x_mm,min_z_mm,max_z_mm,center_lat_udeg,center_lng_udeg,min_lat_udeg,max_lat_udeg,min_lng_udeg,max_lng_udeg,canonical_input,hash_hex,priority,params) VALUES (0,'HIL317468',NULL,'JP','JP-14','HIL','west-hill','西郊丘陵','rect',-620000,0,160000,670000,0,18000,-700000,-540000,-335000,335000,35454954,139624553,35451945,35457963,139623671,139625435,'m0|JP-14|HIL|west-hill|rect|cx=-620000,cz=0,w=160000,d=670000,peak=18000|v1','a4b1a9b412dcee84cb0d1d39a15e4a5d79fa2ddfa83dc919a84df6f9d2dfbe69',20,'{"area_m2":107200}'::jsonb) ON CONFLICT (region_code) DO UPDATE SET display_name=EXCLUDED.display_name,parent_region_id=EXCLUDED.parent_region_id,min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,center_lat_udeg=EXCLUDED.center_lat_udeg,center_lng_udeg=EXCLUDED.center_lng_udeg,priority=EXCLUDED.priority,params=EXCLUDED.params,updated_at=NOW();
INSERT INTO world_regions(map_id,region_code,parent_region_id,country_code,subdivision_code,prefix,region_name,display_name,shape,center_x_mm,center_z_mm,width_mm,depth_mm,radius_mm,peak_y_mm,min_x_mm,max_x_mm,min_z_mm,max_z_mm,center_lat_udeg,center_lng_udeg,min_lat_udeg,max_lat_udeg,min_lng_udeg,max_lng_udeg,canonical_input,hash_hex,priority,params) VALUES (0,'SKY238959',NULL,'JP','JP-14','SKY','sky','长风浮空天域','rect',168000,260000,640000,640000,0,420000,-152000,488000,-60000,580000,35452618,139633239,35449744,35455493,139629710,139636768,'m0|JP-14|SKY|sky|rect|cx=168000,cz=260000,w=640000,d=640000,alt=80000..420000|v1','fca927e8c5affc0d77a85290565b3dc90b603192244d6d2858b335c10f9a8ea8',95,'{"area_m2":409600,"altitude_m":[80,420]}'::jsonb) ON CONFLICT (region_code) DO UPDATE SET display_name=EXCLUDED.display_name,parent_region_id=EXCLUDED.parent_region_id,min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,center_lat_udeg=EXCLUDED.center_lat_udeg,center_lng_udeg=EXCLUDED.center_lng_udeg,priority=EXCLUDED.priority,params=EXCLUDED.params,updated_at=NOW();
INSERT INTO world_regions(map_id,region_code,parent_region_id,country_code,subdivision_code,prefix,region_name,display_name,shape,center_x_mm,center_z_mm,width_mm,depth_mm,radius_mm,peak_y_mm,min_x_mm,max_x_mm,min_z_mm,max_z_mm,center_lat_udeg,center_lng_udeg,min_lat_udeg,max_lat_udeg,min_lng_udeg,max_lng_udeg,canonical_input,hash_hex,priority,params) VALUES (0,'SUB027202',NULL,'JP','JP-14','SUB','north-suburb','北郊过渡带','rect',-80000,-420000,600000,220000,0,0,-380000,220000,-530000,-310000,35458727,139630504,35457739,35459715,139627195,139633812,'m0|JP-14|SUB|north-suburb|rect|cx=-80000,cz=-420000,w=600000,d=220000|v1','d423f6f26f423a6c6700bf7150f183a7ef181ea389855ac28148ab775a760113',25,'{"area_m2":132000}'::jsonb) ON CONFLICT (region_code) DO UPDATE SET display_name=EXCLUDED.display_name,parent_region_id=EXCLUDED.parent_region_id,min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,center_lat_udeg=EXCLUDED.center_lat_udeg,center_lng_udeg=EXCLUDED.center_lng_udeg,priority=EXCLUDED.priority,params=EXCLUDED.params,updated_at=NOW();

-- 3. 登记 5.6 倍大草地地形区（id=9，r=1050m，面积 346万㎡，自动挖孔避让城区/55条道路/水域/建筑地基）
INSERT INTO terrain_zones(id,map_id,formula_ver,zone_type,min_x_mm,max_x_mm,min_z_mm,max_z_mm,base_y_mm,peak_y_mm,blend_mm,water_surface_mm,water_bed_mm,priority,params,surface_mode,recipe_ver,layout_seed,surface_flags,region_id)
VALUES (9,0,1,'grassland',-1130000,970000,-1520000,580000,0,0,24000,NULL,NULL,5,
 '{"name":"grassland_north_macro","center_m":[-80,0,-470],"radius_m":1050,"area_m2":3463606,"city_ratio":5.56,"hole_punch":true,"style_variant":"camp_lush","chunk_size_m":128}'::jsonb,
 'rgb_splat_v1',1,20261218,7,(SELECT id FROM world_regions WHERE region_code='GRS076179'))
ON CONFLICT (id) DO UPDATE SET zone_type=EXCLUDED.zone_type,min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,params=EXCLUDED.params,surface_mode=EXCLUDED.surface_mode,recipe_ver=EXCLUDED.recipe_ver,layout_seed=EXCLUDED.layout_seed,surface_flags=EXCLUDED.surface_flags,region_id=EXCLUDED.region_id,deleted_at=NULL;

-- 4. 登记北郊大草地 .jsd 代码模型（vehicle_object_models，含未定型 4 套风格变体）
INSERT INTO vehicle_object_models(model_code,sub_type,name,durability_max,wear_rate,model_format,jsd_path,builder_id,spatial_spec,bbox_spec,model_version,draw_spec) VALUES
('terrain_grassland_north','prop','北郊大草地(5.6倍城市RGB分层)',1000000,0,'jsd','/models/jsd/grass_macro_north.jsd','grass_macro_north_builder',
 '{"origin":[-80,0,-470],"radius_m":1050,"area_m2":3463606,"city_ratio":5.56,"anchor_rule":"center_ground","up_axis":"+Y","style_variants":["camp_lush","meadow_wild","stone_trail","autumn_gold"]}'::jsonb,
 '{"min":[-1130,-2,-1520],"max":[970,26,580]}'::jsonb,'1.0.0',
 '{"channels":{"R":"stone_road","G":"grass_meadow","B":"crevice_grass","base":"compacted_earth"},"grass_cap_mobile":1200,"grass_cap_desktop":2400}'::jsonb)
ON CONFLICT (model_code) DO UPDATE SET name=EXCLUDED.name,jsd_path=EXCLUDED.jsd_path,builder_id=EXCLUDED.builder_id,spatial_spec=EXCLUDED.spatial_spec,bbox_spec=EXCLUDED.bbox_spec,draw_spec=EXCLUDED.draw_spec,updated_at=NOW();

-- 5. 按 XYZ 坐标与优先级自动回填既有建筑/实例/地形的整数 region_id（实例表零冗余地名路径）
UPDATE buildings b SET region_id = COALESCE((
  SELECT r.id FROM world_regions r WHERE r.map_id=b.map_id AND r.deleted_at IS NULL AND r.prefix <> 'SKY'
    AND ((r.shape='rect' AND b.anchor_x_mm BETWEEN r.min_x_mm AND r.max_x_mm AND b.anchor_z_mm BETWEEN r.min_z_mm AND r.max_z_mm)
      OR (r.shape='circle' AND ((b.anchor_x_mm - r.center_x_mm)::double precision * (b.anchor_x_mm - r.center_x_mm)::double precision + (b.anchor_z_mm - r.center_z_mm)::double precision * (b.anchor_z_mm - r.center_z_mm)::double precision) <= (r.radius_mm::double precision * r.radius_mm::double precision)))
  ORDER BY r.priority DESC, r.id ASC LIMIT 1), 0) WHERE b.deleted_at IS NULL;
UPDATE model_instances m SET region_id = COALESCE((
  SELECT r.id FROM world_regions r WHERE r.map_id=0 AND r.deleted_at IS NULL AND r.prefix <> 'SKY'
    AND ((r.shape='rect' AND (m.pos_x*1000) BETWEEN r.min_x_mm AND r.max_x_mm AND (m.pos_z*1000) BETWEEN r.min_z_mm AND r.max_z_mm)
      OR (r.shape='circle' AND ((m.pos_x*1000 - r.center_x_mm)*(m.pos_x*1000 - r.center_x_mm) + (m.pos_z*1000 - r.center_z_mm)*(m.pos_z*1000 - r.center_z_mm)) <= (r.radius_mm::double precision * r.radius_mm::double precision)))
  ORDER BY r.priority DESC, r.id ASC LIMIT 1), 0);
UPDATE terrain_zones tz SET region_id = COALESCE((SELECT id FROM world_regions WHERE region_code='HIL255734'), 0) WHERE tz.id=8;
UPDATE terrain_zones tz SET region_id = COALESCE((SELECT id FROM world_regions WHERE region_code='HAR553490'), 0) WHERE tz.id=5;
UPDATE terrain_zones tz SET region_id = COALESCE((SELECT id FROM world_regions WHERE region_code='HIL317468'), 0) WHERE tz.id=1;
UPDATE terrain_zones tz SET region_id = COALESCE((SELECT id FROM world_regions WHERE region_code='CTY068027'), 0) WHERE tz.id IN (2,3,4,6,7);

-- 6. 首批可游玩场景摆放落库（横滨城北缘 -> 北郊大草地 GRS076179，前端全量读库渲染）
INSERT INTO scene_model_placements(placement_key,map_id,region_id,model_table,model_code,style_variant,pos_x_mm,pos_y_mm,pos_z_mm,yaw_mdeg,scale_permille,params_json) VALUES
('scene_grass_macro_main',0,(SELECT id FROM world_regions WHERE region_code='GRS076179'),'vehicle_object_models','terrain_grassland_north','camp_lush',-80000,0,-470000,0,1000,'{"role":"macro_ground","camp_plaza":[-80,0,-378]}'::jsonb),
('scene_north_edge_pine_01',0,(SELECT id FROM world_regions WHERE region_code='GRS076179'),'living_models','plant_tree_pine_hill','camp_lush',-68000,0,-362000,45000,1150,'{"role":"north_edge_landmark"}'::jsonb),
('scene_north_edge_oak_01',0,(SELECT id FROM world_regions WHERE region_code='GRS076179'),'living_models','plant_tree_oak_hill','camp_lush',-94000,0,-368000,135000,1200,'{"role":"north_edge_landmark"}'::jsonb),
('scene_north_edge_rock_01',0,(SELECT id FROM world_regions WHERE region_code='GRS076179'),'vehicle_object_models','prop_rock_granite_hill','camp_lush',-74000,0,-384000,90000,1250,'{"role":"camp_entry_rock"}'::jsonb),
('scene_north_edge_pine_02',0,(SELECT id FROM world_regions WHERE region_code='HIL255734'),'living_models','plant_tree_pine_hill','camp_lush',-80000,25600,-470000,210000,1300,'{"role":"hill_summit_tree"}'::jsonb)
ON CONFLICT (placement_key) DO UPDATE SET region_id=EXCLUDED.region_id,style_variant=EXCLUDED.style_variant,pos_x_mm=EXCLUDED.pos_x_mm,pos_y_mm=EXCLUDED.pos_y_mm,pos_z_mm=EXCLUDED.pos_z_mm,params_json=EXCLUDED.params_json,deleted_at=NULL,updated_at=NOW();
