# xyzt-fds-game-backend 规范总路由

> 向上锚点：[`../AGENTS.md`](../AGENTS.md)（P0/P1 通用红线）· [`../README.md`](../README.md)（仓根导航与 `pages/game.html` 主入口红线）。
> 停手与省 token 规则：下钻最多 1 支 1 层；上冒最多 1 层；横向 `hop<=1`；总跳 `<=3`；按 `path+blob SHA8` 去重；`>5KB` 切片禁整读。

| 索引词汇 | 文件全名 | 类别 | 技术栈 | 适用范围 | 必读/按需 | 方向 | 目标路径与停手 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 多 Agent、派子 Agent、效率评估 | [`协作与效率/README.md`](协作与效率/README.md) | 通用 | 跨技术栈 | 七仓逐字同步（`diff`：无） | 多 Agent 必读 | 向下 | `规范/协作与效率/README.md`（单 Agent 禁读） |
| 删代码、SQL、`.jsd` 模型清理 | [`安全删除代码量/README.md`](安全删除代码量/README.md) | 通用 | C++ / SQL / Web 3D | 配套 `stack_前端.md`/`stack_后端.md`/`stack_游戏3d.md` | 删改必读 | 向下 | `规范/安全删除代码量/README.md`（非删禁读） |
| 全仓审查优化、进行性能优化、执行性能优化 | [`全仓审查优化/README.md`](全仓审查优化/README.md) | 通用 | C++ / Web 3D | +`stack_后端/游戏3d`（`diff`：无） | 触发句必读 | 向下 | `规范/全仓审查优化/README.md`（单点小改禁读） |
| LOD、Impostor、Worker、碰撞、阴影、缓存 | [`性能优化/README.md`](性能优化/README.md) | 通用 | C++ / Web 3D | 配套 `stack_游戏3d.md` + `stack_界面.md` + `diff_性能优化.md` | 改性能必读 | 向下 | `规范/性能优化/README.md`（纯文档禁读） |
| 前端令牌、字阶、动效、多语言 | [`统一风格style/README.md`](统一风格style/README.md) | 通用 | Web 3D UI | 含 4 份子表 + `diff_多语言风格.md`（`diff_差异化风格`：无） | 改 UI 必读 | 向下 | `规范/统一风格style/README.md`（纯 C++/SQL 禁读） |
| 网盘同步、限流、七镜像 | [`网盘同步/README.md`](网盘同步/README.md) | 通用 | 跨技术栈 | 七仓同步（`diff`：无） | 同步必读 | 向下 | `规范/网盘同步/README.md`（非同步禁读） |
| 分层、策略、中间件、设计模型、设计模式、不用审批、自己定设计、冗余代码、重写父类、过度防御、工厂、状态机 | [`设计模型/README.md`](设计模型/README.md) | 通用 | C++ / Web | 配套 `diff_设计模型.md`+stack两份 | 新增/重构按需 | 向下 | `规范/设计模型/README.md`（一次性小改禁读） |
| 搜索框、光标、视觉中心 | [`搜索框统一风格.md`](搜索框统一风格.md) | 通用 | Web/Android | 全部搜索框统一风格 | 改搜索必读 | 向下 | `规范/搜索框统一风格.md`（即停） |
