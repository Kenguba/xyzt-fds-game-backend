# 接口规范 — xyzt-fds-game-backend

接口是全家合同：前端与游戏只认这里写的形状。改接口先改本文件。

## 通则

- 交换格式：JSON；请求体是扁平对象，响应体形状如下
- 时间 t 只有服务器能发：所有响应里的 t 都是服务器统一时钟（秒），客户端只读
- 一个物体的一行账（数据合同，全接口通用）：

| 字段 | 含义 |
|---|---|
| id | 编号，服务器分配，全场唯一 |
| type | 类型：tree / house / rock / sakura / player … |
| x / y / z | 位置 XYZ |
| rot | 朝向（度） |
| scale | 大小 |
| state | 状态：normal / withered / selected … |
| t | 最后修改的服务器时间 |

## 模块 1：坐标与时间

- `GET /api/time` → `{"t":秒,"season":0..3,"seasonName":"春|夏|秋|冬","seasonSeconds":60}`
- `GET /api/objects` → `{"t":秒,"objects":[一行账, ...]}`
- `POST /api/objects` — 建物体，body 给 type/x/y/z/rot/scale/state（可缺省），返回建好的一行账（id 与 t 由服务器盖）
- `POST /api/objects/<id>` — 增量改：body 里有什么字段改什么，其余不动；返回改后的一行账
- `DELETE /api/objects/<id>` → `{"ok":true}`；id 不存在返回 404 `{"error":"no such id"}`
- 世界写接口（上三条）须带服务令牌头 `X-Service-Token`，中间件统一鉴权，无令牌 401

## 模块 2：账号鉴权（密码加密定版见 `文档/密码加密.md`）

- `GET /api/pubkey` → `{"alg":"RSA-OAEP-256","spki":"<base64 SPKI DER>"}`；私钥未就绪 503
- `POST /api/register` body `{account, password_enc, nickname, sex}`（`sex` 可选 0/1/2，缺省 0，非法 400；`password_enc` 为 RSA-OAEP-256 密文 base64；明文 `password` 顶层字段中间件直接拒绝 400，只收密文）→ `{uid,account,nickname,sex}`；账号重复 409
- `POST /api/guest` body `{device_id}`（`device_id` 16-128 字符 `[A-Za-z0-9_.-]`；可选 `password_enc` 为 RSA-OAEP-256 加密的默认占位密码 `123456`，严禁明文 `password`；过 Credential 中间件同 IP 20/分限流）→ 按 `SHA256(IP+device_id)` 优先匹配、IP 变化按 `SHA256(device_id)` 找回原游客号，首次建号写入唯一 `guest_<12hex>` 与 `Argon2id("123456")` 哈希（昵称 `游客_<6hex>` 不含 IP/设备标识），返回 `{token,uid,account,nickname,is_guest:true,created,deletion_cancelled}`；后端/库不可用回 `503`
- `POST /api/login` body `{account, password_enc}` → `{token,uid,nickname,deletion_cancelled}`；游客未改密/未绑定前禁止密码登录（`403 guest password login disabled`）；账号/密码错 401（不区分）；连续失败 5 次锁定 5 分钟，锁定中 429 `{"error":...,"retry_after":秒}`；注销冷静期内登录成功即取消注销（`deletion_cancelled:true`）
- `POST /api/logout`（Bearer）→ `{"ok":true}`；`GET /api/me`（Bearer）→ 账号资料（含 `is_guest`）；`POST /api/profile`（Bearer）改 nickname/sex
- `POST /api/password`（Bearer，body `{old_password_enc, new_password_enc, new_account?}`，过 Credential 中间件）→ 自助改密/游客转正：验旧失败 401 且计锁定（同 IP+账号 5 次锁 5 分钟），新密码 6-256（游客转正可选传 `new_account` 绑定正式账号，重名 409）；成功换 Argon2id 哈希、置 `is_guest=0` 清除游客绑定哈希开放密码登录并撤销其余会话、保留当前令牌 → `{"ok":true,"uid":,"is_guest":false}`
- `POST /api/account/delete`（Bearer + body `{password_enc}` 重输密码，过 Credential 中间件）→ 申请自助注销：`status=2`、全部会话逻辑删除踢下线、搜索与公开战绩隐藏；7 天冷静期内重新登录即取消；满 7 天 `status=3`，账号行与 uid 留墓碑、会话/第三方绑定/存档只写 `deleted_at`、经济审计保留，全部逻辑删除、绝不物理删除；管理员不许自助注销
- `GET /api/ping` → `{"ok":true}`；`GET /api/results/mine`（Bearer）→ 我的战绩
- `GET /api/search?q=` → 账号搜索（仅按 nickname 子串或精确 uid 搜，不搜不返回登录名 `account`；q 解码后上限 64 字节超限 400；同 IP 60 次/分限流 429）；`GET /api/users/<uid>/results` → 公开战绩（同样不返回 `account`）
- `GET /api/admin/accounts?limit=&offset=`（limit 1-1000 缺省 1000、offset 缺省 0、非法 400）、`POST /api/admin/ban`（Bearer + 管理员）
- 内部接口（服务令牌头 `X-Service-Token`）：`POST /api/internal/results` 写战绩、`GET /api/internal/stats` 计数

