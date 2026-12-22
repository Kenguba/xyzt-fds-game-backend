-- xyzt-fds-game-backend 数据库结构（PostgreSQL）— 规范正本
-- 选型与分工见 文档/DATABASE.md；本文件由服务器启动时自动应用（全部幂等，可重复执行）。
-- 迁移/换机流程见 文档/MIGRATION.md。

-- 旧世界物体快照表（迁移源，只读）：一行 = 一个物体的 XYZt（与 core/Object.h 的数据合同一一对应）
-- 注意：自协议稿 v1.1 起世界快照已迁入自有 ChunkStore（data/chunks/），本表只作迁移源与回滚退路；
-- 「发生过什么」在动作账本 data/ledger/YYYY-MM-DD.seg，两者分工不混。退役见 文档/MIGRATION.md §七，
-- 迁移完成并过观察期前禁止 DROP TABLE。
CREATE TABLE IF NOT EXISTS world_objects (
    id          BIGINT PRIMARY KEY,            -- 服务器分配的编号
    type        TEXT NOT NULL,                 -- tree / house / rock / sakura / player ...
    x           DOUBLE PRECISION NOT NULL,
    y           DOUBLE PRECISION NOT NULL,
    z           DOUBLE PRECISION NOT NULL,
    rot         DOUBLE PRECISION NOT NULL DEFAULT 0,    -- 朝向（度）
    scale       DOUBLE PRECISION NOT NULL DEFAULT 1,    -- 大小
    state       TEXT NOT NULL DEFAULT 'normal',         -- normal / withered / selected ...
    t           DOUBLE PRECISION NOT NULL DEFAULT 0,    -- 最后修改的服务器时间
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now()
);

-- 账号（模块 2 账号系统，2026-12-10 ken 定，行业案例口径）：一人一个账号、一人一份数据。
-- id 即身份序列号 uid：注册时生成、唯一、永久不变；所有数据（存档、账本、审计）绑 uid 不绑昵称，
-- 改昵称、改密码、换登录方式都不影响它（同微信号／QQ 号／游戏 UID 的逻辑）。
-- 关系：saves.account_id 硬外键 → accounts.id（只作完整性约束；注销一律逻辑删除，不靠级联物理删）；
--       economic_audit_log.account_id 逻辑关联 accounts.id，故意不加外键（审计是铁证，账号注销账也不能没）；
--       third_party_bindings.uid 硬外键 → accounts.id（见下表）。
-- 存量说明：旧结构登录列名 name 已改名为 account；本脚本幂等只建新装结构，
-- 存量库改名与补列走迁移流程（文档/MIGRATION.md），不在本脚本里做破坏性 ALTER。
-- 通用与迁移口径（2026-12-10 ken 定：字段设计要通用、迁移简单、不许设复杂）：
-- 两表只用最通用的类型与约束（整数、文本、时间戳、主键、唯一、外键），不引入 PG 独有花活；
-- 迁移时整表导出导入即可搬走，uid 原样保留、不重编，third_party_bindings 随 accounts 一起迁。
-- PG 特有写法仅三处，均有通用等价：BIGSERIAL＝自增整数主键（通用写法 BIGINT 主键＋序列／自增）；
-- TIMESTAMPTZ＝带时区时间戳（通用写法 TIMESTAMP 存 UTC）；DEFAULT now()＝默认当前时间（通用写法 CURRENT_TIMESTAMP）。
CREATE TABLE IF NOT EXISTS accounts (
    id            BIGSERIAL PRIMARY KEY,             -- 身份序列号 uid，注册生成、永久不变、所有数据绑它
    account       TEXT NOT NULL UNIQUE,              -- 登录账号，唯一（由旧 name 列改名而来）
    nickname      TEXT NOT NULL DEFAULT '',          -- 昵称，可改，游戏内显示这个
    sex           SMALLINT NOT NULL DEFAULT 0 CHECK (sex IN (0, 1, 2)), -- 性别：0 保密/未选择，1 男，2 女（行业通行编码，ISO 5218 同口径）
    pass_hash     TEXT NOT NULL DEFAULT '',          -- 只存加盐哈希，永不存明文
    real_name     TEXT,                              -- 真实名字，预留可空（实名认证时填）
    phone         TEXT,                              -- 手机号，预留可空；绑定后唯一，加唯一索引须用部分索引 WHERE phone IS NOT NULL
    id_card_hash  TEXT,                              -- 身份证，预留可空；只存哈希、脱敏显示，永不存完整号码明文
    created_at    TIMESTAMPTZ NOT NULL DEFAULT now(), -- 注册时间
    last_login_at TIMESTAMPTZ,                       -- 最后登录时间，可空（从未登录）
    status        SMALLINT NOT NULL DEFAULT 0,       -- 账号状态：0 正常，1 封禁，2 注销冷静期，3 已注销（逻辑删除墓碑）
    is_admin      SMALLINT NOT NULL DEFAULT 0,       -- 管理员：0 否，1 是
    delete_requested_at TIMESTAMPTZ,                  -- 申请注销时间；7 天冷静期内登录可取消
    deleted_at    TIMESTAMPTZ                        -- 满 7 天逻辑注销时间；行与 uid 永久保留，不物理删除
);
-- 存量库补列（新装已由上表带上，重复执行无副作用）
ALTER TABLE accounts ADD COLUMN IF NOT EXISTS is_admin SMALLINT NOT NULL DEFAULT 0;
ALTER TABLE accounts ADD COLUMN IF NOT EXISTS delete_requested_at TIMESTAMPTZ;
ALTER TABLE accounts ADD COLUMN IF NOT EXISTS deleted_at TIMESTAMPTZ;
ALTER TABLE accounts ADD COLUMN IF NOT EXISTS is_guest SMALLINT NOT NULL DEFAULT 0;
ALTER TABLE accounts ADD COLUMN IF NOT EXISTS guest_device_hash TEXT;
ALTER TABLE accounts ADD COLUMN IF NOT EXISTS guest_ip_device_hash TEXT;
CREATE UNIQUE INDEX IF NOT EXISTS uq_accounts_guest_device ON accounts (guest_device_hash) WHERE guest_device_hash IS NOT NULL;
CREATE INDEX IF NOT EXISTS idx_accounts_guest_ip_device ON accounts (guest_ip_device_hash) WHERE guest_ip_device_hash IS NOT NULL;

-- 登录会话：令牌明文只发客户端，库里只存其 SHA256（token_hash）；过期即失效，封禁/登出/注销只写 deleted_at 逻辑删除。
CREATE TABLE IF NOT EXISTS sessions (
    token_hash TEXT PRIMARY KEY,                     -- SHA256(令牌) 的 hex
    uid        BIGINT NOT NULL REFERENCES accounts(id) ON DELETE RESTRICT,
    created_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    expires_at TIMESTAMPTZ NOT NULL,
    deleted_at TIMESTAMPTZ
);
ALTER TABLE sessions ADD COLUMN IF NOT EXISTS deleted_at TIMESTAMPTZ;
DROP INDEX IF EXISTS idx_sessions_uid; -- 永不物理删行，只索引活跃会话/冷静期账号
CREATE INDEX IF NOT EXISTS idx_sessions_uid_active ON sessions (uid) WHERE deleted_at IS NULL;
CREATE INDEX IF NOT EXISTS idx_sessions_expires ON sessions (expires_at) WHERE deleted_at IS NULL; -- 过期会话惰性逻辑删除清理
CREATE INDEX IF NOT EXISTS idx_accounts_deleting ON accounts (delete_requested_at) WHERE status = 2;

