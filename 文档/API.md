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

## 静态页

- `GET /` 与 `/index.html` → frontend/index.html 演示前端
