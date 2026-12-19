# 安全删除代码量 · 3D 与游戏资源栈（stack_游戏3d）

> - `role`: `stack`（仅分发含 3D/游戏资产仓：`xyzt-fds-game`、`xyzt-fds-game-backend`）
> - `spec-version`: `v2.0.0` · `source-of-truth`: `useful-all`（主源登记）/ 适用游戏双仓 · `updated`: `2026-12-19`

通用流程见同夹 `README.md`，本文件承接原 `stack_前端.md` 拆出的 3D 资源安全删除细则与 Unity/Web3D 资产核查边界。

- 模型/资源文件（`.jsd` / `.glb` / `.fbx` / `.mat` / 贴图）删除前先查登记表、Prefab/场景挂载引用与材质依赖，画质禁有损压缩凑体积，删除不许造成当面跳变。
- Unity 工程（`xyzt-fds-game`）删资产须同步处理同名 `.meta` 文件并核查 `GUID` 全仓引用（场景 `.unity`、`.prefab`、`.asset`、`.mat`）；严禁只删资源留孤儿 `.meta`。
- Web 3D 工程（`xyzt-fds-game-backend`）删 `.jsd` 或共享几何前核查 `JsdModelRegistry`、后端模型表及静态缓存版本清单，确保不会触发线上 404 或误 `dispose` 全局共享几何。