-- 第三方登录绑定（QQ／微信／苹果／谷歌）：一人可绑多家，故独立成表（一对多塞不进 accounts 一行）。
-- 登录流程：第三方确认身份并返回其用户编号（微信 openid／unionid 等）→ 查本表 (provider, provider_user_id)
-- → 得 uid 即以该 uid 登录；查不到则新建 accounts 账号并加一条绑定。
-- 以后加新登录方式只往本表加行、加 provider 取值，accounts 与全部业务数据不动。
-- 唯一性只约束未删除行（部分唯一索引）：注销满期后同一第三方号可绑新账号，故主键用代理 id。
CREATE TABLE IF NOT EXISTS third_party_bindings (
    id               BIGSERIAL PRIMARY KEY,      -- 代理主键
    uid              BIGINT NOT NULL REFERENCES accounts(id) ON DELETE RESTRICT, -- 同库硬外键（禁级联物理删）
    provider         TEXT NOT NULL,              -- qq / wechat / apple / google
    provider_user_id TEXT NOT NULL,              -- 第三方给的用户编号（openid／unionid 等）
    bound_at         TIMESTAMPTZ NOT NULL DEFAULT now(), -- 绑定时间
    deleted_at       TIMESTAMPTZ                 -- 注销满期逻辑删除时间；行保留
);

-- 存档：结构化字段走列，灵活的存档内容走 JSONB（一列顶 MongoDB 的活，见 tech 文档 PG 篇）
ALTER TABLE third_party_bindings ADD COLUMN IF NOT EXISTS deleted_at TIMESTAMPTZ;
-- 存量迁移（幂等）：补代理主键，旧全表唯一约束换部分唯一索引，防逻辑删除锁死第三方号。
ALTER TABLE third_party_bindings ADD COLUMN IF NOT EXISTS id BIGSERIAL;
DO $$ BEGIN
    IF EXISTS (SELECT 1 FROM pg_constraint WHERE conrelid='third_party_bindings'::regclass
        AND contype='p' AND pg_get_constraintdef(oid)<>'PRIMARY KEY (id)') THEN
        ALTER TABLE third_party_bindings DROP CONSTRAINT third_party_bindings_pkey; END IF;
    IF EXISTS (SELECT 1 FROM pg_constraint WHERE conrelid='third_party_bindings'::regclass
        AND contype='u') THEN
        ALTER TABLE third_party_bindings DROP CONSTRAINT third_party_bindings_uid_provider_key; END IF;
    IF NOT EXISTS (SELECT 1 FROM pg_constraint WHERE conrelid='third_party_bindings'::regclass
        AND contype='p') THEN
        ALTER TABLE third_party_bindings ADD PRIMARY KEY (id); END IF;
END $$;
CREATE UNIQUE INDEX IF NOT EXISTS uq_tpb_provider_user_active
    ON third_party_bindings (provider, provider_user_id) WHERE deleted_at IS NULL;
CREATE UNIQUE INDEX IF NOT EXISTS uq_tpb_uid_provider_active
    ON third_party_bindings (uid, provider) WHERE deleted_at IS NULL;

-- 存档注销满期只写 deleted_at 逻辑删除，行与 JSONB 保留；业务查询一律过滤 deleted_at IS NULL。
-- 分库 4A（ARCHITECTURE.md §八）：saves 归 DbRole::Save，account_id 为逻辑关联，不建跨库硬外键。
CREATE TABLE IF NOT EXISTS saves (
    id          BIGSERIAL PRIMARY KEY,
    account_id  BIGINT NOT NULL,
    slot        INT NOT NULL DEFAULT 0,
    data        JSONB NOT NULL DEFAULT '{}'::jsonb,
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    deleted_at  TIMESTAMPTZ,
    UNIQUE (account_id, slot)
);
ALTER TABLE saves ADD COLUMN IF NOT EXISTS deleted_at TIMESTAMPTZ;
CREATE INDEX IF NOT EXISTS idx_saves_data ON saves USING gin (data);

-- 分库 4A 存量幂等迁移：摘除 saves 跨库硬外键；将 sessions/third_party_bindings 外键从 CASCADE 收敛为 RESTRICT。
DO $$ BEGIN
    IF EXISTS (SELECT 1 FROM pg_constraint WHERE conrelid='saves'::regclass AND conname='saves_account_id_fkey') THEN
        ALTER TABLE saves DROP CONSTRAINT saves_account_id_fkey;
    END IF;
    IF EXISTS (SELECT 1 FROM pg_constraint WHERE conrelid='sessions'::regclass AND conname='sessions_uid_fkey' AND confdeltype='c') THEN
        ALTER TABLE sessions DROP CONSTRAINT sessions_uid_fkey;
        ALTER TABLE sessions ADD CONSTRAINT sessions_uid_fkey FOREIGN KEY (uid) REFERENCES accounts(id) ON DELETE RESTRICT;
    END IF;
    IF EXISTS (SELECT 1 FROM pg_constraint WHERE conrelid='third_party_bindings'::regclass AND conname='third_party_bindings_uid_fkey' AND confdeltype='c') THEN
        ALTER TABLE third_party_bindings DROP CONSTRAINT third_party_bindings_uid_fkey;
        ALTER TABLE third_party_bindings ADD CONSTRAINT third_party_bindings_uid_fkey FOREIGN KEY (uid) REFERENCES accounts(id) ON DELETE RESTRICT;
    END IF;
END $$;

-- 注销满期跨库补偿发件箱（归 DbRole::Account）：满 7 天同事务写墓碑并落本表，Save 库幂等逻辑删后回写 saves_synced_at。
CREATE TABLE IF NOT EXISTS account_deletion_outbox (
    uid             BIGINT PRIMARY KEY,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    saves_synced_at TIMESTAMPTZ
);
CREATE INDEX IF NOT EXISTS idx_deletion_outbox_pending
    ON account_deletion_outbox (created_at) WHERE saves_synced_at IS NULL;

-- 杂项键值（服务器级设置、计数器等）
CREATE TABLE IF NOT EXISTS meta (
    key         TEXT PRIMARY KEY,
    value       TEXT NOT NULL
);

-- meta 约定键（协议稿 v1.1 §三）：
--   'storage_schema_version' = '1'
--   'next_entity_id'         = '<uint64 十进制串>'（ID 高水位，批量预留步长 1024）
--   'last_checkpoint_tick'   = '<uint64 十进制串>'
--   'last_checkpoint_crc'    = '<uint32 十进制串>'

-- 拍率纪元表（对应 DATABASE.md 第 15 条：改拍率时按纪元分段换算现实时间）
CREATE TABLE IF NOT EXISTS tick_rate_epochs (
    epoch_id         SMALLINT PRIMARY KEY,
    start_tick       BIGINT NOT NULL UNIQUE,   -- uint64 非负节拍起点（PG BIGINT 支持 0..9.22e18）
    tick_duration_ms INTEGER NOT NULL CHECK (tick_duration_ms > 0),
    started_at_ms    BIGINT NOT NULL,          -- 纪元起始 UTC 毫秒时间戳
    note             TEXT NOT NULL DEFAULT ''
);

-- 每日点账表（对应 DATABASE.md 第 15 条：8 个定长校验字段，逻辑净宽 50 B/天）
--    二进制 50 B 语义对齐：day_index(2B) + start_tick(8B) + end_tick(8B) + tick_count(4B)
--    + action_count(8B) + ledger_crc32(4B) + snapshot_tick(8B) + snapshot_hash64(8B) = 50 B
--    （PG 行含 24 B 元组头与 PK 索引税，按年仅 365 行约 40 KiB，体量可忽略）
CREATE TABLE IF NOT EXISTS daily_tick_checkpoints (
    day_index        INTEGER PRIMARY KEY CHECK (day_index >= 0 AND day_index <= 65535),
    start_tick       BIGINT NOT NULL,
    end_tick         BIGINT NOT NULL CHECK (end_tick >= start_tick),
    tick_count       INTEGER NOT NULL CHECK (tick_count >= 0),
    action_count     BIGINT NOT NULL CHECK (action_count >= 0),
    ledger_crc32     INTEGER NOT NULL,         -- 当日动作账本分卷聚合 CRC-32C（有符号 32 位存 uint32 位模式）
    snapshot_tick    BIGINT NOT NULL,          -- 已落盘且校验通过的最新检查点节拍（须 >= end_tick 才许删老卷）
    snapshot_hash64  BIGINT NOT NULL           -- 检查点段集合校验摘要（非零表示已校验通过）
);

