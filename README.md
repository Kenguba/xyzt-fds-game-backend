# xyzt-fds-game-backend

> 入口：先读根 [`AGENTS.md`](AGENTS.md)（P0/P1 红线），再按本页导航按需加载；本页只做导航不塞规范正文。
> **XYZt ≡ FDS（Four-Dimensional Space）** 游戏后端（C++23 + PostgreSQL）与 Web 3D 演示前端（`frontend/`）。快速启动：`sudo bash scripts/deploy.sh` 或 `make -C server run`。

## 一、必读 / 成对加载（命中任务时）

| 入口 | 触发条件 / 关键词 | 配套 `stack_` / `diff_` | 明确禁读 |
| --- | --- | --- | --- |
| [`文档/游戏开发文档/开发文档总览.md`](文档/游戏开发文档/开发文档总览.md) | 架构、API、DB、迁移、环境与无缝大世界 | 单仓专属·定版不迁 | 无关专题禁通读 |
| [`规范/安全删除代码量/README.md`](规范/安全删除代码量/README.md) | 删代码、SQL、`.jsd` 模型 | `stack_前端.md` / `stack_后端.md` / `stack_游戏3d.md` | 非删除任务禁读 |
| [`规范/性能优化/README.md`](规范/性能优化/README.md) | LOD、Worker、碰撞、阴影、缓存 | `stack_游戏3d.md` + `stack_界面.md` + `diff_性能优化.md` | 纯文档禁读 |
| [`规范/统一风格style/README.md`](规范/统一风格style/README.md) | 前端令牌、字阶、动效 | `diff_多语言风格.md`（`diff_差异化风格`：无） | 纯 C++/SQL 禁读 |
| [`规范/设计模型/README.md`](规范/设计模型/README.md) | 分层、策略、中间件 | `diff_设计模型.md` | 一次性小改禁读 |
| [`规范/网盘同步/README.md`](规范/网盘同步/README.md) | 同步/网盘/限流/待同步 | `diff`：无 | 非同步禁读 |

## 二、按需入口与目录

| 入口 | 说明 | 明确禁读 |
| --- | --- | --- |
| [`文档/README.md`](文档/README.md) | 通用文档/科普与 `密码加密-本仓实现.md` | 未命中禁读 |
| [`仓根目录地图.md`](仓根目录地图.md) | `server/` / `frontend/` / `db/` / `scripts/` / `config/` | 查结构时读 |

## 本仓空壳 `diff_` 归档登记（批 1 · 明示 `diff：无`）

> 以下 2 份 `规范/` 下 `diff_` 文件经核验无实质本仓差异，已归档至 `文档/删除归档/` 并在原位留指针；未列出或日后新增实质条目的主题仍按「正本 + `diff_` 成对读取」执行：
- **diff：无（已归档）**：`统一风格style/diff_差异化风格.md`
