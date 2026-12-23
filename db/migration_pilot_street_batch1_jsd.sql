-- 游戏1222 694栋第1批试点街(16栋商住/商业盒楼换.jsd)幂等可回滚迁移脚本
-- 仅改 buildings.model_code，100%保留原锚点/朝向/aabb/碰撞盒；由贵方执行入库与回滚。
BEGIN;

-- 1. 幂等登记试点街4款真模型.jsd至building_models
INSERT INTO building_models(model_code,name,categories,hp_max,model_format,jsd_path,builder_id,spatial_spec,bbox_spec,model_version,draw_spec) VALUES
('bld_xh_machia_2f','杏花町家二层商铺',ARRAY['static','commercial']::TEXT[],2400,'jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[12,8.4,10],"anchor_rule":"center_ground","up_axis":"+Y"}'::jsonb,'{"min":[-6,0,-5],"max":[6,8.4,5]}'::jsonb,'1.0.0','{"kind":"machia_2f","outline":true}'::jsonb),
('bld_xh_cafe_corner','转角甜品咖啡馆',ARRAY['static','commercial']::TEXT[],2800,'jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[14,9.2,12],"anchor_rule":"center_ground","up_axis":"+Y"}'::jsonb,'{"min":[-7,0,-6],"max":[7,9.2,6]}'::jsonb,'1.0.0','{"kind":"cafe_corner","outline":true}'::jsonb),
('bld_xh_arcade_gallery','玻璃顶拱廊商街段',ARRAY['static','commercial']::TEXT[],3200,'jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[16,10,10],"anchor_rule":"center_ground","up_axis":"+Y"}'::jsonb,'{"min":[-8,0,-5],"max":[8,10,5]}'::jsonb,'1.0.0','{"kind":"arcade_gallery","outline":true}'::jsonb),
('bld_xh_bookshop_3f','二次元书屋手办馆',ARRAY['static','commercial']::TEXT[],3600,'jsd','/models/jsd/xinghua_arcade_kit.jsd','xinghua_arcade_kit','{"origin":[0,0,0],"size_m":[12,12,11],"anchor_rule":"center_ground","up_axis":"+Y"}'::jsonb,'{"min":[-6,0,-5.5],"max":[6,12,5.5]}'::jsonb,'1.0.0','{"kind":"bookshop_3f","outline":true}'::jsonb)
ON CONFLICT(model_code) DO UPDATE SET jsd_path=EXCLUDED.jsd_path,builder_id=EXCLUDED.builder_id,model_format=EXCLUDED.model_format,spatial_spec=EXCLUDED.spatial_spec,bbox_spec=EXCLUDED.bbox_spec,draw_spec=EXCLUDED.draw_spec,updated_at=NOW();

-- 2. 幂等备份表(重复执行不覆盖首次快照)
CREATE TABLE IF NOT EXISTS buildings_pilot_street_b1_backup(
  building_id BIGINT PRIMARY KEY,
  old_model_code TEXT NOT NULL,
  old_template_id INT NOT NULL,
  new_model_code TEXT NOT NULL,
  backed_up_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

-- 3. 选出生点主街周边16栋(12-20栋)商住/商业盒楼，先备份后原位换模
WITH candidates AS (
  SELECT id AS building_id, model_code AS old_model_code, template_id AS old_template_id,
    ROW_NUMBER() OVER(ORDER BY ((anchor_x_mm+18000)::BIGINT*(anchor_x_mm+18000)::BIGINT+(anchor_z_mm::BIGINT*anchor_z_mm::BIGINT)) ASC, id ASC) AS rn
  FROM buildings
  WHERE map_id=0 AND deleted_at IS NULL AND model_code IN ('bld_mixed_shophouse','bld_commercial_shop','bld_commercial_mall')
  LIMIT 16
),
mapped AS (
  SELECT building_id, old_model_code, old_template_id,
    CASE (rn-1)%4 WHEN 0 THEN 'bld_xh_machia_2f' WHEN 1 THEN 'bld_xh_cafe_corner' WHEN 2 THEN 'bld_xh_arcade_gallery' ELSE 'bld_xh_bookshop_3f' END AS new_model_code
  FROM candidates
),
ins_bak AS (
  INSERT INTO buildings_pilot_street_b1_backup(building_id,old_model_code,old_template_id,new_model_code)
  SELECT building_id,old_model_code,old_template_id,new_model_code FROM mapped
  ON CONFLICT(building_id) DO NOTHING RETURNING building_id
)
UPDATE buildings b
SET model_code=bak.new_model_code, updated_at=NOW()
FROM buildings_pilot_street_b1_backup bak
WHERE b.id=bak.building_id AND b.deleted_at IS NULL AND b.model_code IS DISTINCT FROM bak.new_model_code;

COMMIT;

-- 一键回滚SQL(取消注释执行即可100%恢复原model_code):
-- BEGIN;
-- UPDATE buildings b SET model_code=bak.old_model_code, updated_at=NOW() FROM buildings_pilot_street_b1_backup bak WHERE b.id=bak.building_id AND b.deleted_at IS NULL;
-- DROP TABLE IF EXISTS buildings_pilot_street_b1_backup;
-- COMMIT;