## 中间件（进接口前统一处理，通过才放行）

- 策略位掩码可叠加（如 search = 长度校验 + IP 限流同时生效）
- 鉴权：世界写接口与内部接口只认服务令牌（环境变量注入，未配置全拒）；`GET /api/objects/<id>` 无此接口回 404，写接口 id 须纯正整数、非法 400
- 限流：注册/登录/自助注销/改密同 IP 60 秒最多 20 次、search 60 次，超限 429；可信转发（带服务令牌或回环/内网对端）才认 `X-Forwarded-For` 自右剥离可信代理段（cloudflared→nginx 的 127.0.0.1）后的真实 IP，左段伪造不认；登录失败锁定按 IP+账号复合键（5 次锁 5 分钟），攻击者锁不死他人
- 校验：明文 `password`/`old_password`/`new_password` 顶层键拒绝（合法值不误杀）；search 的 q 上限 64 字节；世界物体 type 1-64B/state 0-64B/禁控制字符/坐标有限/scale>0，非法 400
- 资源：并发连接上限 128 超限 503；Argon2id 并发上限 4 路、排队超 1.5 秒回 503 且不计锁定；整请求总超时 15 秒回 408；请求头上限 16KiB、请求体上限 1MB 超限回 413，`Content-Length` 非纯数字回 400
- 数据库：断线自动 PQreset 重连（非事务重试一次）；过期会话每小时惰性逻辑删除清理

## 模块 3：建筑与模型模板

- `POST /api/buildings/templates`（Bearer + 管理员，非管理员 403）：body `{template_id>0, version?>=1, parts:[{shape_type,cx_mm,cy_mm,cz_mm,hx_mm,hy_mm,hz_mm,yaw_mdeg?,layer?,flags?,mask?}]}`，parts 与放置接口同格式；服务端建 CubeTree、落 `model_templates`（root_side_mm 取根节点边长、tree_hash 为 cube_tree_blob 的 SHA-256）并立即热加载进内存，返回 `{ok,template_id,version,root_side_mm}`；同 template_id 重复提交为更新（通用限流 60 次/分；version 小于现行回 409 `version_rollback` 不静默回退，落库与内存热加载同锁；既有建筑保留放置时 CubeTree，改包围盒须新分配 template_id，强一致刷新属阶段二）
- `POST /api/buildings`（Bearer）：body `{map_id?,group_id?,template_id,anchor_x_mm,anchor_y_mm,anchor_z_mm,yaw_mdeg,scale_permille,parts?}`；template_id>0 复用已注册模板（未注册 404），template_id=0 须带 parts 自定义构件
- `GET /api/buildings?map_id=&cx=&cy=&cz=`：按 Chunk 查建筑（含 HOME/OVERLAP）；`GET /api/buildings?map_id=0&all=1` 一次拉全部未删除建筑（按 id 升序排序后截断上限 10000 条，超限 `truncated=true`，字段同 Chunk 查询）
- `DELETE /api/buildings/<id>`（Bearer，owner 校验）：逻辑删除
- `POST /api/assets/register`（Bearer + 管理员）：注册模型资产文件（template_id/lod/version/sha256/format），文件须预放资产目录且哈希一致

## 静态页

- `GET /` 与 `/index.html` → frontend/index.html 演示前端
- 地图页 frontend/map.html（并发拉取建筑）：生产部署在新加坡 /var/www/fdsgame-frontend/current/map.html

## 模块 6：最省存储与一位置一模型（Chunk 批准 + AOI 拉块 + 槽位差异写入）