-- 经济/交易/道具/充值不可变结果审计账（对应 DATABASE.md 第 16 条）
--    经济域以本表事务提交点为不可回滚点；严格只追加，禁止 UPDATE / DELETE
CREATE TABLE IF NOT EXISTS economic_audit_log (
    audit_id          BIGSERIAL PRIMARY KEY,
    tick              BIGINT NOT NULL,
    op_id             BIGINT NOT NULL,
    account_id        BIGINT NOT NULL,         -- 关联 accounts(id)
    domain            SMALLINT NOT NULL,       -- 1=货币 2=交易 3=道具 4=充值 5=高价值世界建筑变更
    delta_amount      BIGINT NOT NULL DEFAULT 0,
    item_template_id  INTEGER NOT NULL DEFAULT 0,
    world_side_effect BOOLEAN NOT NULL DEFAULT FALSE, -- 是否伴随世界实体放置/销毁（用于崩溃窗口 b 对账补齐）
    payload           JSONB NOT NULL DEFAULT '{}'::jsonb,
    created_at        TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    CONSTRAINT uq_economic_audit_tick_op UNIQUE (tick, op_id)
);

-- 时间序大表建 BRIN 索引（第一轮实测：100 万行比 B-Tree 小 915x，1,000 万行小 6,856x）
CREATE INDEX IF NOT EXISTS idx_economic_audit_tick_brin
    ON economic_audit_log USING BRIN (tick);

-- 保留 (account_id, tick DESC) 复合 B-Tree：
--   用途：客服与运营按玩家账号倒序排查个人充值、交易、道具流水（避免全表扫描）。
--   量级估算：经济审计占全服事件 < 1%；100 万行审计下该 B-Tree 约 30-40 MiB【模型估算】，
--   符合 DATABASE.md 第 6 条「索引只建在真要查的维度上」。
CREATE INDEX IF NOT EXISTS idx_economic_audit_account_tick
    ON economic_audit_log (account_id, tick DESC);

-- 四件并发开发（2026-12-12 ken 令，开发审查纠正后定版）：口径见 文档/四件并发开发.md
-- cultivation_state/pets 归 DbRole::Save（分片键 uid/owner_uid），buildings 归 DbRole::Meta；
-- 按 ARCHITECTURE.md 第八节不写跨库硬外键，uid 只作逻辑关联，注销靠同库 CTE / 拆库后 outbox 补偿逻辑删除。
CREATE TABLE IF NOT EXISTS cultivation_state (
    uid               BIGINT PRIMARY KEY,
    realm             INTEGER NOT NULL DEFAULT 0 CHECK (realm BETWEEN 0 AND 100),
    level             INTEGER NOT NULL DEFAULT 1 CHECK (level BETWEEN 1 AND 1000),
    exp               BIGINT NOT NULL DEFAULT 0 CHECK (exp BETWEEN 0 AND 1000000000000000),
    pool_exp          BIGINT NOT NULL DEFAULT 0 CHECK (pool_exp BETWEEN 0 AND 1000000000000000),
    last_settled_tick BIGINT NOT NULL DEFAULT 0 CHECK (last_settled_tick >= 0),
    remainder         BIGINT NOT NULL DEFAULT 0 CHECK (remainder >= 0 AND remainder < 200000),
    buff_bps          INTEGER NOT NULL DEFAULT 0 CHECK (buff_bps BETWEEN 0 AND 40000),
    buff_expire_tick  BIGINT NOT NULL DEFAULT 0 CHECK (buff_expire_tick >= 0),
    formula_version   INTEGER NOT NULL DEFAULT 1,
    config_version    INTEGER NOT NULL DEFAULT 1,
    last_from_tick    BIGINT NOT NULL DEFAULT 0,
    last_delta_exp    BIGINT NOT NULL DEFAULT 0,
    last_req_id       TEXT NOT NULL DEFAULT '',
    updated_at        TIMESTAMPTZ NOT NULL DEFAULT now(),
    deleted_at        TIMESTAMPTZ
);
CREATE TABLE IF NOT EXISTS pets (
    id          BIGSERIAL PRIMARY KEY,
    owner_uid   BIGINT NOT NULL,
    name        TEXT NOT NULL CHECK (octet_length(name) BETWEEN 1 AND 32),
    species_id  TEXT NOT NULL CHECK (octet_length(species_id) BETWEEN 1 AND 32
                                     AND species_id ~ '^[a-z0-9_]+$'),
    level       INTEGER NOT NULL DEFAULT 1 CHECK (level BETWEEN 1 AND 1000),
    exp         BIGINT NOT NULL DEFAULT 0 CHECK (exp BETWEEN 0 AND 1000000000000000),
    status      SMALLINT NOT NULL DEFAULT 0 CHECK (status IN (0, 1, 2)),
    attrs       JSONB NOT NULL DEFAULT '{}'::jsonb CHECK (octet_length(attrs::text) <= 4096),
    acquired_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    grant_op_id BIGINT,
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    deleted_at  TIMESTAMPTZ
);
ALTER TABLE pets ADD COLUMN IF NOT EXISTS grant_op_id BIGINT;
CREATE INDEX IF NOT EXISTS idx_pets_owner_active ON pets (owner_uid, id) WHERE deleted_at IS NULL;
CREATE UNIQUE INDEX IF NOT EXISTS uq_pets_grant_op ON pets (owner_uid, grant_op_id) WHERE grant_op_id IS NOT NULL;
-- 建筑只存一张主表：构件紧凑编入 parts_blob，chunk 登记/clip 盒为内存索引 BuildingIndex 现算不落库。
CREATE TABLE IF NOT EXISTS buildings (
    id              BIGINT PRIMARY KEY,
    map_id          INTEGER NOT NULL DEFAULT 0,
    owner_uid       BIGINT NOT NULL,
    group_id        BIGINT NOT NULL DEFAULT 0,
    template_id     INTEGER NOT NULL DEFAULT 0,
    anchor_x_mm     BIGINT NOT NULL,
    anchor_y_mm     BIGINT NOT NULL,
    anchor_z_mm     BIGINT NOT NULL,
    yaw_mdeg        INTEGER NOT NULL CHECK (yaw_mdeg >= 0 AND yaw_mdeg < 360000),
    scale_permille  INTEGER NOT NULL CHECK (scale_permille BETWEEN 100 AND 10000),
    rev             BIGINT NOT NULL DEFAULT 1,
    aabb_min_x_mm   BIGINT NOT NULL, aabb_min_y_mm BIGINT NOT NULL, aabb_min_z_mm BIGINT NOT NULL,
    aabb_max_x_mm   BIGINT NOT NULL, aabb_max_y_mm BIGINT NOT NULL, aabb_max_z_mm BIGINT NOT NULL,
    parts_blob      BYTEA NOT NULL DEFAULT ''::bytea,
    updated_tick    BIGINT NOT NULL DEFAULT 0,
    model_code      TEXT NOT NULL DEFAULT '',
    region_id       INTEGER NOT NULL DEFAULT 0,
    deleted_at      TIMESTAMPTZ
);
CREATE INDEX IF NOT EXISTS idx_buildings_owner ON buildings (owner_uid) WHERE deleted_at IS NULL;
CREATE INDEX IF NOT EXISTS idx_buildings_map_active ON buildings (map_id) WHERE deleted_at IS NULL;
CREATE INDEX IF NOT EXISTS idx_buildings_region ON buildings (map_id, region_id) WHERE deleted_at IS NULL;

