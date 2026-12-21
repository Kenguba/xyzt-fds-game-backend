# diff_性能优化 — xyzt-fds-game-backend

本仓性能差异落点：查询与请求速度，缓存/队列合适才加，生成器幂等，缓存有上限回收不串数据，先量后改同场景对比。通用规矩见同文件夹 `README.md`（3D 细则已拆入同夹 `stack_游戏3d.md`，界面动画细则见 `stack_界面.md`），本文只写本游戏数值与待修状态。

## 本游戏现行数值（2026-12-18 实测代码）

- 像素比动态四档已随 `f979bf7` 获批上线（2.0 / P2暂停 / 1.5 / 1.0，45 帧升降级冷却），保留 `?dpr=fixed` 与 `localStorage game_dyn_dpr=0` 一键回滚。
- 阴影：移动端 512×512、半径 22m、PCFSoft（模拟器退回 BasicShadowMap），改为纹素位移 ≥1 纹素或每 3 帧 / 传送瞬切才触发刷新（`window.__shadowStats` 实测约 1/3 帧刷新率）。
- 草丛：64m 分块、每块上限 260 株、缓存 16 块，已修复淘汰块误 `dispose` 全局共享 `grassGeo`/`shrubGeo` bug，滞后显隐收紧为 160m 隐藏 / 140m 显示。
- 无限分块：256m×256m、5×5 常驻，已改全局共享几何 `InstancedMesh`（每块树木 ≤2 DrawCalls）、方向优先每帧限建 1 块、36 块 LRU 隐藏复用池。
- 建筑：开车高清半径 115m、轮廓代理到 260m；相机 far 2400、雾 520~2200；代码自设 draw call 预算 220。
- 车辆：SHUTO 车每辆 54 网格，交通约 38 辆；仪表原 54 段 SVG 每帧写 DOM，已随镂空仪表提取上线一并节流（见下）。
- 碰撞/感染遍历（2026-12-19 批 2 按源码核实，消除原“待改 vs 已落码”矛盾）：现行主入口 `frontend/pages/game.html` **已落码 R25**——`shared/world-core.js` 已实现 `WorldSpatialHashGrid(cs=4)`（L2290）、`sweptCircleVsBoxTOI`（L2310）、`applyDitherLodMaterial`（L2345）；`pages/game.html` 已实例化 `_worldGrid`（L354）并在 15 处调用 `queryRadius`/`queryCell9`/`querySegmentAABB`，阴影 `autoUpdate=false`（L478）与云安卓 `BasicShadowMap`（L481）、`Worker`（L1228）、`npc_far_dot_lod`（L3711–3716）及累加器上限 **`FIXED_DT * 2`**（L7791–7792）均已生效。⚠️ **待另立代码清理批**：旧根副本 `frontend/game.html` 仍未接入 `WorldSpatialHashGrid` 且累加器上限仍为 **`FIXED_DT * 4`**（L7296–7297）。

## 待修清单状态（2026-12-18）

- ✓ 仪表镂空＋引擎声照原版：已按原版 `index.html` `specs`/六速齿比/怠速/泄压阀/撞击/小喷、`ScriptProcessorNode` 非 HTTPS 兜底及尺寸缓存完整修复。
- ✓ 性能六件、碰撞行业分层、距离画质档位、`.jsd` Worker/0.05m 代理、L1-L4 缓存与后端清单、`veh_shuto_sedan.jsd`（`fleet design[2]` LOD2）及物理参数迁移：R25 一次性落码完毕。

## 性能设计四问本仓落位（2026-12-18）

- 可见性：建筑高清 115m、轮廓代理 260m、雾 520~2200、相机 far 2400；距离档位待落码（远模糊近清晰连续过渡）。
- 预加载：出生点周边整圈备齐再显示；驾驶/飞行按速度放大提前量；缓存池 LRU 不反复装卸待落码。
- 预计算：694 栋实例、道路标线实例化、区域数据后端下发；.jsd 生成结果缓存＋实例化、Worker 生成待落码。
- 本地存储：IndexedDB 存 .jsd 生成几何与模型结果，Cache Storage 存静态页与贴图，localStorage 只放 token 与小配置；容量/淘汰/版本失效落码时按通用第十二节对照参数执行。
- 缓存对照：后端模型表下发编号＋版本＋哈希，前端先拉清单对照本地，本地有且未变不下载、没有才下、变了原子覆盖（校验哈希后替换、失败留旧版）。

## 参数数值表（本仓，调参改后端行不改代码）

行人 70kg（e=0.10）、丧尸 75kg（e=0.10）、摩托 200kg、轿车 1500kg（e=0.30, f=0.75）、跑车 1400kg（e=0.30, f=0.78）、货车 6000kg（e=0.22）、静物 `is_static=true, mass_kg=null`（前端 `invMass=0`，JSON 不出 `Infinity`）；碰撞格 4m、物理 3×3 区块、50m 降频、100m 冻结、步长 1/60 上限 2 步；草隐藏 160m/显示 140m；像素比四档 2.0/P2暂停/1.5/1.0。

## 本仓 3D 远距优化红线（自原性能优化/README.md L43-L44 迁入）

- 远距贴图（Impostor/Billboard）：很远处先用真模型预渲染一遍生成的贴图冒充，不渲染真模型、JS 不计算不生成逻辑；近距真模型后台备好平滑换入。禁止灰模逐栋变色弹出，看到的必须已加载完整。
- 远处低频后台计算：远处人物与逻辑间歇低频间隔计算、后台偷偷算好同步，不每帧持续计算、不抢主线程；近距才全频。不许整屏降画质，近处高清不降。
