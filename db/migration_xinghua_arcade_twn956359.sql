-- TWN956359 杏花商业街第1批：区域+8款.jsd模型+24实例摆放
INSERT INTO world_regions(map_id,region_code,parent_region_id,country_code,subdivision_code,prefix,region_name,display_name,shape,center_x_mm,center_z_mm,width_mm,depth_mm,radius_mm,peak_y_mm,min_x_mm,max_x_mm,min_z_mm,max_z_mm,center_lat_udeg,center_lng_udeg,min_lat_udeg,max_lat_udeg,min_lng_udeg,max_lng_udeg,canonical_input,hash_hex,priority,params)
VALUES (0,'TWN956359',NULL,'JP','JP-14','TWN','xinghua-arcade','杏花商业街','rect',240000,480000,240000,200000,0,0,120000,360000,380000,580000,35450642,139634033,35449744,35451540,139632709,139635356,
'm0|JP-14|TWN|xinghua-arcade|rect|cx=240000,cz=480000,w=240000,d=200000|v1','8be992a56f8775e37262b9bd598f418008815f07664b4c879c8196a4787099b8',60,
'{"area_m2":48000,"style_mode":"anime_toon","style_variant":"spring_sakura","palette":{"sky":"#7ec8ff","sun":"#fff2d6","fog":"#e8f4ff","outline":"#2a2038"},"outline_focus_m":20,"hole_punch":true}'::jsonb)
ON CONFLICT (region_code) DO UPDATE SET display_name=EXCLUDED.display_name,min_x_mm=EXCLUDED.min_x_mm,max_x_mm=EXCLUDED.max_x_mm,min_z_mm=EXCLUDED.min_z_mm,max_z_mm=EXCLUDED.max_z_mm,params=EXCLUDED.params,deleted_at=NULL,updated_at=NOW();

INSERT INTO building_models(model_code,name,categories,hp_max,model_format,jsd_path,builder_id,spatial_spec,bbox_spec,model_version,draw_spec) VALUES
('bld_xh_machia_2f','杏花町家二层商铺',ARRAY['static','commercial'],'2400','jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[12,8.4,10],"anchor_rule":"center_ground","up_axis":"+Y","style_variants":["spring_sakura","twilight_neon","sunny_pastel"]}'::jsonb,'{"min":[-6,0,-5],"max":[6,8.4,5]}'::jsonb,'1.0.0','{"kind":"machia_2f","outline":true}'::jsonb),
('bld_xh_cafe_corner','转角甜品咖啡馆',ARRAY['static','commercial'],'2800','jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[14,9.2,12],"anchor_rule":"center_ground","up_axis":"+Y","style_variants":["spring_sakura","twilight_neon","sunny_pastel"]}'::jsonb,'{"min":[-7,0,-6],"max":[7,9.2,6]}'::jsonb,'1.0.0','{"kind":"cafe_corner","outline":true}'::jsonb),
('bld_xh_arcade_gallery','玻璃顶拱廊商街段',ARRAY['static','commercial'],'3200','jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[16,10,10],"anchor_rule":"center_ground","up_axis":"+Y","style_variants":["spring_sakura","twilight_neon","sunny_pastel"]}'::jsonb,'{"min":[-8,0,-5],"max":[8,10,5]}'::jsonb,'1.0.0','{"kind":"arcade_gallery","outline":true}'::jsonb),
('bld_xh_bookshop_3f','二次元书屋手办馆',ARRAY['static','commercial'],'3600','jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[12,12,11],"anchor_rule":"center_ground","up_axis":"+Y","style_variants":["spring_sakura","twilight_neon","sunny_pastel"]}'::jsonb,'{"min":[-6,0,-5.5],"max":[6,12,5.5]}'::jsonb,'1.0.0','{"kind":"bookshop_3f","outline":true}'::jsonb)
ON CONFLICT (model_code) DO UPDATE SET name=EXCLUDED.name,jsd_path=EXCLUDED.jsd_path,spatial_spec=EXCLUDED.spatial_spec,bbox_spec=EXCLUDED.bbox_spec,draw_spec=EXCLUDED.draw_spec,updated_at=NOW();