-- Batch 3A 复用型模型模板（归 DbRole::Meta，仅 template_id > 0 共享资产使用；template_id=0 自定义建筑直接复用 buildings.parts_blob）
CREATE TABLE IF NOT EXISTS model_templates (
    template_id    INTEGER PRIMARY KEY CHECK (template_id > 0),
    version        INTEGER NOT NULL DEFAULT 1,
    root_side_mm   BIGINT NOT NULL CHECK (root_side_mm > 0),
    cube_tree_blob BYTEA NOT NULL,
    tree_hash      BYTEA NOT NULL,
    updated_at     TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE TABLE IF NOT EXISTS model_assets(
 template_id INTEGER NOT NULL CHECK(template_id>0),
 lod SMALLINT NOT NULL DEFAULT 0 CHECK(lod BETWEEN 0 AND 3),
 version INTEGER NOT NULL DEFAULT 1 CHECK(version>0),
 sha256 CHAR(64) NOT NULL CHECK(sha256 ~ '^[0-9a-f]{64}$'),
 size_bytes BIGINT NOT NULL CHECK(size_bytes>0 AND size_bytes<=16777216),
 format TEXT NOT NULL CHECK(format IN('glb','gltf','ktx2','png','webp','bin','json')),
 url_path TEXT NOT NULL,
 deps_json TEXT NOT NULL DEFAULT '[]',
 updated_at TIMESTAMPTZ NOT NULL DEFAULT now(),
 PRIMARY KEY(template_id,lod)
);

-- 统一最省存储 + 一位置一模型（DbRole::Meta）：未批准/未改动块零存储，同位置唯一约束防重叠
CREATE TABLE IF NOT EXISTS chunk_quotas (
    uid         BIGINT PRIMARY KEY,
    max_chunks  INTEGER NOT NULL DEFAULT 4 CHECK (max_chunks >= 0),
    used_chunks INTEGER NOT NULL DEFAULT 0 CHECK (used_chunks >= 0),
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE TABLE IF NOT EXISTS chunk_approvals (
    id         BIGSERIAL PRIMARY KEY,
    map_id     INTEGER NOT NULL DEFAULT 1,
    face_id    SMALLINT NOT NULL DEFAULT 0 CHECK (face_id BETWEEN 0 AND 3),
    owner_uid  BIGINT NOT NULL,
    cx0        INTEGER NOT NULL,
    cz0        INTEGER NOT NULL,
    width      INTEGER NOT NULL CHECK (width BETWEEN 1 AND 256),
    depth      INTEGER NOT NULL CHECK (depth BETWEEN 1 AND 256),
    op_id      TEXT,
    created_at TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE UNIQUE INDEX IF NOT EXISTS uq_chunk_approvals_op ON chunk_approvals (map_id, owner_uid, op_id) WHERE op_id IS NOT NULL;
CREATE INDEX IF NOT EXISTS idx_chunk_approvals_rect ON chunk_approvals (map_id, face_id, cx0, cz0);

CREATE TABLE IF NOT EXISTS world_slots (
    map_id            INTEGER NOT NULL DEFAULT 1,
    chunk_key         BIGINT NOT NULL,
    local_slot        INTEGER NOT NULL CHECK (local_slot BETWEEN 0 AND 65535),
    template_id       INTEGER NOT NULL CHECK (template_id BETWEEN 0 AND 65535),
    yaw_u8            SMALLINT NOT NULL DEFAULT 0 CHECK (yaw_u8 BETWEEN 0 AND 255),
    scale_u8          SMALLINT NOT NULL DEFAULT 100 CHECK (scale_u8 BETWEEN 1 AND 255),
    flags_u8          SMALLINT NOT NULL DEFAULT 0 CHECK (flags_u8 BETWEEN 0 AND 255),
    owner_uid         BIGINT NOT NULL DEFAULT 0,
    anchor_chunk_key  BIGINT NOT NULL DEFAULT 0,
    anchor_local_slot INTEGER NOT NULL DEFAULT 0 CHECK (anchor_local_slot BETWEEN 0 AND 65535),
    rev               BIGINT NOT NULL DEFAULT 1,
    updated_tick      BIGINT NOT NULL DEFAULT 0,
    span_x            SMALLINT NOT NULL DEFAULT 1 CHECK (span_x BETWEEN 1 AND 16),
    span_z            SMALLINT NOT NULL DEFAULT 1 CHECK (span_z BETWEEN 1 AND 16),
    span_y            SMALLINT NOT NULL DEFAULT 1 CHECK (span_y BETWEEN 1 AND 8),
    PRIMARY KEY (map_id, chunk_key, local_slot)
);
CREATE INDEX IF NOT EXISTS idx_world_slots_anchor ON world_slots (map_id, anchor_chunk_key, anchor_local_slot);

CREATE TABLE IF NOT EXISTS slot_op_dedup (
    map_id     INTEGER NOT NULL,
    uid        BIGINT NOT NULL DEFAULT 0,
    op_id      TEXT NOT NULL,
    result_rev BIGINT NOT NULL DEFAULT 1,
    created_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (map_id, uid, op_id)
);

ALTER TABLE buildings ADD COLUMN IF NOT EXISTS face_id SMALLINT NOT NULL DEFAULT 0 CHECK (face_id BETWEEN 0 AND 3);
CREATE TABLE IF NOT EXISTS world_entities (
 map_id INT NOT NULL DEFAULT 1,
 chunk_key BIGINT NOT NULL CHECK (chunk_key>=0),
 entity_id BIGINT NOT NULL CHECK (entity_id>0),
 entity_type SMALLINT NOT NULL CHECK (entity_type BETWEEN 1 AND 5),
 parent_id BIGINT NOT NULL DEFAULT 0 CHECK (parent_id>=0),
 local_slot INT NOT NULL DEFAULT 0 CHECK (local_slot>=0),
 local_x_mm INT NOT NULL DEFAULT 0 CHECK (local_x_mm BETWEEN 0 AND 63999),
 local_y_mm INT NOT NULL DEFAULT 0 CHECK (local_y_mm BETWEEN -2097152000 AND 2097152000),
 local_z_mm INT NOT NULL DEFAULT 0 CHECK (local_z_mm BETWEEN 0 AND 63999),
 template_id INT NOT NULL DEFAULT 0 CHECK (template_id>=0),
 yaw_u8 SMALLINT NOT NULL DEFAULT 0 CHECK (yaw_u8 BETWEEN 0 AND 255),
 scale_u8 SMALLINT NOT NULL DEFAULT 100 CHECK (scale_u8 BETWEEN 1 AND 255),
 state_flags INT NOT NULL DEFAULT 0 CHECK (state_flags>=0),
 hp_permille SMALLINT NOT NULL DEFAULT 1000 CHECK (hp_permille BETWEEN 0 AND 1000),
 owner_uid BIGINT NOT NULL DEFAULT 0,
 epoch BIGINT NOT NULL DEFAULT 1 CHECK (epoch>=1),
 rev BIGINT NOT NULL DEFAULT 1 CHECK (rev>=1),
 updated_tick BIGINT NOT NULL DEFAULT 0 CHECK (updated_tick>=0),
 meta_json JSONB NOT NULL DEFAULT '{}'::jsonb,
 PRIMARY KEY (map_id,chunk_key,entity_id,entity_type)
);
CREATE UNIQUE INDEX IF NOT EXISTS uq_we_building_slot ON world_entities(map_id,chunk_key,local_slot) WHERE entity_type=1 AND (state_flags&8)=0;
CREATE UNIQUE INDEX IF NOT EXISTS uq_we_brick_slot ON world_entities(map_id,parent_id,local_slot) WHERE entity_type=3 AND (state_flags&8)=0;
CREATE INDEX IF NOT EXISTS idx_we_overlap_parent ON world_entities(map_id,parent_id) WHERE entity_type=5;
CREATE INDEX IF NOT EXISTS idx_we_parent_children ON world_entities(map_id,parent_id,entity_type) WHERE parent_id>0 AND entity_type IN(2,3,4);
CREATE TABLE IF NOT EXISTS repair_recipes (
 recipe_id BIGSERIAL PRIMARY KEY,
 template_id INT NOT NULL CHECK (template_id>0),
 version INT NOT NULL DEFAULT 1 CHECK (version>0),
 sha256 CHAR(64) NOT NULL UNIQUE CHECK (sha256 ~ '^[0-9a-f]{64}$'),
 recipe_json JSONB NOT NULL,
 updated_at TIMESTAMPTZ NOT NULL DEFAULT now(),
 UNIQUE(template_id,version)
);

-- 路网路段：kind core/outer/bridge/quay/elevated_bridge/ramp（高架列与扩kind见文末Y2幂等迁移，新装/存量同走），
-- 水面内截断不入库；种子 db/seed_roads.sql，GET /api/roads 只读拉取
CREATE TABLE IF NOT EXISTS road_segments (
 id BIGINT PRIMARY KEY,
 map_id INTEGER NOT NULL DEFAULT 0,
 kind TEXT NOT NULL CHECK (kind IN ('core','outer','bridge','quay')),
 x1_mm BIGINT NOT NULL, z1_mm BIGINT NOT NULL,
 x2_mm BIGINT NOT NULL, z2_mm BIGINT NOT NULL,
 width_mm INTEGER NOT NULL CHECK (width_mm > 0),
 yaw_mdeg INTEGER NOT NULL DEFAULT 0 CHECK (yaw_mdeg >= 0 AND yaw_mdeg < 360000),
 deleted_at TIMESTAMPTZ
);
CREATE INDEX IF NOT EXISTS idx_road_segments_map ON road_segments (map_id) WHERE deleted_at IS NULL;

-- 内部空间分表（见 DATABASE.md）：parent 指向 building/space/prop，space 时 parent_space_id 递归；rel 相对父级
CREATE SEQUENCE IF NOT EXISTS interior_space_seq START WITH 900000001;
CREATE SEQUENCE IF NOT EXISTS interior_prop_seq START WITH 910000001;
CREATE TABLE IF NOT EXISTS interior_spaces (
 id BIGINT PRIMARY KEY DEFAULT nextval('interior_space_seq'),
 map_id INTEGER NOT NULL DEFAULT 0,
 root_building_id BIGINT NOT NULL,
 parent_type TEXT NOT NULL CHECK (parent_type IN ('building','space','prop')),
 parent_id BIGINT NOT NULL,
 parent_space_id BIGINT REFERENCES interior_spaces(id),
 kind TEXT NOT NULL DEFAULT 'room',
 template_id INTEGER NOT NULL DEFAULT 0,
 rel_x_mm BIGINT NOT NULL DEFAULT 0, rel_y_mm BIGINT NOT NULL DEFAULT 0, rel_z_mm BIGINT NOT NULL DEFAULT 0,
 yaw_mdeg INTEGER NOT NULL DEFAULT 0 CHECK (yaw_mdeg >= 0 AND yaw_mdeg < 360000),
 scale_permille INTEGER NOT NULL DEFAULT 1000 CHECK (scale_permille BETWEEN 100 AND 10000),
 params JSONB NOT NULL DEFAULT '{}'::jsonb,
 owner_uid BIGINT NOT NULL DEFAULT 0,
 rev BIGINT NOT NULL DEFAULT 1,
 updated_tick BIGINT NOT NULL DEFAULT 0,
 deleted_at TIMESTAMPTZ,
 CHECK (parent_type <> 'space' OR parent_space_id = parent_id),
 CHECK (id <> parent_id OR parent_type = 'building')
);
CREATE INDEX IF NOT EXISTS idx_interior_spaces_root ON interior_spaces(root_building_id) WHERE deleted_at IS NULL;
CREATE INDEX IF NOT EXISTS idx_interior_spaces_parent ON interior_spaces(parent_type,parent_id) WHERE deleted_at IS NULL;
CREATE TABLE IF NOT EXISTS interior_props (
 id BIGINT PRIMARY KEY DEFAULT nextval('interior_prop_seq'),
 map_id INTEGER NOT NULL DEFAULT 0,
 space_id BIGINT NOT NULL REFERENCES interior_spaces(id),
 kind TEXT NOT NULL DEFAULT 'prop',
 template_id INTEGER NOT NULL DEFAULT 0,
 rel_x_mm BIGINT NOT NULL DEFAULT 0, rel_y_mm BIGINT NOT NULL DEFAULT 0, rel_z_mm BIGINT NOT NULL DEFAULT 0,
 yaw_mdeg INTEGER NOT NULL DEFAULT 0 CHECK (yaw_mdeg >= 0 AND yaw_mdeg < 360000),
 scale_permille INTEGER NOT NULL DEFAULT 1000 CHECK (scale_permille BETWEEN 100 AND 10000),
 params JSONB NOT NULL DEFAULT '{}'::jsonb,
 owner_uid BIGINT NOT NULL DEFAULT 0,
 rev BIGINT NOT NULL DEFAULT 1,
 updated_tick BIGINT NOT NULL DEFAULT 0,
 deleted_at TIMESTAMPTZ
);
CREATE INDEX IF NOT EXISTS idx_interior_props_space ON interior_props(space_id) WHERE deleted_at IS NULL;

-- CHECK 收紧（存量幂等补）
DO $$DECLARE r text[];BEGIN FOREACH r SLICE 1 IN ARRAY ARRAY[
 ['ck_spaces_v2','interior_spaces','CHECK(parent_id>0 AND root_building_id>0 AND template_id>=0 AND kind~''^[a-z_]{1,32}$'' AND GREATEST(abs(rel_x_mm),abs(rel_y_mm),abs(rel_z_mm))<=100000000 AND jsonb_typeof(params)=''object'' AND octet_length(params::text)<=4096 AND rev>=1 AND owner_uid>=0 AND (parent_type=''space'')=(parent_space_id IS NOT NULL))'],
 ['ck_props_v2','interior_props','CHECK(template_id>=0 AND kind~''^[a-z_]{1,32}$'' AND GREATEST(abs(rel_x_mm),abs(rel_y_mm),abs(rel_z_mm))<=100000000 AND jsonb_typeof(params)=''object'' AND octet_length(params::text)<=4096 AND rev>=1 AND owner_uid>=0)'],
 ['ck_roads_v2','road_segments','CHECK((x1_mm<>x2_mm OR z1_mm<>z2_mm) AND width_mm BETWEEN 1000 AND 30000 AND GREATEST(abs(x1_mm),abs(z1_mm),abs(x2_mm),abs(z2_mm))<=2097152000)']]
 LOOP IF NOT EXISTS(SELECT 1 FROM pg_constraint WHERE conname=r[1]) THEN
  EXECUTE format('ALTER TABLE %I ADD CONSTRAINT %I %s',r[2],r[1],r[3]); END IF; END LOOP;END$$;

-- 横滨Y2高架幂等迁移：补y1/y2/deck_h/pier_spacing列，扩kind与高程约束（旧kind CHECK按定义识别后替换）
ALTER TABLE road_segments ADD COLUMN IF NOT EXISTS y1_mm BIGINT NOT NULL DEFAULT 0,
 ADD COLUMN IF NOT EXISTS y2_mm BIGINT NOT NULL DEFAULT 0,
 ADD COLUMN IF NOT EXISTS deck_h_mm INTEGER NOT NULL DEFAULT 1200,
 ADD COLUMN IF NOT EXISTS pier_spacing_mm INTEGER NOT NULL DEFAULT 0;
DO $$DECLARE c text;BEGIN
 FOR c IN SELECT conname FROM pg_constraint WHERE conrelid='road_segments'::regclass AND contype='c'
  AND pg_get_constraintdef(oid) LIKE '%kind%' AND pg_get_constraintdef(oid) NOT LIKE '%elevated_bridge%'
 LOOP EXECUTE format('ALTER TABLE road_segments DROP CONSTRAINT %I',c); END LOOP;
 IF NOT EXISTS(SELECT 1 FROM pg_constraint WHERE conname='ck_roads_kind_v3') THEN
  ALTER TABLE road_segments ADD CONSTRAINT ck_roads_kind_v3
   CHECK(kind IN ('core','outer','bridge','quay','elevated_bridge','ramp')); END IF;
 IF NOT EXISTS(SELECT 1 FROM pg_constraint WHERE conname='ck_roads_elev_v3') THEN
  ALTER TABLE road_segments ADD CONSTRAINT ck_roads_elev_v3 CHECK(deck_h_mm BETWEEN 200 AND 8000
   AND pier_spacing_mm BETWEEN 0 AND 120000 AND ((y1_mm=0 AND y2_mm=0) OR kind IN ('elevated_bridge','ramp','bridge'))); END IF;
END$$;

-- 横滨Y3/Y4地形与水域参数表（formula_ver=1，前后端共用确定性TerrainV1；水深硬约束>=2000mm）
CREATE TABLE IF NOT EXISTS terrain_zones (
 id BIGINT PRIMARY KEY, map_id INTEGER NOT NULL DEFAULT 0,
 formula_ver SMALLINT NOT NULL DEFAULT 1 CHECK(formula_ver>=1),
 zone_type TEXT NOT NULL CHECK(zone_type IN ('land','hill','terrace','lowland','river','sea','harbor','pool','lake','breakwater','camp','grassland')),
 min_x_mm BIGINT NOT NULL, max_x_mm BIGINT NOT NULL, min_z_mm BIGINT NOT NULL, max_z_mm BIGINT NOT NULL,
 base_y_mm BIGINT NOT NULL DEFAULT 0, peak_y_mm BIGINT NOT NULL DEFAULT 0,
 blend_mm INTEGER NOT NULL DEFAULT 0 CHECK(blend_mm>=0),
 water_surface_mm BIGINT, water_bed_mm BIGINT, priority SMALLINT NOT NULL DEFAULT 0,
 params JSONB NOT NULL DEFAULT '{}'::jsonb CHECK(jsonb_typeof(params)='object' AND octet_length(params::text)<=4096),
 surface_mode TEXT NOT NULL DEFAULT 'solid',
 recipe_ver SMALLINT NOT NULL DEFAULT 1,
 layout_seed INTEGER NOT NULL DEFAULT 0,
 surface_flags INTEGER NOT NULL DEFAULT 0,
 splat_asset_id BIGINT,
 region_id INTEGER NOT NULL DEFAULT 0,
 deleted_at TIMESTAMPTZ, CHECK(max_x_mm>min_x_mm AND max_z_mm>min_z_mm),
 CHECK(zone_type NOT IN ('river','sea','harbor','pool','lake')
  OR (water_surface_mm IS NOT NULL AND water_bed_mm IS NOT NULL AND water_surface_mm-water_bed_mm>=2000))
);
CREATE INDEX IF NOT EXISTS idx_terrain_zones_map ON terrain_zones(map_id,priority DESC,id) WHERE deleted_at IS NULL;

-- 天空/程序化脚本区域映射表（后端只存区域->脚本映射与加载条件，不存模型模板）
CREATE TABLE IF NOT EXISTS script_zones (
 id BIGINT PRIMARY KEY, map_id INTEGER NOT NULL DEFAULT 0,
 zone_key TEXT NOT NULL UNIQUE CHECK(zone_key ~ '^[a-z0-9_-]{1,64}$'),
 zone_type TEXT NOT NULL DEFAULT 'sky' CHECK(zone_type IN ('sky','sea','underground','region')),
 min_x_mm BIGINT NOT NULL, max_x_mm BIGINT NOT NULL,
 min_y_mm BIGINT NOT NULL, max_y_mm BIGINT NOT NULL,
 min_z_mm BIGINT NOT NULL, max_z_mm BIGINT NOT NULL,
 center_x_mm BIGINT NOT NULL, center_y_mm BIGINT NOT NULL, center_z_mm BIGINT NOT NULL,
 altitude_layer SMALLINT NOT NULL DEFAULT 1 CHECK(altitude_layer>=0),
 script_id TEXT NOT NULL CHECK(script_id ~ '^[a-z0-9._-]{1,64}$'),
 script_ver TEXT NOT NULL CHECK(octet_length(script_ver) BETWEEN 1 AND 32),
 entry_url TEXT NOT NULL CHECK(entry_url ~ '^/[A-Za-z0-9._/-]{1,200}\.js$'),
 css_url TEXT NOT NULL DEFAULT '' CHECK(css_url='' OR css_url ~ '^/[A-Za-z0-9._/-]{1,200}\.css$'),
 entry_export TEXT NOT NULL DEFAULT 'mountSkyZone' CHECK(entry_export ~ '^[A-Za-z_][A-Za-z0-9_]{0,63}$'),
 sha256 TEXT NOT NULL DEFAULT '' CHECK(sha256='' OR sha256 ~ '^[0-9a-f]{64}$'),
 load_dist_mm BIGINT NOT NULL CHECK(load_dist_mm>0),
 unload_dist_mm BIGINT NOT NULL CHECK(unload_dist_mm>load_dist_mm),
 load_min_y_mm BIGINT NOT NULL DEFAULT 0,
 unload_min_y_mm BIGINT NOT NULL DEFAULT -1000000,
 priority SMALLINT NOT NULL DEFAULT 0,
 params JSONB NOT NULL DEFAULT '{}'::jsonb CHECK(jsonb_typeof(params)='object' AND octet_length(params::text)<=4096),
 surface_mode TEXT NOT NULL DEFAULT 'solid',
 recipe_ver SMALLINT NOT NULL DEFAULT 1,
 layout_seed INTEGER NOT NULL DEFAULT 0,
 surface_flags INTEGER NOT NULL DEFAULT 0,
 splat_asset_id BIGINT,
 region_id INTEGER NOT NULL DEFAULT 0,
 deleted_at TIMESTAMPTZ,
 CHECK(max_x_mm>min_x_mm AND max_y_mm>min_y_mm AND max_z_mm>min_z_mm),
 CHECK(center_x_mm BETWEEN min_x_mm AND max_x_mm AND center_z_mm BETWEEN min_z_mm AND max_z_mm)
);
CREATE INDEX IF NOT EXISTS idx_script_zones_map ON script_zones(map_id,priority DESC,id) WHERE deleted_at IS NULL;

-- 玩家可选人物模型正本表（后端权威名单与基础属性，新增角色只加表记录与资源）
CREATE TABLE IF NOT EXISTS character_models (
 code TEXT PRIMARY KEY CHECK(code ~ '^[a-z0-9_]{1,32}$'),
 name TEXT NOT NULL CHECK(octet_length(name) BETWEEN 1 AND 64),
 model_asset TEXT NOT NULL CHECK(octet_length(model_asset) BETWEEN 1 AND 256),
 script_id TEXT NOT NULL DEFAULT '',
 script_ver TEXT NOT NULL DEFAULT '',
 textures_json JSONB NOT NULL DEFAULT '[]'::jsonb,
 animations_json JSONB NOT NULL DEFAULT '[]'::jsonb,
 unified_model_key TEXT NOT NULL CHECK(octet_length(unified_model_key) BETWEEN 1 AND 64),
 height_m REAL NOT NULL DEFAULT 1.72 CHECK(height_m > 0.2 AND height_m < 20.0),
 scale REAL NOT NULL DEFAULT 1.0 CHECK(scale > 0.05 AND scale < 20.0),
 base_hp INT NOT NULL DEFAULT 100 CHECK(base_hp BETWEEN 1 AND 100000),
 move_speed REAL NOT NULL DEFAULT 3.2 CHECK(move_speed > 0),
 run_speed REAL NOT NULL DEFAULT 6.2 CHECK(run_speed > 0),
 fly_speed REAL NOT NULL DEFAULT 38.0 CHECK(fly_speed > 0),
 jump_speed REAL NOT NULL DEFAULT 6.4 CHECK(jump_speed > 0),
 sort_order INT NOT NULL DEFAULT 0,
 enabled BOOLEAN NOT NULL DEFAULT TRUE,
 updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

-- 玩家角色状态持久化表（按账号存当前选角、坐标、朝向、血量、成长与外观，不破坏既有 saves）
CREATE TABLE IF NOT EXISTS player_characters (
 account_id BIGINT PRIMARY KEY, -- 零跨库硬外键（DbRole::Meta 与 DbRole::Account 解耦）
 character_code TEXT NOT NULL DEFAULT 'soldier' REFERENCES character_models(code),
 pos_x DOUBLE PRECISION NOT NULL DEFAULT -20.0,
 pos_y DOUBLE PRECISION NOT NULL DEFAULT 0.0,
 pos_z DOUBLE PRECISION NOT NULL DEFAULT 3.4,
 heading DOUBLE PRECISION NOT NULL DEFAULT 1.57079632679,
 hp INT NOT NULL DEFAULT 100 CHECK(hp >= 0),
 max_hp INT NOT NULL DEFAULT 100 CHECK(max_hp > 0),
 level INT NOT NULL DEFAULT 1 CHECK(level >= 1),
 exp BIGINT NOT NULL DEFAULT 0 CHECK(exp >= 0),
 appearance_json JSONB NOT NULL DEFAULT '{}'::jsonb,
 last_seen_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
 updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS idx_player_characters_code ON player_characters(character_code);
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
  model_format TEXT NOT NULL DEFAULT 'glb' CHECK (model_format IN ('glb','jsd')),
  jsd_path TEXT NOT NULL DEFAULT '',
  builder_id TEXT NOT NULL DEFAULT '',
  spatial_spec JSONB NOT NULL DEFAULT '{}'::jsonb,
  bbox_spec JSONB NOT NULL DEFAULT '{}'::jsonb,
  model_version TEXT NOT NULL DEFAULT '1.0.0', is_static BOOLEAN NOT NULL DEFAULT FALSE, mass_kg REAL, restitution REAL NOT NULL DEFAULT 0.10, friction REAL NOT NULL DEFAULT 0.65, collision_proxy JSONB NOT NULL DEFAULT '{}'::jsonb, launch_threshold_mps REAL NOT NULL DEFAULT 4.0, cog_y_m REAL NOT NULL DEFAULT 0.90, content_hash CHAR(64) NOT NULL DEFAULT '',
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
  model_format TEXT NOT NULL DEFAULT 'glb' CHECK (model_format IN ('glb','jsd')),
  jsd_path TEXT NOT NULL DEFAULT '',
  builder_id TEXT NOT NULL DEFAULT '',
  spatial_spec JSONB NOT NULL DEFAULT '{}'::jsonb,
  bbox_spec JSONB NOT NULL DEFAULT '{}'::jsonb,
  model_version TEXT NOT NULL DEFAULT '1.0.0', is_static BOOLEAN NOT NULL DEFAULT TRUE, mass_kg REAL, restitution REAL NOT NULL DEFAULT 0.10, friction REAL NOT NULL DEFAULT 0.80, collision_proxy JSONB NOT NULL DEFAULT '{}'::jsonb, launch_threshold_mps REAL NOT NULL DEFAULT 0.0, cog_y_m REAL NOT NULL DEFAULT 0.0, content_hash CHAR(64) NOT NULL DEFAULT '',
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
  model_format TEXT NOT NULL DEFAULT 'glb' CHECK (model_format IN ('glb','jsd')),
  jsd_path TEXT NOT NULL DEFAULT '',
  builder_id TEXT NOT NULL DEFAULT '',
  spatial_spec JSONB NOT NULL DEFAULT '{}'::jsonb,
  bbox_spec JSONB NOT NULL DEFAULT '{}'::jsonb,
  model_version TEXT NOT NULL DEFAULT '1.0.0', is_static BOOLEAN NOT NULL DEFAULT FALSE, mass_kg REAL, restitution REAL NOT NULL DEFAULT 0.30, friction REAL NOT NULL DEFAULT 0.75, collision_proxy JSONB NOT NULL DEFAULT '{}'::jsonb, launch_threshold_mps REAL NOT NULL DEFAULT 4.0, cog_y_m REAL NOT NULL DEFAULT 0.55, content_hash CHAR(64) NOT NULL DEFAULT '',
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
  region_id INTEGER NOT NULL DEFAULT 0,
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
CREATE INDEX IF NOT EXISTS idx_model_instances_region ON model_instances(region_id, model_code);

CREATE TABLE IF NOT EXISTS model_events (
  id BIGSERIAL PRIMARY KEY,
  event_key TEXT NOT NULL UNIQUE CHECK (octet_length(event_key) BETWEEN 1 AND 128),
  event_type TEXT NOT NULL CHECK (event_type IN ('damage','destroy','collapse','blast_fly','blast_hit','attack','repair','revert','reset')),
  tick BIGINT NOT NULL DEFAULT 0,
  actor_uid BIGINT NOT NULL DEFAULT 0,
  building_id BIGINT NOT NULL DEFAULT 0,
  model_code TEXT NOT NULL DEFAULT '',
  tool_code TEXT NOT NULL DEFAULT '',
  hit_x_mm BIGINT NOT NULL DEFAULT 0, hit_y_mm BIGINT NOT NULL DEFAULT 0, hit_z_mm BIGINT NOT NULL DEFAULT 0,
  pre_rev BIGINT NOT NULL DEFAULT 0, post_rev BIGINT NOT NULL DEFAULT 0,
  reverts_event_id BIGINT NOT NULL DEFAULT 0,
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
CREATE INDEX IF NOT EXISTS idx_model_events_tick_brin ON model_events USING BRIN (tick);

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
  tick BIGINT NOT NULL DEFAULT 0,
  building_id BIGINT NOT NULL DEFAULT 0,
  created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS idx_model_ledger_account ON model_ledger(account_id, created_at DESC);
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
    stride REAL,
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
ALTER TABLE model_animation_mounts ADD COLUMN IF NOT EXISTS stride REAL;

CREATE INDEX IF NOT EXISTS idx_model_anim_mounts_lookup
    ON model_animation_mounts (model_code, state, priority DESC)
    WHERE enabled = TRUE;

CREATE INDEX IF NOT EXISTS idx_model_anim_mounts_anim
    ON model_animation_mounts (anim_code);

-- Round 11: buildings.model_code + account_character_unlocks + character pricing_tier/price (幂等)
ALTER TABLE buildings ADD COLUMN IF NOT EXISTS model_code TEXT NOT NULL DEFAULT '';
CREATE INDEX IF NOT EXISTS idx_buildings_model_code ON buildings (map_id, model_code) WHERE deleted_at IS NULL;
CREATE INDEX IF NOT EXISTS idx_buildings_spatial_xz ON buildings (map_id, anchor_x_mm, anchor_z_mm) WHERE deleted_at IS NULL;
ALTER TABLE road_segments ADD COLUMN IF NOT EXISTS model_code TEXT NOT NULL DEFAULT '';
CREATE INDEX IF NOT EXISTS idx_model_instances_spatial_xz ON model_instances (pos_x, pos_z);
ALTER TABLE character_models ADD COLUMN IF NOT EXISTS pricing_tier TEXT NOT NULL DEFAULT 'paid' CHECK (pricing_tier IN ('free', 'paid'));
ALTER TABLE character_models ADD COLUMN IF NOT EXISTS price INT NOT NULL DEFAULT 100 CHECK (price >= 0);
ALTER TABLE living_models ADD COLUMN IF NOT EXISTS pricing_tier TEXT NOT NULL DEFAULT 'paid' CHECK (pricing_tier IN ('free', 'paid'));
ALTER TABLE living_models ADD COLUMN IF NOT EXISTS price INT NOT NULL DEFAULT 100 CHECK (price >= 0);
CREATE TABLE IF NOT EXISTS account_character_unlocks (
  account_id     BIGINT NOT NULL,
  character_code TEXT NOT NULL CHECK (character_code ~ '^[a-z0-9_]{1,32}$'),
  unlock_source  TEXT NOT NULL DEFAULT 'purchase' CHECK (unlock_source IN ('free', 'purchase', 'grant', 'selected')),
  price_paid     INT NOT NULL DEFAULT 0 CHECK (price_paid >= 0),
  unlocked_at    TIMESTAMPTZ NOT NULL DEFAULT NOW(),
  PRIMARY KEY (account_id, character_code)
);
CREATE INDEX IF NOT EXISTS idx_account_char_unlocks_uid ON account_character_unlocks (account_id);

-- 世界地图层级与地理锚点（DbRole::Meta：World -> ISO 3166-1 Country -> ISO 3166-2 Subdivision -> 9位哈希区域编号）
CREATE TABLE IF NOT EXISTS world_geo_anchors (
  map_id INTEGER PRIMARY KEY,
  anchor_name TEXT NOT NULL,
  country_code CHAR(2) NOT NULL CHECK (country_code ~ '^[A-Z]{2}$'),
  subdivision_code TEXT NOT NULL CHECK (subdivision_code ~ '^[A-Z]{2}-[A-Z0-9]{1,3}$'),
  origin_lat_udeg INTEGER NOT NULL,
  origin_lng_udeg INTEGER NOT NULL,
  meters_per_unit REAL NOT NULL DEFAULT 1.0 CHECK (meters_per_unit > 0),
  north_sign SMALLINT NOT NULL DEFAULT -1 CHECK (north_sign IN (-1, 1)),
  updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS world_regions (
  id SERIAL PRIMARY KEY,
  map_id INTEGER NOT NULL DEFAULT 0,
  region_code CHAR(9) NOT NULL UNIQUE CHECK (region_code ~ '^(CTY|TWN|RUR|SUB|GRS|CAM|HIL|MTN|FOR|HAR|RIV|LAK|ISL|SKY|DES|SNO)[0-9]{6}$'),
  parent_region_id INTEGER REFERENCES world_regions(id) ON DELETE RESTRICT,
  country_code CHAR(2) NOT NULL CHECK (country_code ~ '^[A-Z]{2}$'),
  subdivision_code TEXT NOT NULL CHECK (subdivision_code ~ '^[A-Z]{2}-[A-Z0-9]{1,3}$'),
  prefix CHAR(3) NOT NULL,
  region_name TEXT NOT NULL CHECK (region_name ~ '^[a-z0-9._-]{1,64}$'),
  display_name TEXT NOT NULL,
  shape TEXT NOT NULL CHECK (shape IN ('rect','circle','poly')),
  center_x_mm BIGINT NOT NULL DEFAULT 0,
  center_z_mm BIGINT NOT NULL DEFAULT 0,
  width_mm BIGINT NOT NULL DEFAULT 0,
  depth_mm BIGINT NOT NULL DEFAULT 0,
  radius_mm BIGINT NOT NULL DEFAULT 0,
  peak_y_mm BIGINT NOT NULL DEFAULT 0,
  min_x_mm BIGINT NOT NULL DEFAULT 0,
  max_x_mm BIGINT NOT NULL DEFAULT 0,
  min_z_mm BIGINT NOT NULL DEFAULT 0,
  max_z_mm BIGINT NOT NULL DEFAULT 0,
  center_lat_udeg INTEGER NOT NULL DEFAULT 0,
  center_lng_udeg INTEGER NOT NULL DEFAULT 0,
  min_lat_udeg INTEGER NOT NULL DEFAULT 0,
  max_lat_udeg INTEGER NOT NULL DEFAULT 0,
  min_lng_udeg INTEGER NOT NULL DEFAULT 0,
  max_lng_udeg INTEGER NOT NULL DEFAULT 0,
  canonical_input TEXT NOT NULL,
  hash_hex CHAR(64) NOT NULL,
  hash_salt SMALLINT NOT NULL DEFAULT 0,
  geometry_version INTEGER NOT NULL DEFAULT 1,
  priority SMALLINT NOT NULL DEFAULT 10,
  params JSONB NOT NULL DEFAULT '{}'::jsonb,
  deleted_at TIMESTAMPTZ,
  created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
  updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS idx_world_regions_hierarchy ON world_regions(map_id, country_code, subdivision_code, priority DESC) WHERE deleted_at IS NULL;
CREATE INDEX IF NOT EXISTS idx_world_regions_parent ON world_regions(parent_region_id) WHERE deleted_at IS NULL;

-- 场景模型选型与摆放持久化表（DbRole::Meta：记录选中的模型/未定型风格变体/区域/坐标，刷新不丢）
CREATE TABLE IF NOT EXISTS scene_model_placements (
  id BIGSERIAL PRIMARY KEY,
  placement_key TEXT NOT NULL UNIQUE CHECK (octet_length(placement_key) BETWEEN 1 AND 128),
  map_id INTEGER NOT NULL DEFAULT 0,
  region_id INTEGER NOT NULL DEFAULT 0,
  model_table TEXT NOT NULL DEFAULT 'vehicle_object_models',
  model_code TEXT NOT NULL CHECK (model_code ~ '^[a-z0-9_]{1,64}$'),
  style_variant TEXT NOT NULL DEFAULT 'default',
  season_override TEXT NOT NULL DEFAULT '',
  pos_x_mm BIGINT NOT NULL DEFAULT 0,
  pos_y_mm BIGINT NOT NULL DEFAULT 0,
  pos_z_mm BIGINT NOT NULL DEFAULT 0,
  yaw_mdeg INTEGER NOT NULL DEFAULT 0 CHECK (yaw_mdeg >= 0 AND yaw_mdeg < 360000),
  scale_permille INTEGER NOT NULL DEFAULT 1000 CHECK (scale_permille BETWEEN 50 AND 20000),
  params_json JSONB NOT NULL DEFAULT '{}'::jsonb,
  updated_by_uid BIGINT NOT NULL DEFAULT 0,
  rev BIGINT NOT NULL DEFAULT 1,
  deleted_at TIMESTAMPTZ,
  created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
  updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS idx_scene_placements_map_region ON scene_model_placements(map_id, region_id) WHERE deleted_at IS NULL;

-- 建筑损毁稀疏快照表（DbRole::Meta：未受损建筑零行，带 rev CAS 防并发覆盖）
CREATE TABLE IF NOT EXISTS building_damage_snapshots (
  building_id BIGINT PRIMARY KEY,
  map_id INTEGER NOT NULL DEFAULT 0,
  rev BIGINT NOT NULL DEFAULT 1,
  destroyed_mask BYTEA NOT NULL DEFAULT ''::bytea,
  hp_overrides JSONB NOT NULL DEFAULT '{}'::jsonb,
  stage TEXT NOT NULL DEFAULT 'intact' CHECK (stage IN ('intact','cracked','partial','ruins')),
  intact_pct SMALLINT NOT NULL DEFAULT 100 CHECK (intact_pct BETWEEN 0 AND 100),
  updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS idx_building_damage_map ON building_damage_snapshots(map_id, updated_at DESC);
