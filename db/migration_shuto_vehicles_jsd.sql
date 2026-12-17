-- SHUTO EDENFALL 两辆跑车 .jsd 登记 vehicle_object_models（gen_city_traffic 自动生成路上实例）
INSERT INTO vehicle_object_models
(model_code,sub_type,name,durability_max,wear_rate,resource_manifest,generator_code,draw_spec,time_seed,change_formula,change_params,enabled,model_format,jsd_path,builder_id,spatial_spec,bbox_spec,model_version)
VALUES
('veh_shuto_akari_r','vehicle','SHUTO Akari R 跑车',300,0.012,'{"jsd":"models/jsd/veh_shuto_akari_r.jsd","bytes":1141220,"source":"shuto-edenfall"}','gen_city_traffic','{"kind":"car","seats":2,"radius":1.55,"target_h":1.22,"max_speed":42,"cruise_min":8.5,"cruise_max":12.0,"lane_offset":1.8,"requires_rider":false}',418,'wear_linear','{"wear_per_km":0.2}',true,'jsd','models/jsd/veh_shuto_akari_r.jsd','veh_shuto_akari_r_builder','{"up_axis":"+Y","anchor_rule":"foot_bottom_center","forward_axis":"+Z","height_m":1.22}','{"h":1.22,"l":4.7,"w":2.28,"tol_m":0.05}','1.0.0'),
('veh_shuto_kai_gt','vehicle','SHUTO Kai GT 跑车',300,0.012,'{"jsd":"models/jsd/veh_shuto_kai_gt.jsd","bytes":1126202,"source":"shuto-edenfall"}','gen_city_traffic','{"kind":"car","seats":2,"radius":1.55,"target_h":1.35,"max_speed":42,"cruise_min":8.5,"cruise_max":12.0,"lane_offset":1.8,"requires_rider":false}',419,'wear_linear','{"wear_per_km":0.2}',true,'jsd','models/jsd/veh_shuto_kai_gt.jsd','veh_shuto_kai_gt_builder','{"up_axis":"+Y","anchor_rule":"foot_bottom_center","forward_axis":"+Z","height_m":1.35}','{"h":1.35,"l":4.59,"w":2.28,"tol_m":0.05}','1.0.0')
ON CONFLICT (model_code) DO UPDATE SET
 sub_type=EXCLUDED.sub_type,name=EXCLUDED.name,durability_max=EXCLUDED.durability_max,wear_rate=EXCLUDED.wear_rate,
 resource_manifest=EXCLUDED.resource_manifest,generator_code=EXCLUDED.generator_code,draw_spec=EXCLUDED.draw_spec,
 time_seed=EXCLUDED.time_seed,change_formula=EXCLUDED.change_formula,change_params=EXCLUDED.change_params,
 enabled=true,model_format=EXCLUDED.model_format,jsd_path=EXCLUDED.jsd_path,builder_id=EXCLUDED.builder_id,
 spatial_spec=EXCLUDED.spatial_spec,bbox_spec=EXCLUDED.bbox_spec,model_version=EXCLUDED.model_version,updated_at=now();
