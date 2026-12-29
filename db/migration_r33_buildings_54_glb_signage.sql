-- R33 Stage 3: 18-Archetype 3-Tier LOD GLB Signage Registry (idempotent, game1224 only)
CREATE TABLE IF NOT EXISTS building_signage_18 (
  proto_id TEXT PRIMARY KEY,
  category TEXT NOT NULL,
  sign_text TEXT NOT NULL,
  glb_dir TEXT NOT NULL DEFAULT '/models/glb/buildings/',
  manifest_ref TEXT NOT NULL DEFAULT '/models/glb/buildings/manifest_54_glb.json',
  updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
INSERT INTO building_signage_18 (proto_id, category, sign_text) VALUES
  ('res_01_danchi_5f','residential','阳光团地5号楼'),('res_02_house_2f','residential','翠竹别院'),
  ('res_03_mansion_8f','residential','海景华庭'),('res_04_tower_13f','residential','云栖公馆'),
  ('res_05_apt_2f','residential','晴岚公寓'),('res_06_suburb_2f','residential','林溪小筑'),
  ('shop_01_corner_cafe','shop','街角咖啡'),('shop_02_shophouse_4f','shop','老街商行'),
  ('shop_03_ramen_bistro','shop','一碗拉面'),('shop_04_bookstore_3f','shop','知行书局'),
  ('shop_05_convenience_2f','shop','24时便利'),('shop_06_mall_4f','shop','海港百货'),
  ('office_01_tower_15f','office','星港中心'),('office_02_urban_6f','office','城建大厦'),
  ('office_03_tech_8f','office','科创智谷'),('office_04_creative_4f','office','灵感工坊'),
  ('office_05_plaza_12f','office','环球广场'),('office_06_hq_10f','office','航运总部')
ON CONFLICT (proto_id) DO UPDATE SET category=EXCLUDED.category, sign_text=EXCLUDED.sign_text, updated_at=NOW();