INSERT INTO vehicle_object_models(model_code,sub_type,name,durability_max,wear_rate,model_format,jsd_path,builder_id,spatial_spec,bbox_spec,model_version,draw_spec) VALUES
('prop_xh_apricot_tree','prop','盛放杏花树',400,0,'jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[5.6,6.2,5.6],"anchor_rule":"center_ground","up_axis":"+Y","style_variants":["spring_sakura","twilight_neon","sunny_pastel"]}'::jsonb,'{"min":[-2.8,0,-2.8],"max":[2.8,6.2,2.8]}'::jsonb,'1.0.0','{"kind":"apricot_tree"}'::jsonb),
('prop_xh_neon_sign','prop','二游霓虹竖招牌',300,0,'jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[1.8,4.2,0.8],"anchor_rule":"center_ground","up_axis":"+Y","style_variants":["spring_sakura","twilight_neon","sunny_pastel"]}'::jsonb,'{"min":[-0.9,0,-0.4],"max":[0.9,4.2,0.4]}'::jsonb,'1.0.0','{"kind":"neon_sign"}'::jsonb),
('prop_xh_street_lamp','prop','复古暖光街灯',300,0,'jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[1,4.8,1],"anchor_rule":"center_ground","up_axis":"+Y","style_variants":["spring_sakura","twilight_neon","sunny_pastel"]}'::jsonb,'{"min":[-0.5,0,-0.5],"max":[0.5,4.8,0.5]}'::jsonb,'1.0.0','{"kind":"street_lamp"}'::jsonb),
('prop_xh_awning_stall','prop','条纹遮阳篷小吃摊',500,0,'jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[4.4,2.9,2.8],"anchor_rule":"center_ground","up_axis":"+Y","style_variants":["spring_sakura","twilight_neon","sunny_pastel"]}'::jsonb,'{"min":[-2.2,0,-1.4],"max":[2.2,2.9,1.4]}'::jsonb,'1.0.0','{"kind":"awning_stall"}'::jsonb)
ON CONFLICT (model_code) DO UPDATE SET name=EXCLUDED.name,jsd_path=EXCLUDED.jsd_path,spatial_spec=EXCLUDED.spatial_spec,bbox_spec=EXCLUDED.bbox_spec,draw_spec=EXCLUDED.draw_spec,updated_at=NOW();

WITH r AS (SELECT id FROM world_regions WHERE region_code='TWN956359' AND deleted_at IS NULL LIMIT 1)
INSERT INTO scene_model_placements(placement_key,map_id,region_id,model_table,model_code,style_variant,season_override,pos_x_mm,pos_y_mm,pos_z_mm,yaw_mdeg,scale_permille,params_json)
SELECT v.k,0,r.id,CASE WHEN v.c LIKE 'bld_%' THEN 'building_models' ELSE 'vehicle_object_models' END,v.c,'spring_sakura','spring',v.x,0,v.z,v.y,1000,'{}'::jsonb FROM r,(VALUES
('xh_b01','bld_xh_cafe_corner',214000,458000,0),('xh_b02','bld_xh_machia_2f',232000,458000,0),
('xh_b03','bld_xh_arcade_gallery',250000,458000,0),('xh_b04','bld_xh_bookshop_3f',268000,458000,0),
('xh_b05','bld_xh_machia_2f',214000,502000,180000),('xh_b06','bld_xh_arcade_gallery',232000,502000,180000),
('xh_b07','bld_xh_bookshop_3f',250000,502000,180000),('xh_b08','bld_xh_cafe_corner',268000,502000,180000),
('xh_t01','prop_xh_apricot_tree',206000,470000,0),('xh_t02','prop_xh_apricot_tree',224000,470000,45000),
('xh_t03','prop_xh_apricot_tree',242000,470000,90000),('xh_t04','prop_xh_apricot_tree',260000,470000,135000),
('xh_t05','prop_xh_apricot_tree',206000,490000,180000),('xh_t06','prop_xh_apricot_tree',224000,490000,225000),
('xh_t07','prop_xh_apricot_tree',242000,490000,270000),('xh_t08','prop_xh_apricot_tree',260000,490000,315000),
('xh_s01','prop_xh_neon_sign',221000,466000,0),('xh_s02','prop_xh_neon_sign',258000,466000,0),
('xh_s03','prop_xh_neon_sign',221000,494000,180000),('xh_s04','prop_xh_neon_sign',258000,494000,180000),
('xh_l01','prop_xh_street_lamp',216000,474000,0),('xh_l02','prop_xh_street_lamp',240000,474000,0),
('xh_l03','prop_xh_street_lamp',264000,474000,0),('xh_p01','prop_xh_awning_stall',240000,486000,180000)
) AS v(k,c,x,z,y)
ON CONFLICT (placement_key) DO UPDATE SET region_id=EXCLUDED.region_id,model_code=EXCLUDED.model_code,style_variant=EXCLUDED.style_variant,pos_x_mm=EXCLUDED.pos_x_mm,pos_z_mm=EXCLUDED.pos_z_mm,yaw_mdeg=EXCLUDED.yaw_mdeg,deleted_at=NULL,updated_at=NOW();