- 统一坐标系：`world_mm = chunk_coord * 64000 + local_mm`（整数毫米）；64m Chunk 内按 4m 小格分为 16×16 槽位，`local_slot(u16) = (layer:3 << 13) | ((floor+8):5 << 8) | (gx:4 << 4) | gz:4`（`layer`: 0 建筑 / 1 家具物件 / 2 植被 / 3 街具；`floor`: `-8..+23` 含地下与地上多层）。
- `POST /api/chunks/approve`（Bearer + RateLimit）：body `{map_id?,face_id?,cx0,cz0,width,depth,op_id?}` 申请/批准连续 Chunk 矩形区间（压缩为单行区间记录，扣减 `chunk_quotas`，未批准块零存储；重叠 409、超额 403、库不可用 503）。
- `GET /api/chunks/aoi?map_id=1&face_id=0&cx=0&cz=0&radius=1&seed_mode=0`（RateLimit，`radius` 1=3×3 共 9 块 / 2=5×5 共 25 块）：返回 `format_ver:3, formula_ver:1, etag` 及每个有差异块的 `SLT3` 列式 Zstd 二进制 base64（未改块不返回、零存储）；支持 `If-None-Match` 命中回 `304`。
- `POST /api/slots/mutate`（Bearer + RateLimit）：body `{op:"put"|"replace"|"delete"|"move", op_id?, expected_rev?, map_id?, face_id?, cx, cz, layer?, floor?, gx, gz, template_id, yaw_u8?, scale_u8?, flags_u8?, span_x?, span_z?, span_y?, dst_cx?, dst_cz?, dst_floor?, dst_gx?, dst_gz?}`；强制一位置一模型（`template_id > 0`），支持多格/跨块锚点+占用引用原子事务、`expected_rev` CAS 冲突回 `409`（含当前 `rev` 与 `current_template_id`）、`op_id` 幂等去重；库不可用严格回 `503` 绝不假装已存。

## 限流口径

- 登录/注册/改密（Credential）：每真实 IP 20 次/分钟，防撞库
- 搜索与通用接口（RateLimit）：每真实 IP 60 次/分钟，防拖库
- 只读拉取（ReadPull：`GET /api/buildings`、`GET /api/assets/manifest`、`GET /api/assets/blob/*`）：每真实 IP 600 次/分钟，独立桶；真实 IP 取 X-Forwarded-For 自右剥离可信代理段后的首个非可信段（对端为回环/内网或带有效服务令牌时才信任，伪造左段与公网直连伪造均无效）


## 内部空间绑定（分表，递归嵌套）

任意模型都可有内部空间，空间里还能嵌空间，不限层数。分表：模型实体表 `buildings`、内部空间表 `interior_spaces`（自引用 `parent_space_id` 递归）、空间内小模型表 `interior_props`。坐标相对父级 `rel_x/y/z_mm` 逐层叠加，参数走 `params`。

- `GET /api/buildings/{id}/interior?map_id=0`：只读递归拉整棵子树，`spaces[]` 平铺带 `parent_type/parent_id/depth`，`props[]` 带 `space_id`，前端按 parent 组树。ReadPull 通道，公网经 nginx 只读放行须带 Authorization。
- `POST /api/buildings/{id}/spaces`、`POST /api/spaces/{id}/spaces`、`POST /api/props/{id}/spaces`：管理员在建筑/空间/小模型下建子空间；body `kind/template_id/rel_x_mm/rel_y_mm/rel_z_mm/yaw_mdeg/scale_permille/params`，带 `id` 为更新（不改父级，防环）。
- `POST /api/spaces/{id}/props`：管理员建/改空间内小模型，body 同上。
- `DELETE /api/spaces/{id}`、`DELETE /api/props/{id}`：管理员软删（`deleted_at`），不存在/已删回 404。
- 非管理员写回 403 `admin_required`；父级不存在或已软删回 404 `parent_not_found`；`params` 须为 ≤4096B JSON 对象，坏 JSON/非对象回 400 `bad_params` 不报 500。子树递归含 prop→space→space 深层。
- `GET /api/roads?map_id=0`：路网只读拉取（ReadPull），上限 1000 段；每段返回 `id/kind/x1_mm/z1_mm/x2_mm/z2_mm/width_mm/yaw_mdeg/y1_mm/y2_mm/deck_h_mm/pier_spacing_mm`（`kind` 支持 `core/outer/bridge/quay/elevated_bridge/ramp`，老平面段 `y1_mm=y2_mm=0` 向后兼容）。
- `GET /api/terrain?map_id=0`：地形与水域参数区只读拉取（ReadPull），上限 200 区，返回 `{map_id, formula_ver:1, count, zones:[...]}`，与 `server/src/core/TerrainV1.h` 全 `int64` 确定性 `TerrainY`/`EvaluateWaterState` 同口径。
- `POST /api/buildings` 水域禁放（map_id=0）：旋转后世界 AABB 与海面 x[176,476]m z[-254,86]m、河流 x[133,155]m z[-370,370]m、泳池 x[-209,-183]m z[-90.5,-77.5]m、景观湖 x[-105,-79]m z[84,104]m 任一重叠回 400 `water_placement_forbidden`（贴边相切放行，存量加载不受影响）。内部空间子树拉取 spaces/props 分别 LIMIT 2000/5000，props 只返回递归命中空间的，软删中间空间后深层 props 不泄漏；写入校验根建筑未软删。
- `GET /api/script-zones?map_id=0`：天空/程序化脚本区域映射只读拉取（ReadPull，上限 200 区，不涉及模型模板）。返回 `{map_id, count, zones:[{id, zone_key, zone_type, min_x_mm, max_x_mm, min_y_mm, max_y_mm, min_z_mm, max_z_mm, center_x_mm, center_y_mm, center_z_mm, altitude_layer, script_id, script_ver, entry_url, css_url, entry_export, sha256, load_dist_mm, unload_dist_mm, load_min_y_mm, unload_min_y_mm, priority, params}]}`，前端按 `entry_url`/`css_url`/`entry_export` 在靠近阈值内挂载脚本、超出 `unload_dist_mm` 卸载。

