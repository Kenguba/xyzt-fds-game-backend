# xyzt-fds-game-backend

服务于游戏的完整后端。核心方法是 **XYZt**：每个物体一行账 — 编号 ＋ XYZ 坐标 ＋ 朝向 ＋ 大小 ＋ 状态 ＋ 服务器统一时间 t；服务器当总账本，客户端只通过 API 交换数据。

**命名（用户 定）：XYZt ≡ FDS（Four-Dimensional Space，四维空间）** — XYZt 是这套四维空间体系的写法，FDS 是它的英文缩写名，两者等价、指同一套体系；凡本项目及 用户 其他项目涉及这套坐标＋时间体系，统一用这两个名字。

当前进度：**模块 1 坐标与时间**已落地（世界物体增删改查、服务器时钟与季节、事件账本、PostgreSQL 快照）。后续模块按需添：账号、存档、同步、联机。

## 架构与规范（先读文档，再动代码）

- [文档/游戏开发文档/开发文档总览.md](文档/游戏开发文档/开发文档总览.md) — 本仓文档总入口与分流索引，先读它再按需进专题；全套总入口在前端仓
- [文档/游戏开发文档/ARCHITECTURE.md](文档/游戏开发文档/ARCHITECTURE.md) — 目录架构与分层规范：每层只许干什么、新模块怎么加
- [文档/游戏开发文档/API.md](文档/游戏开发文档/API.md) — 接口合同：前端与游戏只认这份形状
- [文档/游戏开发文档/DATABASE.md](文档/游戏开发文档/DATABASE.md) — 数据库选型（PostgreSQL 主库）与数据分工
- [文档/游戏开发文档/MIGRATION.md](文档/游戏开发文档/MIGRATION.md) — 一键部署、备份、换机迁移规范与验收清单
- [文档/游戏开发文档/ENVIRONMENT.md](文档/游戏开发文档/ENVIRONMENT.md) — 环境与版本清单：装了什么、什么版本，全记在这里
- [文档/游戏开发文档/无缝大世界.md](文档/游戏开发文档/无缝大世界.md) — 无缝大世界世界数据半（已正式立项，排期 P0–P5，本仓 P2/P3），客户端半在前端仓
- [文档/网盘同步.md](文档/网盘同步.md) — 网盘同步冲突口径，做网盘同步时按需加载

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
文档/游戏开发文档/ 游戏专属文档，文档/外层共用文档        frontend/  演示前端（只认 API）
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
- 密钥：`.env`（600）注入数据库密码与服务令牌；RSA 私钥 `keys/rsa_private.pem`（600，服务器生成），隐私部分已同步 ops-vault 私有仓（RSA 私钥＋生产 .env，清单见 `文档/游戏开发文档/隐私与密钥.md`）。
- 部署留名：豆包 → Docker Compose（新加坡机）

## 路由表（头文件）

仓根 README 是总路由，只写路由不塞正文。第二层、第三层各文件夹的 README 同样是该层路由，层层分流。

必须加载：进仓干活先读各规范文件夹入口 README，如 `规范/性能优化/README.md`、已有的 `规范/通用前端/README.md` 等入口。

按需加载：按需求命中才读其他文件夹下面的 md，如性能活命中本仓场景再读 `规范/性能优化/diff_性能优化.md`，没命中不读、不占 token。

关键词索引：碰撞、粗筛、细查、空间分格、扫掠防穿透、距离档位、LOD、预加载、方向预测、缓存池、Worker、.jsd 代码生成模型、阴影隔帧、HUD 节流、像素比、卡顿 → `规范/性能优化/README.md` 第七至十节，本游戏数值与待修状态 → `规范/性能优化/diff_性能优化.md`。
