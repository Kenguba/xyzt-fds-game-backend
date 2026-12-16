-- 动作库正本与 6 名正规玩家全套 9 态动作挂载种子（幂等可重跑）
-- 原则：动画只入库一次，多模型通过 model_animation_mounts 复用

INSERT INTO animation_library (
  anim_code, name, clip_source, clip_name, duration_s, loop_mode, skeleton_type, version, enabled
) VALUES
  -- 共享人形基础与战斗/攀爬/飞行动作库（humanoid_17 源骨架，支持向 polyfork_31 实时重定向）
  ('anim_idle',         '待机',   'models/char_hero_soldier.glb',           'Idle',            2.400, 'repeat', 'humanoid_17', '1.0.0', TRUE),
  ('anim_walk',         '走',     'models/char_hero_soldier.glb',           'Walk',            1.000, 'repeat', 'humanoid_17', '1.0.0', TRUE),
  ('anim_run',          '跑',     'models/char_hero_soldier.glb',           'Run',             0.720, 'repeat', 'humanoid_17', '1.0.0', TRUE),
  ('anim_attack_sword', '挥剑',   'models/anim_ual.json',                   'Attack',          0.833, 'once',   'humanoid_17', '1.0.0', TRUE),
  ('anim_hit',          '受击',   'models/anim_ual2.json',                  'HitChestUAL',     0.567, 'once',   'humanoid_17', '1.0.0', TRUE),
  ('anim_death',        '死亡',   'models/anim_ual2.json',                  'DeathUAL',        1.300, 'once',   'humanoid_17', '1.0.0', TRUE),
  ('anim_climb',        '攀爬',   'models/anim_ladder.json',                'ClimbUpUAL',         1.100, 'once',   'humanoid_17', '1.0.0', TRUE),
  ('anim_ladder',       '爬梯',   'models/anim_ladder.json',                'LadderClimbCMU',  1.200, 'repeat', 'humanoid_17', '1.0.0', TRUE),
  ('anim_fly',          '飞行',   'procedural:humanoid_fly',                'Fly',             1.600, 'repeat', 'humanoid_17', '1.0.0', TRUE),
  -- 跑者（候选7）自带 3 支原生剪辑统一入动作库登记
  ('anim_runner_idle',  '跑者待机', 'models/cand/007_vinish_runner-woman.glb', 'Idle',         2.400, 'repeat', 'humanoid_17', '1.0.0', TRUE),
  ('anim_runner_walk',  '跑者走',   'models/cand/007_vinish_runner-woman.glb', 'Walk',         1.000, 'repeat', 'humanoid_17', '1.0.0', TRUE),
  ('anim_runner_run',   '跑者跑',   'models/cand/007_vinish_runner-woman.glb', 'Run',          0.700, 'repeat', 'humanoid_17', '1.0.0', TRUE),
  -- 长风机甲程序化引擎动作统一入动作库登记
  ('anim_mecha_idle',   '机甲待机', 'script:changfeng_mecha', 'mecha:Idle',    2.000, 'repeat', 'mecha_script', '2.3.0', TRUE),
  ('anim_mecha_walk',   '机甲走',   'script:changfeng_mecha', 'mecha:Walk',    1.000, 'repeat', 'mecha_script', '2.3.0', TRUE),
  ('anim_mecha_run',    '机甲跑',   'script:changfeng_mecha', 'mecha:Run',     0.720, 'repeat', 'mecha_script', '2.3.0', TRUE),
  ('anim_mecha_attack', '机甲斩击', 'script:changfeng_mecha', 'mecha:Attack',  0.800, 'once',   'mecha_script', '2.3.0', TRUE),
  ('anim_mecha_hit',    '机甲受击', 'script:changfeng_mecha', 'mecha:Hit',     0.500, 'once',   'mecha_script', '2.3.0', TRUE),
  ('anim_mecha_death',  '机甲倒地', 'script:changfeng_mecha', 'mecha:Death',   1.200, 'once',   'mecha_script', '2.3.0', TRUE),
  ('anim_mecha_climb',  '机甲跃升', 'script:changfeng_mecha', 'mecha:Jump',    0.900, 'once',   'mecha_script', '2.3.0', TRUE),
  ('anim_mecha_ladder', '机甲起飞', 'script:changfeng_mecha', 'mecha:Takeoff', 0.900, 'once',   'mecha_script', '2.3.0', TRUE),
  ('anim_mecha_fly',    '机甲飞行', 'script:changfeng_mecha', 'mecha:Flight',  1.600, 'repeat', 'mecha_script', '2.3.0', TRUE)
ON CONFLICT (anim_code) DO UPDATE SET
  name=EXCLUDED.name, clip_source=EXCLUDED.clip_source, clip_name=EXCLUDED.clip_name,
  duration_s=EXCLUDED.duration_s, loop_mode=EXCLUDED.loop_mode, skeleton_type=EXCLUDED.skeleton_type,
  version=EXCLUDED.version, enabled=EXCLUDED.enabled, updated_at=NOW();

