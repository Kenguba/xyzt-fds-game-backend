# diff_性能优化 — xyzt-fds-game-backend

本仓性能差异落点（仅游戏后端：接口速度、参数登记下发、缓存对照、生成器幂等；通用规矩见 `README.md`，3D 栈见 `stack_游戏3d.md`，界面动画见 `stack_界面.md`）：
- 接口速度与缓存响应：`server/src/modules/asset/AssetModule.cpp` 提供 `GET /api/assets/manifest`（`ETag` + `Cache-Control: no-cache`，返 `manifest_etag/template_id/version/sha256/url/deps`）、`GET /api/assets/blob/`（`ETag` + `public, max-age=31536000, immutable`）、`POST /api/assets/register`；`server/src/modules/model/ModelModule.cpp` 提供 `GET /api/models`（`max-age=30`）与 `GET /api/models/manifest`（`If-None-Match` → `304` + `ETag` + `max-age=30`）；`server/src/modules/world/WorldModule.cpp` 提供 `/api/time`、`/api/objects`。
- 参数登记下发与缓存对照：`db/migration_r25_physics_and_cache_manifest.sql` 登记 `living_models`/`building_models`/`vehicle_object_models` 物理字段（`is_static/mass_kg/restitution/friction/collision_proxy/launch_threshold_mps/cog_y_m`）与 `content_hash CHAR(64)`（PostgreSQL `sha256`）。物理实值以该 SQL 正本为准，本 diff 只登记字段不写实值防过期（JSON 禁写 `Infinity`）。调参改表行升 `model_version` 与 `content_hash`，不改代码。
- 生成器幂等：`ModelModule.cpp` `POST /api/models/generate` 以 `event_key` 查 `generation_events`（重复返 `idempotent_replay: true`），落库用 `ON CONFLICT (instance_key) DO UPDATE` 与 `ON CONFLICT (event_key) DO NOTHING`；`/api/models/events`、`/api/models/ledger` 同守幂等重放。
- 服务端碰撞过滤：`server/src/core/CollisionV1.h` 跳过静态-静态配对（`is_static`），禁全表无过滤两两遍历。

## Web 前端节（本仓 `frontend/`，非 Unity 仓）

本仓 Web 3D 前端在 `frontend/pages/game.html` 与 `frontend/shared/*.js`，以下 Web 专有条文只适用本节，不硬套 xyzt-fds-game（纯 Unity 仓）：
- 代码生成模型（如 .jsd 类程序化模型）生成计算搬到后台 Worker，主线程只接收几何数据上屏；同一模型只生成一次缓存复用，同类实例化合并绘制，生成任务排队限每帧预算。
- 存储分层：`IndexedDB` 放模型几何与生成结果（LRU 淘汰）、`Cache Storage` 放静态文件与贴图（按版本失效）、`localStorage` 只放小配置与登录态。
- 空间分格（Spatial Hash Grid）粗筛只查本格＋邻 8 格，细查先平方距离早退；HUD 的 DOM 只在数值变化时写，禁止每帧逐节点 setAttribute 与带过渡样式写入触发重排重绘。
- Web 前端数值登记承接：DPR/像素比、阴影、草丛/植被密度与隐藏距离、256m 分块、建筑/汽车档位、R25 空间分格、Impostor 等数值类目在此登记，实值以 `frontend/pages/game.html` 与 `frontend/shared/*.js` 现行代码为正本，调参改代码正本并同步本节类目，不在本 diff 写死未核实数值。
