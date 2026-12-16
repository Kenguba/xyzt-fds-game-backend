-- 反重力game 统一模型体系建表迁移脚本（幂等可重跑，严格不破坏既有表与用户数据）
-- 覆盖：生物模型(living_models)、建筑模型(building_models)、载具物体模型(vehicle_object_models)、
--       后端生成器(model_generators)、幂等生成事件(generation_events)、多对多区域实例(model_instances)、
--       破坏/轰飞/碰撞事件日志(model_events)、追加只增账本(model_ledger)。

CREATE TABLE IF NOT EXISTS living_models (
  model_code TEXT PRIMARY KEY CHECK (model_code ~ '^[a-z0-9_]{1,64}$'),
  sub_type TEXT NOT NULL CHECK (sub_type IN (
    'player','npc','hostile_zombie_fast','hostile_zombie_slow','hostile_zombie_ability','animal','plant'
  )),
  name TEXT NOT NULL CHECK (octet_length(name) BETWEEN 1 AND 64),
  height_m REAL NOT NULL DEFAULT 1.72 CHECK (height_m > 0.05 AND height_m < 100.0),
  weight_kg REAL NOT NULL DEFAULT 68.0 CHECK (weight_kg > 0.01 AND weight_kg < 500000.0),
  body_type TEXT NOT NULL DEFAULT 'standard',
  hp_max INT NOT NULL DEFAULT 100 CHECK (hp_max BETWEEN 1 AND 1000000),
  life_state TEXT NOT NULL DEFAULT 'alive' CHECK (life_state IN ('alive','injured','dead','dormant')),
  move_speed REAL NOT NULL DEFAULT 3.2 CHECK (move_speed >= 0),
  run_speed REAL NOT NULL DEFAULT 6.2 CHECK (run_speed >= 0),
  fly_speed REAL NOT NULL DEFAULT 0.0 CHECK (fly_speed >= 0),
  jump_speed REAL NOT NULL DEFAULT 6.4 CHECK (jump_speed >= 0),
  attack INT NOT NULL DEFAULT 12 CHECK (attack >= 0),
  defense INT NOT NULL DEFAULT 6 CHECK (defense >= 0),
  base_level INT NOT NULL DEFAULT 1 CHECK (base_level >= 1),
  exp_reward BIGINT NOT NULL DEFAULT 0 CHECK (exp_reward >= 0),
  role_behavior JSONB NOT NULL DEFAULT '{}'::jsonb,
  resource_manifest JSONB NOT NULL DEFAULT '{}'::jsonb,
  generator_code TEXT NOT NULL DEFAULT '',
  draw_spec JSONB NOT NULL DEFAULT '{}'::jsonb,
  time_seed BIGINT NOT NULL DEFAULT 0,
  change_formula TEXT NOT NULL DEFAULT 'none',
  change_params JSONB NOT NULL DEFAULT '{}'::jsonb,
  enabled BOOLEAN NOT NULL DEFAULT TRUE,
  updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS idx_living_models_subtype ON living_models(sub_type) WHERE enabled = TRUE;

CREATE TABLE IF NOT EXISTS building_models (
  model_code TEXT PRIMARY KEY CHECK (model_code ~ '^[a-z0-9_]{1,64}$'),
  name TEXT NOT NULL CHECK (octet_length(name) BETWEEN 1 AND 64),
  categories TEXT[] NOT NULL DEFAULT ARRAY['static']::TEXT[],
  hp_max INT NOT NULL DEFAULT 500 CHECK (hp_max BETWEEN 1 AND 10000000),
  collapse_stages JSONB NOT NULL DEFAULT '{}'::jsonb,
  resource_manifest JSONB NOT NULL DEFAULT '{}'::jsonb,
  generator_code TEXT NOT NULL DEFAULT '',
  draw_spec JSONB NOT NULL DEFAULT '{}'::jsonb,
  time_seed BIGINT NOT NULL DEFAULT 0,
  change_formula TEXT NOT NULL DEFAULT 'none',
  change_params JSONB NOT NULL DEFAULT '{}'::jsonb,
  enabled BOOLEAN NOT NULL DEFAULT TRUE,
  updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS vehicle_object_models (
  model_code TEXT PRIMARY KEY CHECK (model_code ~ '^[a-z0-9_]{1,64}$'),
  sub_type TEXT NOT NULL CHECK (sub_type IN ('vehicle','prop','consumable','equipment')),
  name TEXT NOT NULL CHECK (octet_length(name) BETWEEN 1 AND 64),
  durability_max INT NOT NULL DEFAULT 100 CHECK (durability_max BETWEEN 1 AND 1000000),
  wear_rate REAL NOT NULL DEFAULT 0.0 CHECK (wear_rate >= 0.0),
  resource_manifest JSONB NOT NULL DEFAULT '{}'::jsonb,
  generator_code TEXT NOT NULL DEFAULT '',
  draw_spec JSONB NOT NULL DEFAULT '{}'::jsonb,
  time_seed BIGINT NOT NULL DEFAULT 0,
  change_formula TEXT NOT NULL DEFAULT 'none',
  change_params JSONB NOT NULL DEFAULT '{}'::jsonb,
  enabled BOOLEAN NOT NULL DEFAULT TRUE,
  updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS model_generators (
  generator_code TEXT PRIMARY KEY CHECK (generator_code ~ '^[a-z0-9_]{1,64}$'),
  target_table TEXT NOT NULL CHECK (target_table IN ('living_models','building_models','vehicle_object_models')),
  model_code TEXT NOT NULL CHECK (model_code ~ '^[a-z0-9_]{1,64}$'),
  zone_key TEXT NOT NULL DEFAULT 'yokohama_core',
  trigger_mode TEXT NOT NULL DEFAULT 'zone_enter' CHECK (trigger_mode IN ('schedule','zone_enter','wave','manual')),
  interval_sec INT NOT NULL DEFAULT 60 CHECK (interval_sec >= 0),
  max_active INT NOT NULL DEFAULT 12 CHECK (max_active BETWEEN 1 AND 500),
  spawn_formula TEXT NOT NULL DEFAULT 'fixed_count',
  formula_params JSONB NOT NULL DEFAULT '{}'::jsonb,
  enabled BOOLEAN NOT NULL DEFAULT TRUE,
  updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS generation_events (
  id BIGSERIAL PRIMARY KEY,
  event_key TEXT NOT NULL UNIQUE CHECK (octet_length(event_key) BETWEEN 1 AND 128),
  generator_code TEXT NOT NULL REFERENCES model_generators(generator_code),
  zone_key TEXT NOT NULL,
  spawned_count INT NOT NULL DEFAULT 0 CHECK (spawned_count >= 0),
  instance_ids JSONB NOT NULL DEFAULT '[]'::jsonb,
  created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS model_instances (
  id BIGSERIAL PRIMARY KEY,
  instance_key TEXT NOT NULL UNIQUE CHECK (octet_length(instance_key) BETWEEN 1 AND 128),
  model_table TEXT NOT NULL CHECK (model_table IN ('living_models','building_models','vehicle_object_models')),
  model_code TEXT NOT NULL CHECK (model_code ~ '^[a-z0-9_]{1,64}$'),
  zone_key TEXT NOT NULL DEFAULT 'yokohama_core',
  owner_uid BIGINT NOT NULL DEFAULT 0,
  pos_x DOUBLE PRECISION NOT NULL DEFAULT 0.0,
  pos_y DOUBLE PRECISION NOT NULL DEFAULT 0.0,
  pos_z DOUBLE PRECISION NOT NULL DEFAULT 0.0,
  yaw DOUBLE PRECISION NOT NULL DEFAULT 0.0,
  scale REAL NOT NULL DEFAULT 1.0 CHECK (scale > 0.05 AND scale < 50.0),
  hp INT NOT NULL DEFAULT 100 CHECK (hp >= 0),
  hp_max INT NOT NULL DEFAULT 100 CHECK (hp_max > 0),
  life_state TEXT NOT NULL DEFAULT 'alive' CHECK (life_state IN ('alive','injured','dead','dormant')),
  collapse_stage TEXT NOT NULL DEFAULT 'intact' CHECK (collapse_stage IN ('intact','cracked','partial','ruins')),
  wear_pct REAL NOT NULL DEFAULT 0.0 CHECK (wear_pct >= 0.0 AND wear_pct <= 100.0),
  time_seed BIGINT NOT NULL DEFAULT 0,
  attachments_json JSONB NOT NULL DEFAULT '[]'::jsonb,
  state_json JSONB NOT NULL DEFAULT '{}'::jsonb,
  rev BIGINT NOT NULL DEFAULT 1,
  updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS idx_model_instances_zone ON model_instances(zone_key, model_code);
CREATE INDEX IF NOT EXISTS idx_model_instances_owner ON model_instances(owner_uid, model_code);

CREATE TABLE IF NOT EXISTS model_events (
  id BIGSERIAL PRIMARY KEY,
  event_key TEXT NOT NULL UNIQUE CHECK (octet_length(event_key) BETWEEN 1 AND 128),
  event_type TEXT NOT NULL CHECK (event_type IN ('damage','destroy','collapse','blast_fly','blast_hit','attack','repair')),
  actor_instance_id BIGINT NOT NULL DEFAULT 0,
  target_instance_id BIGINT NOT NULL DEFAULT 0,
  source_zone_key TEXT NOT NULL DEFAULT '',
  landing_zone_key TEXT NOT NULL DEFAULT '',
  damage INT NOT NULL DEFAULT 0,
  pre_state_json JSONB NOT NULL DEFAULT '{}'::jsonb,
  post_state_json JSONB NOT NULL DEFAULT '{}'::jsonb,
  trajectory_json JSONB NOT NULL DEFAULT '{}'::jsonb,
  created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS idx_model_events_target ON model_events(target_instance_id, created_at DESC);

CREATE TABLE IF NOT EXISTS model_ledger (
  id BIGSERIAL PRIMARY KEY,
  ledger_key TEXT NOT NULL UNIQUE CHECK (octet_length(ledger_key) BETWEEN 1 AND 128),
  account_id BIGINT NOT NULL DEFAULT 0,
  instance_id BIGINT NOT NULL DEFAULT 0,
  model_code TEXT NOT NULL DEFAULT '',
  delta BIGINT NOT NULL,
  balance_after BIGINT NOT NULL DEFAULT 0,
  source_ref TEXT NOT NULL DEFAULT '',
  dest_ref TEXT NOT NULL DEFAULT '',
  reason TEXT NOT NULL DEFAULT '',
  event_ref TEXT NOT NULL DEFAULT '',
  created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS idx_model_ledger_account ON model_ledger(account_id, created_at DESC);