## 人物模型与玩家角色属性接口（2026-12-16 新增）

- `GET /api/characters`：公开只读（`Cache-Control: public, max-age=60`），返回后端 `character_models` 表全部启用主角清单（`code / name / model_asset / script_id / script_ver / textures / animations / unified_model_key / height_m / scale / base_hp / move_speed / run_speed / fly_speed / jump_speed / sort_order`）。前端选角器与基础属性均以此为正本。
- `GET /api/player/character`：需 Bearer 鉴权（同账号会话，只读本人），返回当前账号在 `player_characters` 中的角色状态（首次自动初始化为 `soldier`、满血 100、横滨出生点 `(-20, 0, 3.4)`）。
- `PUT /api/player/character`：需 Bearer 鉴权（只写本人），提交 `character_code / pos_x / pos_y / pos_z / heading / hp / level / exp / appearance`，校验 `character_code` 存在于 `character_models` 后落库持久化并返回最新状态。


## 统一模型体系接口（R5 定版）

| 方法 | 路径 | 鉴权 | 说明 |
| --- | --- | --- | --- |
| `GET` | `/api/characters` | 公开 (`Policy::ReadPull`) | 返回 `character_models` 全部启用主角名单与属性（游客与登录态均返回 HTTP 200，`Cache-Control: public, max-age=60`）。 |
| `GET` | `/api/player/character` | Bearer 会话 | 读取当前账号选角、`pos_x/y/z`、`heading`、`hp/max_hp`、`level`、`exp`、`appearance`。 |
| `PUT` | `/api/player/character` | Bearer 会话 | 持久化玩家选角、实时坐标、朝向、血量与成长进度（刷新还原依据）。 |
| `GET` | `/api/models?category=living\|building\|vehicle_object\|all` | 公开 | 返回生物/建筑/载具物体统一模型目录（含 `resource_manifest`、`generator_code`、`draw_spec`、`time_seed`、`change_formula`、`change_params`）。 |
| `POST` | `/api/models/generate` | 限流 (`Policy::RateLimit`) | 后端生成器按 `event_key` 幂等生成区域模型实例，重放同一 `event_key` 返回 `idempotent_replay: true` 且不重复建实例。 |
| `GET` | `/api/models/instances?zone_key=...&model_code=...` | 公开 | 查询区域挂载的实时模型实例（含多玩家 `owner_uid` 隔离、坍塌阶段 `collapse_stage`、残血与附件）。 |
| `POST` | `/api/models/events` | 限流 | 按 `event_key` 幂等记录攻击/破坏/坍塌/轰飞砸中(`blast_fly`/`blast_hit`)事件并推进目标 `hp`/`life_state`/`collapse_stage`。 |
| `POST` | `/api/models/ledger` | 限流 | 追加式只增账本，按 `ledger_key` 幂等记录增减量、来源/去向、原因与关联事件。 |
| `GET` | `/api/models/eval-time?model_code=...&day=...` | 公开 | 确定性时间种子 + 变化公式求值（如 `plant_sakura_tree` 季节生长、`bld_old_warehouse` 建筑风化老化）。 |
