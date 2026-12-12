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
- `POST /api/register` body `{account, password_enc, nickname}`（`password_enc` 为 RSA-OAEP-256 密文 base64；明文 `password` 字段中间件直接拒绝 400，只收密文）→ `{uid,account,nickname}`；账号重复 409
- `POST /api/login` body `{account, password_enc}` → `{token,uid,nickname,deletion_cancelled}`；账号/密码错 401（不区分）；连续失败 5 次锁定 5 分钟，锁定中 429 `{"error":...,"retry_after":秒}`；注销冷静期内登录成功即取消注销（`deletion_cancelled:true`）
- `POST /api/logout`（Bearer）→ `{"ok":true}`；`GET /api/me`（Bearer）→ 账号资料；`POST /api/profile`（Bearer）改 nickname/sex
- `POST /api/account/delete`（Bearer + body `{password_enc}` 重输密码，过 Credential 中间件）→ 申请自助注销：`status=2`、全部会话逻辑删除踢下线、搜索与公开战绩隐藏；7 天冷静期内重新登录即取消；满 7 天 `status=3`，账号行与 uid 留墓碑、会话/第三方绑定/存档只写 `deleted_at`、经济审计保留，全部逻辑删除、绝不物理删除；管理员不许自助注销
- `GET /api/ping` → `{"ok":true}`；`GET /api/results/mine`（Bearer）→ 我的战绩
- `GET /api/search?q=` → 账号搜索（q 解码后上限 64 字节，超限 400）；`GET /api/users/<uid>/results` → 公开战绩
- `GET /api/admin/accounts`、`POST /api/admin/ban`（Bearer + 管理员）
- 内部接口（服务令牌头 `X-Service-Token`）：`POST /api/internal/results` 写战绩、`GET /api/internal/stats` 计数

## 中间件（进接口前统一处理，通过才放行）

- 鉴权：世界写接口与内部接口只认服务令牌（环境变量注入，未配置全拒）
- 限流：注册/登录/自助注销同 IP 60 秒最多 20 次，超限 429；可信转发（带服务令牌）才认 `X-Forwarded-For` 真实 IP
- 校验：明文 `password` 字段拒绝；search 的 q 上限 64 字节
- 资源：Argon2id 并发上限 4 路排队；socket 收发超时 10 秒；请求体上限 1MB

## 静态页

- `GET /` 与 `/index.html` → frontend/index.html 演示前端
