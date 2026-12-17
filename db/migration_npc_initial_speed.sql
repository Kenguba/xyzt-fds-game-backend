-- Round 16: NPC 初始速度与行为模式后端差异化配置（幂等）
-- 为 living_models 中所有 sub_type='npc' 记录写入各异的 initial_mode / initial_speed / behavior_mode
-- 确保部分 NPC 慢走/巡逻、部分正常步行、部分慢跑、部分奔跑，前端从 /api/models 动态读取，不再写死

BEGIN;

UPDATE living_models
SET role_behavior = COALESCE(role_behavior, '{}'::jsonb) || jsonb_build_object(
  'initial_mode',
  CASE
    WHEN name LIKE '%跑者%' OR (abs(hashtext(model_code)) % 10) IN (0, 1) THEN 'run'
    WHEN (abs(hashtext(model_code)) % 10) IN (2, 3, 4) THEN 'jog'
    WHEN model_code = 'npc_tall_guard' OR (abs(hashtext(model_code)) % 10) = 9 THEN 'patrol'
    ELSE 'walk'
  END,
  'initial_speed',
  ROUND((
    CASE
      WHEN name LIKE '%跑者%' OR (abs(hashtext(model_code)) % 10) IN (0, 1)
        THEN GREATEST(3.6, COALESCE(run_speed, 4.8))
      WHEN (abs(hashtext(model_code)) % 10) IN (2, 3, 4)
        THEN GREATEST(2.5, (COALESCE(move_speed, 2.2) + COALESCE(run_speed, 4.4)) * 0.45)
      WHEN model_code = 'npc_tall_guard' OR (abs(hashtext(model_code)) % 10) = 9
        THEN GREATEST(1.15, COALESCE(move_speed, 1.8) * 0.78)
      ELSE GREATEST(1.35, COALESCE(move_speed, 1.9))
    END
  )::numeric, 2),
  'behavior_mode',
  CASE
    WHEN name LIKE '%跑者%' OR (abs(hashtext(model_code)) % 10) IN (0, 1) THEN 'sprint_commute'
    WHEN (abs(hashtext(model_code)) % 10) IN (2, 3, 4) THEN 'brisk_jog'
    WHEN model_code = 'npc_tall_guard' OR (abs(hashtext(model_code)) % 10) = 9 THEN 'guard_patrol'
    ELSE 'sidewalk_walk'
  END
)
WHERE sub_type = 'npc';

COMMIT;
