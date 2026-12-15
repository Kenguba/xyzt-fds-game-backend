# 部署与迁移规范 — xyzt-fds-game-backend

本文件管三件事：**一键部署**（新机器从零到跑起来）、**备份**、**一键换机迁移**（老机器数据搬到新机器）。照着做，不用懂原理。每次改动部署方式或表结构，在文末变更记录记一笔。装了什么、什么版本，先查 ENVIRONMENT.md — 换机先对版本，再迁数据。

## 一、先搞清：要搬的到底是什么

整个系统由四部分组成，换机就是搬这四样：

| 部分 | 在哪 | 怎么搬 |
|---|---|---|
| 代码 | GitHub 仓库 Kenguba/xyzt-fds-game-backend | 新机器 git clone / pull，不用打包 |
| 数据库 | PostgreSQL（账号、存档、经济审计、每日点账、拍率纪元、meta） | pg_dump 导出 → pg_restore 导入（脚本自动） |
| 世界快照 | data/chunks/world_<map_id>/（.chk 段＋.hint 索引＋MANIFEST） | 整目录随备份包走（脚本自动）；冷段硬链接快照，见 §七 |
| 事件账本 | data/ledger/YYYY-MM-DD.seg＋.idx（按天分卷列式微批） | 跟备份包一起走（脚本自动） |
| 配置 | config/server.conf + 环境变量 | 备份包里带一份参考；生产密码靠环境变量，不在包里 |

## 二、一键部署（新机器）

前置：一台 Ubuntu/Debian 机器，能上网，有 sudo/root。

```bash
git clone https://github.com/Kenguba/xyzt-fds-game-backend.git
cd xyzt-fds-game-backend
sudo bash scripts/deploy.sh
```

deploy.sh 自动做完：装编译器与 PostgreSQL → 启动数据库 → 建 xyzt 用户与 xyzt 库（已存在则跳过）→ 编译后端 → 提示下一步。完成后启动服务：

```bash
cd ~/xyzt-fds-game-backend   # 仓库根目录运行，配置里的相对路径以此为准
./server/xyzt-server config/server.conf
```

服务器启动时会自动执行 db/schema.sql 建表（幂等，重复启动不会重复建、不会清数据）。

生产环境注入数据库连接（不要改仓库里的 server.conf 密码行）：

```bash
export XYZTD_PG_CONNINFO='host=127.0.0.1 port=5432 dbname=xyzt user=xyzt password=<生产密码>'
```

## 三、备份（老机器，随时可做）

```bash
bash scripts/backup.sh
```

产物：`backups/backup-<日期时间>.tar.gz`，里面四样：database.dump（pg_dump 自定义格式）、data/chunks/、data/ledger/、server.conf。备份包就是迁移包，不要再手工挑文件。（备份脚本随第二批代码升级为冷段硬链接快照＋小库 pg_dump，见 §七）

## 四、一键换机迁移

1. 老机器：`bash scripts/backup.sh`，把 backups/ 里最新的包传到新机器
2. 新机器：先按「二、一键部署」把空系统跑起来（库是空的没关系）
3. 新机器：`bash scripts/restore.sh backups/backup-<日期时间>.tar.gz`
   - 自动做：停服提示 → pg_restore 覆盖导入 → data/chunks/ 与 data/ledger/ 放回 data/ → 报告行数
4. 新机器启动服务，按「五、验收清单」逐项核对，全过才算迁移完成
5. 老机器先别删：验收通过、稳定运行后再下线

注意：restore 会覆盖新机器库里的现有数据，只对空库或明确要覆盖时执行。

## 五、验收清单（部署/迁移后逐项打勾）

- □ 服务启动日志出现 `[db] connected`（PG 必连，fail-closed）与 `world restored from chunks: N objects`，N 与老机器物体数一致
- □ `curl localhost:8080/api/time` 返回 t 在走、季节字段齐全
- □ `curl localhost:8080/api/objects` 物体数量与关键物体坐标和老机器一致
- □ 浏览器打开前端页，能看到物体、能拖动，刷新后位置还在
- □ 往库里查 meta 抽验：`psql -U xyzt -d xyzt -c "SELECT value FROM meta WHERE key='storage_schema_version';"`（应为 1）
- □ 断掉 PG 后服务拒绝启动（fail-closed，无降级开服）
- □ 重启一次服务，物体还在（证明恢复走的是 ChunkStore＋动作账本，不是内存残留）

## 六、版本与注意

