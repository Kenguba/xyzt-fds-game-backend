-- 反重力game 账号角色免费/付费定版与解锁表幂等迁移脚本（可重复执行，严格不破坏既有数据）
-- 规则：
--   1. character_models 与 living_models 均新增 pricing_tier ('free'/'paid'，默认 'paid') 与 price (默认 100)
--   2. 现行 6 个玩家角色（soldier/ranger/robert/yuki/sky_flyer/runner_woman）标记 free、price=0；以后新加角色默认 paid
--   3. 新建 account_character_unlocks 记录账号解锁/选定状态（按 ARCHITECTURE.md 无跨库硬外键）

BEGIN;

ALTER TABLE character_models
  ADD COLUMN IF NOT EXISTS pricing_tier TEXT NOT NULL DEFAULT 'paid'
  CHECK (pricing_tier IN ('free', 'paid'));
ALTER TABLE character_models
  ADD COLUMN IF NOT EXISTS price INT NOT NULL DEFAULT 100
  CHECK (price >= 0);

ALTER TABLE living_models
  ADD COLUMN IF NOT EXISTS pricing_tier TEXT NOT NULL DEFAULT 'paid'
  CHECK (pricing_tier IN ('free', 'paid'));
ALTER TABLE living_models
  ADD COLUMN IF NOT EXISTS price INT NOT NULL DEFAULT 100
  CHECK (price >= 0);

-- 现行 6 名玩家角色标 free（price=0），未来新增角色自动落默认 paid
UPDATE character_models
SET pricing_tier = 'free', price = 0, updated_at = NOW()
WHERE code IN ('soldier', 'ranger', 'robert', 'yuki', 'sky_flyer', 'runner_woman')
  AND (pricing_tier <> 'free' OR price <> 0);

UPDATE living_models
SET pricing_tier = 'free', price = 0, updated_at = NOW()
WHERE model_code IN ('soldier', 'ranger', 'robert', 'yuki', 'sky_flyer', 'runner_woman')
  AND (pricing_tier <> 'free' OR price <> 0);

-- 账号-角色解锁表（归 DbRole::Save，与 player_characters 同库）
CREATE TABLE IF NOT EXISTS account_character_unlocks (
  account_id     BIGINT NOT NULL,
  character_code TEXT NOT NULL CHECK (character_code ~ '^[a-z0-9_]{1,32}$'),
  unlock_source  TEXT NOT NULL DEFAULT 'purchase' CHECK (unlock_source IN ('free', 'purchase', 'grant', 'selected')),
  price_paid     INT NOT NULL DEFAULT 0 CHECK (price_paid >= 0),
  unlocked_at    TIMESTAMPTZ NOT NULL DEFAULT NOW(),
  PRIMARY KEY (account_id, character_code)
);
CREATE INDEX IF NOT EXISTS idx_account_char_unlocks_uid ON account_character_unlocks (account_id);

-- 为已有 player_characters 账号幂等补齐当前选定角色记录（若为免费角色）
INSERT INTO account_character_unlocks (account_id, character_code, unlock_source, price_paid)
SELECT pc.account_id, pc.character_code, 'free', 0
FROM player_characters pc
WHERE pc.character_code IN ('soldier', 'ranger', 'robert', 'yuki', 'sky_flyer', 'runner_woman')
ON CONFLICT (account_id, character_code) DO NOTHING;

COMMIT;
