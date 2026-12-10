# 环境与版本清单 — xyzt-fds-game-backend

**规矩（ken 2026-12-09 定）：装了什么、什么版本，全部记进本文件。** 任何一次安装、升级、换机部署，都要在下面登记一行；换机时先对这份清单，新机器装齐同版本再迁数据（版本对不上先处理版本，不要硬迁）。

## 当前环境（开发机，2026-12-09 实测）

| 项目 | 版本 | 说明 |
|---|---|---|
| 操作系统 | Ubuntu 24.04.5 LTS（内核 7.0.0-56-generic） | 开发机；部署机同为 Ubuntu/Debian 系即可 |
| PostgreSQL | 16.16（Ubuntu 包 16.16-0ubuntu0.24.04.1） | 主库；含 psql / pg_dump / pg_restore 全套工具 |
| libpq-dev | 16.16-0ubuntu0.24.04.1 | 后端连接 PG 的客户端库，编译必需 |
| g++ | 13.3.0 | C++23 编译器；开发 ekkasit 本机 g++ 12.2.0（Debian 12.2.0-14+deb12u1），生产镜像 gcc:14；代码暂避 std::expected/std::print/多维下标，兼容 GCC 12.2+ |
| GNU Make | 4.3 | 构建（server/Makefile） |
| git | 2.43.0 | 拉代码 |
| curl | 8.5.0 | 部署冒烟测试用 |
| libzstd-dev | 开发机 1.5.4+dfsg2-5+deb12u1 | 动作账本微批 Zstd L3 压缩，编译必需（-lzstd）；运行段装 libzstd1 |

后端第三方依赖仅系统库：libpq（PostgreSQL）、libzstd（动作账本压缩）；HTTP、JSON 解析均为手写（见 ARCHITECTURE.md）— 依赖越少，换机越简单。

## 数据库对象（2026-12-09 建）

| 对象 | 值 |
|---|---|
| 数据库 | xyzt（属主 xyzt） |
| 用户 | xyzt（开发密码见 config/server.conf，生产走环境变量） |
| 表 | world_objects / accounts / saves / meta（结构正本 db/schema.sql） |

## 安装与变更登记（只追加，不改旧行）

| 日期 | 动作 | 内容 |
|---|---|---|
| 2026-12-09 | 安装 | 本机 apt 安装 postgresql（16.16）与 libpq-dev；建 xyzt 用户与 xyzt 库；后端编译运行、全链测试与迁移演练通过（Muse 执行，ken 定选型） |
| 2026-12-10 | 重装 | 开发 VM 更换后 PostgreSQL 丢失，按本清单装回 postgresql（16.16）与 libpq-dev（16.16-0ubuntu0.24.04.1）；重建 xyzt 用户与 xyzt 库 |
| 2026-12-10 | 重装 | VM 当日再次更换后 PostgreSQL 又丢失，按本清单重装回 postgresql（16.16）与 libpq-dev（16.16-0ubuntu0.24.04.1）；重建 xyzt 用户与 xyzt 库；批次 2 项 ① 合入回归（全仓 C++23 编译、5 组单测、API 全链与重启账本重放恢复）通过 |
| 2026-12-10 | 新增依赖 | 批次 2 项 ② 动作账本微批引入 libzstd（开发机 libzstd-dev 1.5.4+dfsg2-5+deb12u1）；工具链确认：开发 g++ 12.2.0、生产镜像 gcc:14，双端 C++23 零告警 |
