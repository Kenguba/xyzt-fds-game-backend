-- 动作库与模型动作多对多挂载体系（幂等可重跑）
-- 设计原则：同一套动画只入 animation_library 一次，多模型通过 model_animation_mounts 复用挂载

CREATE TABLE IF NOT EXISTS animation_library (
    anim_code      VARCHAR(64)  PRIMARY KEY,
    name           VARCHAR(64)  NOT NULL,
    clip_source    VARCHAR(255) NOT NULL,                 -- GLB / JSON 路径或 script:changfeng_mecha
    clip_name      VARCHAR(64)  NOT NULL,                 -- 剪辑名，如 Idle / Walk / Run / Attack / HitChestUAL
    duration_s     NUMERIC(8,3) NOT NULL DEFAULT 1.000,   -- 动作时长（秒）
    loop_mode      VARCHAR(16)  NOT NULL DEFAULT 'repeat',-- repeat | once
    skeleton_type  VARCHAR(32)  NOT NULL DEFAULT 'humanoid_17', -- humanoid_17 | polyfork_31 | mecha_script
    version        VARCHAR(32)  NOT NULL DEFAULT '1.0.0',
    enabled        BOOLEAN      NOT NULL DEFAULT TRUE,
    created_at     TIMESTAMPTZ  NOT NULL DEFAULT NOW(),
    updated_at     TIMESTAMPTZ  NOT NULL DEFAULT NOW(),
    CONSTRAINT animation_library_loop_chk CHECK (loop_mode IN ('repeat', 'once'))
);

CREATE TABLE IF NOT EXISTS model_animation_mounts (
    model_code       VARCHAR(64)  NOT NULL,
    state            VARCHAR(32)  NOT NULL,               -- idle|walk|run|attack|hit|death|climb|ladder|fly
    anim_code        VARCHAR(64)  NOT NULL REFERENCES animation_library(anim_code) ON DELETE CASCADE,
    priority         INT          NOT NULL DEFAULT 10,    -- 同状态多候选时按 priority DESC 取主动作
    speed_scale      NUMERIC(6,3) NOT NULL DEFAULT 1.000,
    retarget_profile VARCHAR(32)  NOT NULL DEFAULT 'auto',-- direct | polyfork_tpose_to_apose | mecha_script | auto
    enabled          BOOLEAN      NOT NULL DEFAULT TRUE,
    created_at       TIMESTAMPTZ  NOT NULL DEFAULT NOW(),
    updated_at       TIMESTAMPTZ  NOT NULL DEFAULT NOW(),
    PRIMARY KEY (model_code, state, anim_code)
);

CREATE INDEX IF NOT EXISTS idx_model_anim_mounts_lookup
    ON model_animation_mounts (model_code, state, priority DESC)
    WHERE enabled = TRUE;

CREATE INDEX IF NOT EXISTS idx_model_anim_mounts_anim
    ON model_animation_mounts (anim_code);