-- 6 名正规玩家多对多动作挂载（全员覆盖 idle/walk/run/attack/hit/death/climb/ladder/fly 9 态）
INSERT INTO model_animation_mounts (model_code, state, anim_code, priority, speed_scale, retarget_profile, enabled) VALUES
  -- 1. soldier 士兵（humanoid_17 直绑）
  ('soldier', 'idle',   'anim_idle',         10, 1.000, 'direct', TRUE),
  ('soldier', 'walk',   'anim_walk',         10, 1.000, 'direct', TRUE),
  ('soldier', 'run',    'anim_run',          10, 1.000, 'direct', TRUE),
  ('soldier', 'attack', 'anim_attack_sword', 10, 1.000, 'direct', TRUE),
  ('soldier', 'hit',    'anim_hit',          10, 1.000, 'direct', TRUE),
  ('soldier', 'death',  'anim_death',        10, 1.000, 'direct', TRUE),
  ('soldier', 'climb',  'anim_climb',        10, 1.000, 'direct', TRUE),
  ('soldier', 'ladder', 'anim_ladder',       10, 1.000, 'direct', TRUE),
  ('soldier', 'fly',    'anim_fly',          10, 1.000, 'direct', TRUE),
  -- 2. ranger 武士（候选27，polyfork_31 T-pose -> A-pose 实时重定向）
  ('ranger',  'idle',   'anim_idle',         10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('ranger',  'walk',   'anim_walk',         10, 1.040, 'polyfork_tpose_to_apose', TRUE),
  ('ranger',  'run',    'anim_run',          10, 1.060, 'polyfork_tpose_to_apose', TRUE),
  ('ranger',  'attack', 'anim_attack_sword', 10, 1.080, 'polyfork_tpose_to_apose', TRUE),
  ('ranger',  'hit',    'anim_hit',          10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('ranger',  'death',  'anim_death',        10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('ranger',  'climb',  'anim_climb',        10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('ranger',  'ladder', 'anim_ladder',       10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('ranger',  'fly',    'anim_fly',          10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  -- 3. robert 农民（候选26，polyfork_31 T-pose -> A-pose 实时重定向）
  ('robert',  'idle',   'anim_idle',         10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('robert',  'walk',   'anim_walk',         10, 0.980, 'polyfork_tpose_to_apose', TRUE),
  ('robert',  'run',    'anim_run',          10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('robert',  'attack', 'anim_attack_sword', 10, 0.960, 'polyfork_tpose_to_apose', TRUE),
  ('robert',  'hit',    'anim_hit',          10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('robert',  'death',  'anim_death',        10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('robert',  'climb',  'anim_climb',        10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('robert',  'ladder', 'anim_ladder',       10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('robert',  'fly',    'anim_fly',          10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  -- 4. yuki 僧侣（候选24，polyfork_31 T-pose -> A-pose 实时重定向）
  ('yuki',    'idle',   'anim_idle',         10, 0.960, 'polyfork_tpose_to_apose', TRUE),
  ('yuki',    'walk',   'anim_walk',         10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('yuki',    'run',    'anim_run',          10, 1.020, 'polyfork_tpose_to_apose', TRUE),
  ('yuki',    'attack', 'anim_attack_sword', 10, 1.040, 'polyfork_tpose_to_apose', TRUE),
  ('yuki',    'hit',    'anim_hit',          10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('yuki',    'death',  'anim_death',        10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('yuki',    'climb',  'anim_climb',        10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('yuki',    'ladder', 'anim_ladder',       10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  ('yuki',    'fly',    'anim_fly',          10, 1.000, 'polyfork_tpose_to_apose', TRUE),
  -- 5. sky_flyer 长风机甲（程序化机甲动作）
  ('sky_flyer', 'idle',   'anim_mecha_idle',   10, 1.000, 'mecha_script', TRUE),
  ('sky_flyer', 'walk',   'anim_mecha_walk',   10, 1.000, 'mecha_script', TRUE),
  ('sky_flyer', 'run',    'anim_mecha_run',    10, 1.000, 'mecha_script', TRUE),
  ('sky_flyer', 'attack', 'anim_mecha_attack', 10, 1.000, 'mecha_script', TRUE),
  ('sky_flyer', 'hit',    'anim_mecha_hit',    10, 1.000, 'mecha_script', TRUE),
  ('sky_flyer', 'death',  'anim_mecha_death',  10, 1.000, 'mecha_script', TRUE),
  ('sky_flyer', 'climb',  'anim_mecha_climb',  10, 1.000, 'mecha_script', TRUE),
  ('sky_flyer', 'ladder', 'anim_mecha_ladder', 10, 1.000, 'mecha_script', TRUE),
  ('sky_flyer', 'fly',    'anim_mecha_fly',    10, 1.000, 'mecha_script', TRUE),
  -- 6. runner_woman 跑者（候选7，自带 Idle/Walk/Run + 共享 humanoid_17 战斗/攀爬/飞行）
  ('runner_woman', 'idle',   'anim_runner_idle',  20, 1.000, 'direct', TRUE),
  ('runner_woman', 'walk',   'anim_runner_walk',  20, 1.000, 'direct', TRUE),
  ('runner_woman', 'run',    'anim_runner_run',   20, 1.000, 'direct', TRUE),
  ('runner_woman', 'attack', 'anim_attack_sword', 10, 1.050, 'direct', TRUE),
  ('runner_woman', 'hit',    'anim_hit',          10, 1.000, 'direct', TRUE),
  ('runner_woman', 'death',  'anim_death',        10, 1.000, 'direct', TRUE),
  ('runner_woman', 'climb',  'anim_climb',        10, 1.000, 'direct', TRUE),
  ('runner_woman', 'ladder', 'anim_ladder',       10, 1.000, 'direct', TRUE),
  ('runner_woman', 'fly',    'anim_fly',          10, 1.000, 'direct', TRUE)
ON CONFLICT (model_code, state, anim_code) DO UPDATE SET
  priority=EXCLUDED.priority, speed_scale=EXCLUDED.speed_scale,
  retarget_profile=EXCLUDED.retarget_profile, enabled=EXCLUDED.enabled, updated_at=NOW();
