-- 反重力game .jsd 程序化模型与 GLB 同表统一登记迁移（幂等可重跑）
-- 后端只存 builder_id + 参数 JSON + 空间定义/包围盒/版本，绝不存可执行 JS 代码串
DO $$
DECLARE
  tbl TEXT;
BEGIN
  FOREACH tbl IN ARRAY ARRAY['living_models', 'building_models', 'vehicle_object_models'] LOOP
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS model_format TEXT NOT NULL DEFAULT ''glb''', tbl);
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS jsd_path TEXT NOT NULL DEFAULT ''''', tbl);
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS builder_id TEXT NOT NULL DEFAULT ''''', tbl);
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS spatial_spec JSONB NOT NULL DEFAULT ''{}''::jsonb', tbl);
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS bbox_spec JSONB NOT NULL DEFAULT ''{}''::jsonb', tbl);
    EXECUTE format('ALTER TABLE %I ADD COLUMN IF NOT EXISTS model_version TEXT NOT NULL DEFAULT ''1.0.0''', tbl);
  END LOOP;
END $$;
