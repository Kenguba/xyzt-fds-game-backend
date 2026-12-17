-- 现行 6 主角正本种子数据（幂等可重跑，不破坏既有 accounts / saves）
-- 数据库为唯一真相，固定 code，前端动态拉取不写死
INSERT INTO character_models (
  code, name, model_asset, script_id, script_ver, textures_json, animations_json,
  unified_model_key, height_m, scale, base_hp, move_speed, run_speed, fly_speed, jump_speed, sort_order, enabled, pricing_tier, price
) VALUES
  ('soldier',      '士兵',     'models/char_hero_soldier.glb',                       '', '', '[]'::jsonb,
   '["models/anim_combat.json","models/anim_mocap.json","models/anim_ual.json","models/anim_ual2.json","models/anim_climb.json","models/anim_ladder.json"]'::jsonb,
   'char_hero', 1.72, 1.0, 100, 3.2, 6.2, 38.0, 6.4, 1, TRUE, 'free', 0),
  ('ranger',       '武士',     'models/cand/027_polyfork_samurai-warrior-f2ebbe.glb','', '', '[]'::jsonb,
   '["models/anim_combat.json","models/anim_mocap.json","models/anim_ual.json","models/anim_ual2.json","models/anim_climb.json","models/anim_ladder.json"]'::jsonb,
   'char_ranger', 1.72, 1.0, 100, 3.4, 6.6, 38.0, 6.6, 2, TRUE, 'free', 0),
  ('robert',       '农民',     'models/cand/026_polyfork_farmer-363820.glb',         '', '', '[]'::jsonb,
   '["models/anim_combat.json","models/anim_mocap.json","models/anim_ual.json","models/anim_ual2.json","models/anim_climb.json","models/anim_ladder.json"]'::jsonb,
   'char_robert', 1.72, 1.0, 100, 3.2, 6.2, 38.0, 6.4, 3, TRUE, 'free', 0),
  ('yuki',         '僧侣',     'models/cand/024_polyfork_buddhist-monk-39f498.glb',  '', '', '[]'::jsonb,
   '["models/anim_combat.json","models/anim_mocap.json","models/anim_ual.json","models/anim_ual2.json","models/anim_climb.json","models/anim_ladder.json"]'::jsonb,
   'char_yuki', 1.68, 1.0, 100, 3.3, 6.4, 38.0, 6.5, 4, TRUE, 'free', 0),
  ('sky_flyer',    '长风机甲', 'script:changfeng_mecha',                             'changfeng-sky', '2.3.0', '[]'::jsonb,
   '["mecha:Idle","mecha:Walk","mecha:Run","mecha:Jump","mecha:Attack","mecha:Attack2","mecha:PunchR","mecha:PunchL","mecha:Kick","mecha:Block","mecha:Takeoff","mecha:Flight","mecha:Landing","mecha:Hit","mecha:Death"]'::jsonb,
   'changfeng_mecha', 2.45, 1.0, 120, 3.8, 7.2, 52.0, 7.2, 5, TRUE, 'free', 0),
  ('runner_woman', '跑者',     'models/cand/007_vinish_runner-woman.glb',            '', '', '[]'::jsonb,
   '["models/cand/007_vinish_runner-woman.glb","models/anim_combat.json","models/anim_ual2.json","models/anim_climb.json","models/anim_ladder.json"]'::jsonb,
   'char_runner_woman', 1.70, 1.0, 100, 3.6, 7.0, 38.0, 6.8, 6, TRUE, 'free', 0)
ON CONFLICT (code) DO UPDATE SET
  name=EXCLUDED.name, model_asset=EXCLUDED.model_asset, script_id=EXCLUDED.script_id,
  script_ver=EXCLUDED.script_ver, textures_json=EXCLUDED.textures_json, animations_json=EXCLUDED.animations_json,
  unified_model_key=EXCLUDED.unified_model_key, height_m=EXCLUDED.height_m, scale=EXCLUDED.scale,
  base_hp=EXCLUDED.base_hp, move_speed=EXCLUDED.move_speed, run_speed=EXCLUDED.run_speed,
  fly_speed=EXCLUDED.fly_speed, jump_speed=EXCLUDED.jump_speed, sort_order=EXCLUDED.sort_order,
  enabled=EXCLUDED.enabled, pricing_tier=EXCLUDED.pricing_tier, price=EXCLUDED.price, updated_at=NOW();

-- 已有账号默认初始化（默认长风机甲 sky_flyer、满血 100、出生点现行横滨坐标 (-20, 0, 3.4)，幂等不覆盖）
INSERT INTO player_characters (account_id, character_code, pos_x, pos_y, pos_z, heading, hp, max_hp, level, exp)
SELECT id, 'sky_flyer', -20.0, 0.0, 3.4, 1.57079632679, 100, 100, 1, 0
FROM accounts
ON CONFLICT (account_id) DO NOTHING;
