-- Round 19 幂等迁移：/home 卡片布局持久化表 + 玩家背包/仓库后端存储表（DbRole::Save，按 account_id 分片）
CREATE TABLE IF NOT EXISTS player_ui_layouts (
    account_id  BIGINT NOT NULL,
    page_key    VARCHAR(32) NOT NULL DEFAULT 'home',
    layout_json JSONB NOT NULL DEFAULT '{}'::jsonb,
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (account_id, page_key)
);

CREATE TABLE IF NOT EXISTS player_inventory (
    account_id   BIGINT NOT NULL,
    storage_type VARCHAR(16) NOT NULL DEFAULT 'backpack' CHECK (storage_type IN ('backpack', 'warehouse')),
    item_code    VARCHAR(64) NOT NULL,
    item_name    VARCHAR(128) NOT NULL,
    category     VARCHAR(32) NOT NULL DEFAULT 'material',
    qty          INT NOT NULL DEFAULT 1 CHECK (qty >= 0),
    meta         JSONB NOT NULL DEFAULT '{}'::jsonb,
    updated_at   TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (account_id, storage_type, item_code)
);

CREATE INDEX IF NOT EXISTS idx_player_inventory_account ON player_inventory(account_id, storage_type);