- PostgreSQL 大版本不同（如 14 → 16）之间也用 dump/restore 搬，不要直接拷数据目录
- 数据库密码：旧开发库密码已于 2026-12-10 作废，原明文已从仓内全部文件清除；今后密码只经环境变量 `XYZTD_PG_CONNINFO` / `XYZTD_DB_PASS` 注入，不入仓
- 账本文件只追加：迁移时整文件搬运，不许截断、不许手工编辑
- 回滚：迁移出问题就切回老机器（老机器数据原封不动），新机器重走一遍，不在坏掉的迁移上打补丁

## 七、从 42d68e0（定版 d10ba3e 一线）迁移到方案丙（协议稿 v1.1）

现行 main（42d68e0）现状：PG 逐行表 world_objects（双精度浮点 XYZ、小数秒 t）＋文本／旧版 data/ledger.log＋内存 nextId。服务当前未做生产部署，但为确保本地测试库与未来生产库均可安全零丢数演进，执行以下可验证、可回滚的停服迁移流程。全程 PG 必需：迁移与开服均要求 PG 连通，fail-closed，降级纯账本模式已废止。

### 阶段 1：停服与全量冷备（回滚基线）
1. 停止后端服务进程，确认无写入连接
2. 执行全量冷备：`pg_dump -Fc` 导出完整 PG 库至 `backups/pre_v1_42d68e0.dump`；复制现行 `data/ledger.log` 与 `config/server.conf` 至 `backups/pre_v1_42d68e0/` 并记录 `sha256sum`

### 阶段 2：幂等 Schema 升级（不删旧表）
1. 应用新 `db/schema.sql`：创建 `tick_rate_epochs`、`daily_tick_checkpoints`、`economic_audit_log` 及索引
2. `world_objects` 保持原样不修改、不删除（作为迁移源与回滚退路）
3. 写入初始拍率纪元 `tick_rate_epochs(epoch_id=1, start_tick=0, tick_duration_ms=50, ...)`（默认 20Hz，可按 `server.conf` 配置）

### 阶段 3：离线数据搬迁工具 `xyzt-migrate-v1`
1. 时钟与 ID 高水位提取：扫描 `world_objects` 与 `data/ledger.log` 的最大 `t_sec` 与最大 `id`；换算基准节拍 `base_tick＝ceil(max_t_sec×1000／tick_duration_ms)`（保证严格不倒退）；写入 `meta`：`next_entity_id＝max_id＋1`、`last_checkpoint_tick＝base_tick`、`storage_schema_version＝1`
2. 坐标与实体搬迁（`world_objects` → `data/chunks/`）：逐行读取 `world_objects`，将双精度米 `(x, y, z)` 转为 `int64` 毫米（`llround(v×1000.0)`），拆分为 64m 块的 `ChunkKey`（`layer_depth＝0`，`parent_prefix＝0`，`chunk_morton48`）与块内 48-bit 局部 Morton 码；按 `ChunkKey` 分组，各块内按 48-bit Morton 排序并构建 0/4/8/16 bit 调色板，编码为 `ChunkBlob v1`；直接按 `ChunkKey` 无符号升序（3D Morton 序）写出初始只读冷段 `data/chunks/world_0/seg_000001.chk`（置 `cold_morton_sorted` 标志）与 `seg_000001.hint`，并原子写出 `MANIFEST`；同步生成全量 `data/chunks/entity_map.seg`（所有存量实体初始记为静态沉降态，外部 ID → 内部稠密槽位一一对应）
3. 旧账本归档与新动作账本启卷（`data/ledger.log` → `data/ledger/YYYY-MM-DD.seg`）：将历史 `data/ledger.log` 压缩封存至 `data/ledger/legacy/ledger.log.pre_v1.zst`（原文件移出热目录，避免混读）；以 `base_tick` 为起点初始化当日 `data/ledger/YYYY-MM-DD.seg`＋`.idx` 卷头，并在 PG `daily_tick_checkpoints` 写入首条基准点账行（`snapshot_tick＝base_tick`，`snapshot_hash64` 为初始冷段校验摘要）

### 阶段 4：全量一致性校验（放行门禁）
运行 `xyzt-fsck --verify-migration` 核对以下 5 项，任一项失败则中止上线：
1. `ChunkStore` 全量物体总数 ＝＝ `world_objects` 行数
2. 逐物体比对 `external_id`、`template_id` 及反算坐标误差 ＜＝1 mm
3. `MANIFEST` 与全段 `.chk`、`.hint`、`entity_map.seg` CRC-32C 100% 通过
4. `meta.next_entity_id` ＞ `max(world_objects.id)` 且 `base_tick` ＞＝ `ceil(max_t_sec×1000／tick_duration_ms)`
5. `scripts/backup.sh` 试跑通过（验证冷段硬链接快照＋小库 `pg_dump`）

