-- 动作库与模型动作多对多挂载体系（幂等可重跑，Round 9 升级：28 动作 + GLB/JSD 严格分轨 + 道具/手骨武器字段）
-- 设计原则：
-- 1. 同一套动画只入 animation_library 一次，多模型通过 model_animation_mounts 复用挂载
-- 2. GLB 带骨架模型仅挂 skeletal_glb；.jsd / JS代码模型无骨架仅挂 code_jsd，通过联合外键 (anim_code, mount_type) 从数据库层杜绝混挂

CREATE TABLE IF NOT EXISTS animation_library (
    anim_code      VARCHAR(64)  PRIMARY KEY,
    name           VARCHAR(64)  NOT NULL,
    mount_type     VARCHAR(24)  NOT NULL DEFAULT 'skeletal_glb', -- skeletal_glb | code_jsd
    clip_source    VARCHAR(255) NOT NULL,                        -- GLB / JSON 路径、procedural:* 或 script:changfeng_mecha
    clip_name      VARCHAR(64)  NOT NULL,                        -- 剪辑名，如 Idle / Walk / SprintUAL / Bow
    duration_s     NUMERIC(8,3) NOT NULL DEFAULT 1.000,
    loop_mode      VARCHAR(16)  NOT NULL DEFAULT 'repeat',       -- repeat | once
    skeleton_type  VARCHAR(32)  NOT NULL DEFAULT 'humanoid_17',  -- humanoid_17 | polyfork_31 | mecha_script | quadruped
    prop_code      VARCHAR(32)  NOT NULL DEFAULT '',             -- 第三方演示道具：climb/ladder/ride/sit/swim/meditate/pickup/push/door/shoot
    weapon_prop    VARCHAR(32)  NOT NULL DEFAULT '',             -- 手持武器道具：gun | bow | sword | ''
    weapon_bone    VARCHAR(32)  NOT NULL DEFAULT '',             -- 挂点手骨：Hand_R | Hand_L | ''
    version        VARCHAR(32)  NOT NULL DEFAULT '1.0.0',
    enabled        BOOLEAN      NOT NULL DEFAULT TRUE,
    created_at     TIMESTAMPTZ  NOT NULL DEFAULT NOW(),
    updated_at     TIMESTAMPTZ  NOT NULL DEFAULT NOW(),
    CONSTRAINT animation_library_loop_chk CHECK (loop_mode IN ('repeat', 'once')),
    CONSTRAINT animation_library_mount_type_chk CHECK (mount_type IN ('skeletal_glb', 'code_jsd')),
    CONSTRAINT animation_library_code_type_uq UNIQUE (anim_code, mount_type)
);

-- 兼容已建旧表幂等补列
ALTER TABLE animation_library ADD COLUMN IF NOT EXISTS mount_type  VARCHAR(24) NOT NULL DEFAULT 'skeletal_glb';
ALTER TABLE animation_library ADD COLUMN IF NOT EXISTS prop_code   VARCHAR(32) NOT NULL DEFAULT '';
ALTER TABLE animation_library ADD COLUMN IF NOT EXISTS weapon_prop VARCHAR(32) NOT NULL DEFAULT '';
ALTER TABLE animation_library ADD COLUMN IF NOT EXISTS weapon_bone VARCHAR(32) NOT NULL DEFAULT '';

CREATE TABLE IF NOT EXISTS model_animation_mounts (
    model_code       VARCHAR(64)  NOT NULL,
    state            VARCHAR(32)  NOT NULL,               -- 28 标准态之一
    anim_code        VARCHAR(64)  NOT NULL,
    mount_type       VARCHAR(24)  NOT NULL DEFAULT 'skeletal_glb', -- 必须与 animation_library.mount_type 一致，严禁混挂
    priority         INT          NOT NULL DEFAULT 10,
    speed_scale      NUMERIC(6,3) NOT NULL DEFAULT 1.000,
    retarget_profile VARCHAR(32)  NOT NULL DEFAULT 'auto',-- direct | polyfork_tpose_to_apose | mecha_script | auto
    weapon_override  VARCHAR(32)  NOT NULL DEFAULT '',    -- 按角色覆盖手持武器：如 soldier->gun, ranger->bow
    enabled          BOOLEAN      NOT NULL DEFAULT TRUE,
    created_at       TIMESTAMPTZ  NOT NULL DEFAULT NOW(),
    updated_at       TIMESTAMPTZ  NOT NULL DEFAULT NOW(),
    PRIMARY KEY (model_code, state, anim_code),
    CONSTRAINT model_anim_mounts_type_chk CHECK (mount_type IN ('skeletal_glb', 'code_jsd')),
    CONSTRAINT model_anim_mounts_anim_type_fk
        FOREIGN KEY (anim_code, mount_type) REFERENCES animation_library (anim_code, mount_type) ON DELETE CASCADE
);

ALTER TABLE model_animation_mounts ADD COLUMN IF NOT EXISTS mount_type      VARCHAR(24) NOT NULL DEFAULT 'skeletal_glb';
ALTER TABLE model_animation_mounts ADD COLUMN IF NOT EXISTS weapon_override VARCHAR(32) NOT NULL DEFAULT '';

CREATE INDEX IF NOT EXISTS idx_model_anim_mounts_lookup
    ON model_animation_mounts (model_code, state, priority DESC)
    WHERE enabled = TRUE;

CREATE INDEX IF NOT EXISTS idx_model_anim_mounts_anim
    ON model_animation_mounts (anim_code);
