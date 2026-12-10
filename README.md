# xyzt-fds-game-backend

服务于游戏的完整后端（私有仓库）。核心方法是 **XYZt**：每个物体一行账 — 编号 ＋ XYZ 坐标 ＋ 朝向 ＋ 大小 ＋ 状态 ＋ 服务器统一时间 t；服务器当总账本，客户端只通过 API 交换数据。

**命名（ken 定）：XYZt ≡ FDS（Four-Dimensional Space，四维空间）** — XYZt 是这套四维空间体系的写法，FDS 是它的英文缩写名，两者等价、指同一套体系；凡本项目及 ken 其他项目涉及这套坐标＋时间体系，统一用这两个名字。

当前进度：**模块 1 坐标与时间**已落地（世界物体增删改查、服务器时钟与季节、事件账本、PostgreSQL 快照）。后续模块按需添：账号、存档、同步、联机。

## 架构与规范（先读文档，再动代码）

- [文档/ARCHITECTURE.md](文档/ARCHITECTURE.md) — 目录架构与分层规范：每层只许干什么、新模块怎么加
- [文档/API.md](文档/API.md) — 接口合同：前端与游戏只认这份形状
- [文档/DATABASE.md](文档/DATABASE.md) — 数据库选型（PostgreSQL 主库）与数据分工
- [文档/MIGRATION.md](文档/MIGRATION.md) — 一键部署、备份、换机迁移规范与验收清单
- [文档/ENVIRONMENT.md](文档/ENVIRONMENT.md) — 环境与版本清单：装了什么、什么版本，全记在这里
- **网盘同步冲突**：GitHub 仓库是正本、网盘是副本，两边成对同步，仓库独有的补进网盘，网盘独有的列清单待定、不擅自删；冲突比内容不比时间，时间只作线索：逐个比对两边实际内容，并查 git 历史谱系判定谁是后继版本；网盘时间较新不等于内容较新，旧内容重传、删除后恢复、换行符差异都是假新，以仓库版为准；只有网盘内容确为后继真新才以网盘版为准并同步回仓库；同步后逐文件回读核对一致

## 快速开始

一键部署（新机器，含装 PostgreSQL、建库、编译）：

```bash
sudo bash scripts/deploy.sh
./server/xyzt-server config/server.conf
```

手动编译运行：

```bash
make -C server run     # 需要本机已有 PostgreSQL 且 config/server.conf 连接串可用
```

打开前端：浏览器访问 `http://localhost:8080/`

## 目录速览

```
config/    运行配置        db/        建表脚本（结构正本）
文档/      规范文档        frontend/  演示前端（只认 API）
scripts/   部署/备份/恢复  server/    C++23 后端（分层见 ARCHITECTURE.md）
data/      运行数据（账本，不进仓库）
```

## 技术要点

- C++23 单可执行文件，手写 HTTP 与单趟零拷贝 JSON 解析，不引第三方框架 — 图的是解析快、掌控到底
- PostgreSQL 16 主库（libpq 参数化查询）；内存管实时、账本记历史、数据库存快照，三者分工见 DATABASE.md
- 服务器是唯一时钟：t 只由服务器发，季节由 t 推导

## 生产部署（2026-12-10）
- 新加坡机 Docker Compose：`/srv/deploy/xyzt-backend`，后端容器 `xyzt-fds-game-backend`（127.0.0.1:4411→8080）+ PostgreSQL 16 容器 `xyzt-postgres`（内网，不映射宿主机端口），数据宿主机挂载 `pgdata/`、`data/`，前端只读挂载。
- 账号/战绩已接双人赛道竞速：竞速服务经 compose 外部网络 `xyzt-backend_default` 容器名直连后端，账号与战绩落 PostgreSQL accounts/saves，比赛房间与回放仍在竞速服务。
- 密钥：`.env`（600）注入数据库密码与服务令牌；RSA 私钥 `keys/rsa_private.pem`（600，服务器生成），隐私部分已同步 ops-vault 私有仓（RSA 私钥＋生产 .env，清单见 `文档/隐私与密钥.md`）。
- 部署留名：豆包 → Docker Compose（新加坡机）