### 阶段 5：上线观察、回滚预案与旧表退役
- 回滚预案：若新版本启动或运行异常，立即停服 → 切回 `42d68e0` 二进制 → `pg_restore` 或直接继续使用未动过的 `world_objects`＋恢复 `data/ledger.log`，分钟级无损回滚
- 旧表退役：新架构稳定运行过观察期（例如 7 天且完成至少一次离线校验）后，在后续独立变更中先执行 `ALTER TABLE world_objects RENAME TO world_objects_legacy_bak;`，再经 ken 确认后择机清理

## 八、生产 Docker 实况与换机（2026-12-15 实查，现行口径）

生产不是 §二的裸装形态：新加坡机以 Docker Compose 运行，§二至 §四保留为裸装备选与历史口径，不删；换机以本节为准，验收清单 §五的 8080 改读宿主机 4411。

| 项 | 现行值 |
|---|---|
| 宿主机目录 | `/srv/deploy/xyzt-backend` |
| 后端容器 / 镜像 | `xyzt-fds-game-backend` / `xyzt-fds-game-backend:latest`（compose 本地构建），`restart: unless-stopped` |
| 端口映射 | `127.0.0.1:4411 -> 8080`，只绑本机；公网经竞速服务转发，不直接对外 |
| 数据库容器 | `xyzt-postgres`（`postgres:16-alpine`），5432 只在 compose 内网，不映射宿主机端口 |
| 网络 | `xyzt-backend_default`；竞速容器 `xyzt-race-game` 同时接入此网，以容器名直连后端（账号/战绩转发） |
| 数据挂载 | `./pgdata -> /var/lib/postgresql/data`；`./data -> /app/data`；`./frontend -> /app/frontend:ro`；`./keys -> /app/keys:ro` |
| 环境变量（只登记名） | 宿主机 `.env`（600，不入仓）：`POSTGRES_PASSWORD`、`XYZTD_SERVICE_TOKEN`；compose 内注入 `XYZTD_PG_CONNINFO`（host=postgres）、`XYZTD_RSA_PRIVATE_KEY_FILE=/app/keys/rsa_private.pem`；库名/用户 `xyzt`/`xyzt` |

换机步骤：旧机停服后整目录打包 `/srv/deploy/xyzt-backend`（含 `pgdata/`、`data/`、`frontend/`、`keys/`、compose 与 Dockerfile；`.env` 与 `keys/` 单独安全传输）→ 新机装 Docker + Compose 并落位同路径 → `docker compose up -d --build` → 竞速服务 compose 的外部网 `xyzt-backend_default` 与后端地址同步改指新机 → 验收：`curl 127.0.0.1:4411/api/ping` 通、容器日志 `[db] connected`、账号表行数与旧机一致、竞速登录/战绩转发通。PG 大版本变化时改走 §六 dump/restore，不直接拷 `pgdata/`。回滚：旧机整目录与容器保留到新机验收通过，竞速转发改回旧机即回滚。

同机邻居端口（换机勿漏、勿撞）：竞速 4399-4401、kv-backup 4421、word 8009、jpcard-backend 8011、eg 18010；整机端口总表见竞速仓 `文档/部署与迁移.md`「整机端口总表」。

## 变更记录

- 2026-12-09 初版：PostgreSQL 16 一步到位落地；部署/备份/恢复三脚本与本规范建立（Muse 建，ken 定选型）
- 2026-12-10 协议稿 v1.1 落文档：新增 §七五阶段迁移计划（停服冷备、幂等扩表、xyzt-migrate-v1、5 项门禁、回滚预案、旧表退役），fail-closed 写死、降级纯账本废止；§一／§三／§四／§五按方案丙原位改口径（Muse 落，开发 v1.1 草案为准）
- 2026-12-15 新增 §八生产 Docker 实况与换机：compose 双容器、4411 映射、xyzt-postgres 内网、pgdata/data/frontend/keys 挂载、.env 变量名、竞速经 xyzt-backend_default 直连；§二至 §四标注为裸装备选（ken 令整机 Docker/端口/配置写全备一键迁移）
- 2026-12-15 补模型模板创建接口 `POST /api/buildings/templates`（管理员，落 model_templates 后热加载内存），打通 template_id 复用放置；前端建筑坐标映射导入后端 buildings
- 2026-12-15 只读拉取限流放宽：buildings/assets GET 每真实 IP 600 次/分钟独立桶（ReadPull），登录 20/分钟与通用 60/分钟不变；nginx game-8446 只读转发传 X-Forwarded-For，后端对回环/内网对端信任该头分桶
- 2026-12-15 P1 热修（开发审查 D1 id205）：ClientIpOf 改自右剥离可信代理段取真实 IP 堵伪造绕限流/锁定；模板接口补 RateLimit、version 回退 409、落库与内存同锁；QueryAll 排序后截断；模块层 SQL 下沉属阶段二 P2-1，本批标注不做
