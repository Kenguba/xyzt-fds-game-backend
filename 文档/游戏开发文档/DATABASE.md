# 数据库规范 — xyzt-fds-game-backend

## 一、选型结论

**主库：PostgreSQL（一步到位，不设过渡库）。** 依据有二：

- ken 自己的技术文档（tech.jpedu.asia《数据库的六边形战士 PostgreSQL》）的结论：PG 是关系型里的全能型 — 关系数据是本行，JSONB 能顶掉 MongoDB 的活，PostGIS 管地理空间，pgvector 管 AI 向量，事务与 SQL 标准最严格，一个库顶四五套
- 游戏行业共识：账号、存档、背包、好友/公会、经济这类「关系明确、要严格一致」的数据用关系型主库；实时热数据（在线状态、排行榜）将来用 Redis 承接；业界通行的是按数据分工的多库协作，不是全塞一种

**不选的**：MongoDB 不单上（存档的灵活部分由 PG 的 JSONB 承担）；SQLite 不作过渡（避免两次迁移）；MySQL 不选（复杂查询与扩展生态弱于 PG，且本项目有空间查询的远景 — XYZ 坐标与 PostGIS 天生合拍）。

## 二、数据分工（哪类数据进哪）

| 数据 | 存哪 | 为什么 |
|---|---|---|
| 账号、存档、背包、好友、经济 | PostgreSQL | 关系明确、要事务、要关联查询 |
| 存档里的灵活内容（一整包进度数据） | PostgreSQL 的 JSONB 列 | 形状会变，不值得为它单开 MongoDB |
| 世界物体「当前状态」快照 | C++ 自有 ChunkStore（data/chunks/world_<map_id>/，.chk 段＋.hint 索引＋MANIFEST） | 追加段＋Hint 索引＋pread 读块，启动时按 MANIFEST 读回内存；world_objects 表仅作迁移源、只读，退役见 MIGRATION.md §七 |
| 世界「发生过什么」（变更历史） | 动作账本 data/ledger/YYYY-MM-DD.seg＋.idx（按天分卷列式微批） | 只追加不改旧行，审计与回放的依据；旧 data/ledger.log 仅作迁移源，迁移时压缩封存 |
| 实时位置等高频变化 | 只在内存（World） | 一秒动很多次，不落库行 |
| 在线状态、排行榜、会话（将来） | Redis（联机模块时引入） | 内存级速度，天生干这个 |

## 三、表结构（正本在 db/schema.sql，启动自动应用）

- `world_objects` — 旧世界物体快照表（迁移源，只读），一行对应数据合同 Obj（id/type/x/y/z/rot/scale/state/t）；自协议稿 v1.1 起世界快照已迁入自有 ChunkStore，退役见 MIGRATION.md §七，迁移完成并过观察期前禁止 DROP
- `tick_rate_epochs` — 拍率纪元表（第 15 条）：改拍率时按纪元分段换算现实时间
- `daily_tick_checkpoints` — 每日点账表（第 15 条）：8 个定长校验字段、逻辑净宽 50 B/天
- `economic_audit_log` — 经济／交易／道具／充值不可变结果审计账（第 16 条）：UNIQUE(tick, op_id)＋BRIN(tick)＋(account_id, tick DESC)，只追加、禁 UPDATE／DELETE
- `accounts` — 账号（模块 2）：id 即身份序列号 uid（注册生成、永久不变、数据绑它），account 登录账号唯一，nickname 昵称可改，pass_hash 只存加盐哈希，status 0 正常／1 封禁，real_name／phone／id_card_hash 预留可空；第三方登录（QQ／微信等）独立成表 `third_party_bindings`（uid 硬外键，一人可绑多家）
- `saves` — 存档：account_id 外键 + slot 槽位，data 是 JSONB，GIN 索引
- `meta` — 服务器级键值，约定键：`storage_schema_version`（='1'）、`next_entity_id`（uint64 十进制串，ID 高水位）、`last_checkpoint_tick`、`last_checkpoint_crc`

## 四、必须知道的两个 PG 短板与本项目的避法

1. **高频原地更新同一行会膨胀**（MVCC 死亡元组）— 避法已写进架构：高频变化只走内存 + 追加账本，数据库只收低频的快照同步，不让任何一行被每秒狂改
2. **每个连接一个进程，连接贵** — 当前单进程单连接无感；将来多进程/高并发时在前面加 PgBouncer 连接池，属部署层调整，不改代码接口

## 五、规矩

- 只有数据层（server/src/db/）可以写 SQL；全部参数化查询，禁止字符串拼 SQL
- 改表结构 = 改 db/schema.sql（幂等写法）+ 在 MIGRATION.md 记一笔；不许只在某台机器上手改库
- 密码只存哈希；生产连接串用环境变量 XYZTD_PG_CONNINFO 注入，不进仓库

## 六、存储节省规范（六层，按收益从大到小）

1. **空间稀疏**：世界绝大部分为空，八叉树只在有内容处展开，空块不落数据；总存量按内容量算，不按世界体积算
2. **生成不存**：地形、植被、默认建筑由种子生成，只存被改动的部分；未触及区域存量为零
3. **模板复用**：重复物体只存一份模板，实例只记模板号＋位置＋朝向；禁止每实例全量存模型数据
4. **时间稀疏**：历史密度随年龄递减 — 近期全记、较老只留关键点、更老只留快照；t 方向同样远粗近细
5. **字段配比特**：比特数按值的可能性数量配给（二值 1 比特、枚举按需）；数值一律整数存（坐标整数毫米、t 整数节拍），禁止文字存数值；只存差不存全量，变化用变长整数；可推导的值（块号、速度）不存；朝向用小编码
6. **索引与归档**：索引只建在真要查的维度上（索引体积可超过数据本体）；冷数据按时间分区、排序后压缩归档（如 zstd），不占热库
7. **动静分开（附则）**：静态物体（地形、建筑、不动的物件）走八叉树分层地址；动态物体（频繁移动者）编号终身不变（编号是身份、不是位置），位置单独记在动态层；动态层结构定名「空间哈希网格」（Spatial Hash Grid）— 固定粗格＋哈希表，只登记正在动的物体，空格不占数据，跨格才更新；移动过程存轨迹段、不逐拍存点；动态层同样省字节：静止即注销（零占用）、格内序号用小整数、移动更新用差分变长整数；两层互补，查附近时两层结果合并；物体可升降层 — 动体久停则沉入静态层，静物起动则升入动态层

8. **文字与数值分开**：给人看的写文字，落库一律整数。文字按字符计费 — 一位数字 1 字节、一个英文字母 1 字节，数越长越贵；数值按规格计费（1／2／4／8 字节），与写出来有几位无关
9. **比特配给公式**：所需比特数由值的可能性数量决定（取 log2）。二值 1 比特（如性别、开关、格子有无）；8 个二值打包进 1 字节，省 8 倍；1 字节能区分 256 种可能；一条轴 2000 米、毫米精度约 200 万种可能，需 21 比特 ≈ 3 字节。比特必须攒齐打包才落地 — 硬盘与内存最小按字节取，单个比特无法单独存
10. **字段留余量**：二值字段若将来可能出现第三种状态（如未填、未知），预留 2 比特；确定永远只有两种可能的，1 比特用到底
11. **比特禁忌**：禁止把比特写成「0101」文字串存 — 每个字符 1 字节，反而贵 8 倍；比特只能以二进制位直接塞进字节
12. **八叉树地址比特账**：每往下切一层只占 3 比特；2000 米见方切到 1 米需 11 层、33 比特，切到 1 毫米需 21 层、63 比特，正好装进一个 8 字节整数。两个地址开头相同的比特越多，位置越近 — 可作附近查询的依据

**一个时空点的字节对比**（2000 米见方、毫米精度、含 t）：

| 存法 | 字节数 |
|---|---|
| 文字／JSON | 约 55 |
| 小数（三个双精度＋t） | 32 |
| 普通整数（三个 4 字节毫米整数＋t 8 字节） | 20 |
| 本规范打包（八叉树地址 8＋t 8） | 16 |

日常变化不重存整点：差分变长整数 1–2 字节记一次变化

13. **t 的存法（按节拍记、差分存、共用省）**：t 以节拍（tick）为基本单位计数 — 服务器逻辑按固定节拍推进，节拍号是整数、只增不减，管顺序与重演；节拍长用毫秒定义（如 1 节拍＝50 毫秒，即每秒 20 节拍），现实时间由节拍号换算，不另存一套墙钟（秒太粗：一秒内多次变化分不清先后；纯毫秒墙钟有漂移与同毫秒并序问题，都不作主单位）。t 跨重启连续：重启后从已存最大节拍号续上，永不倒退。省法：同一节拍内的一批事件共用一个 t，记在批头、行内不重复；相邻事件的 t 只记差值（差通常为 0 或个位数，用变长整数 1 字节上下），不逐行写全 8 字节；只有快照行与批头写全量 t。按天管理：节拍号自始连续计数、永不清零，不存「天号＋日内拍号」的双段计数，跨天不设接缝；「第几天」不单独存，由节拍号整除每日拍数算出（每日拍数＝每秒节拍数 × 86400，如每秒 20 拍即一天 1,728,000 拍）。账本按天分卷归档，每天记一行点账（本日总拍数与本日末节拍号），供重启恢复与查漏；删老数据时整天整卷地删，不逐行挑

14. **只记动作、结果靠算**：账本只记动作本身 — 第几拍、谁、发起了什么动作、带什么参数；位置、命中、躲避等结果一律不存，全部由公式从动作账推算，需要看某一时刻的世界时按账重演（回放就是把某一天的动作账从头喂给公式重演）。动作稀疏、结果稠密，记因不记果是账本能小的总源头。三条前提缺一不可：①确定性 — 计算全程用整数运算，同一本账配同一版公式，跑多少遍结果必须完全一致；②随机记账 — 掷骰、暴击等随机环节，结果或随机种子必须入账，重演时不重新掷；③公式带版本号 — 账上标明所属公式版本，公式改版后，旧账只能按其所属版本的公式重演

### 定版附则（2026-12-10 定版）

以下为存储方案经讨论与深度调研后的定版，与上列各条配套执行；与上列冲突处以本附则为准。

15. **时钟加固（补第 13 条）**：主时钟节拍号与每日卷头一律用 uint64 — uint32 在 20 拍/秒只撑 6.80 年、60 拍/秒仅 2.27 年，不够用。改拍率须维护「拍率纪元表」（哪段节拍区间用哪种拍率），换算现实时间按纪元分段算。每日点账行扩为 8 个定长校验字段、共 50 字节/天；删老卷前强制校验：更新的快照已落盘且通过校验，才许删
16. **第 14 条分流（定版）**：按业务域分流 — 经济、交易、道具、充值独立记不可变结果审计账（这类量占总量 <1%），只有纯玩法走「只记动作、结果靠算」。日内增量检查点每 30 分钟一个（可配置）；热回放窗口 30 天（可配置），窗口外的冷历史先固化成快照、再清旧卷。随机记账定版用无状态计数器哈希（开发如有反例另议）
17. **静态层定型**：64 米 Chunk 容器＋块头统一 base_t＋块内 48 比特 Morton 局部编码；块的完整身份是 ChunkKey（带父层前缀），套层时块内 6 字节零变动 — 世界放大靠加父层、不靠加宽块内地址。近邻查询＝跨块 27 邻格＋极密块内 BIGMIN。OpenVDB 只留作体素地形的扩展位，不进当前实现
18. **调色板定版**：块内模板索引用 0／4／8／16 比特字节对齐四档，不用紧打包档位，换实现简单
19. **账本格式定版**：热账本按天分卷、自定义二进制列式微批＋无字典 Zstd＋CRC32；微批攒 4,000–16,000 条再压缩落盘，只有 <8 KiB 的小块才预留 dict_id。冷归档转 Parquet。不用 RocksDB（其 LSM 写放大与本账本的只追加形态不合）
20. **存储落地定版（方案丙，2026-12-10 修订）**：世界快照与账本迁出 PostgreSQL，改存 C++ 自有 Log-Structured Chunk Store — 追加段落盘＋盘上 Hint 索引＋内存哈希索引定位、pread 读块、后台 Compaction 按 Morton 序整理（第 17 条）；读法选 pread 的立论是显式可控、避开 mmap 缺页的 SIGBUS 风险，mmap 只作只读冷扫备选（「mmap 抖动更差」一说未获实测支持，不作依据）。快照块 v1 不启用 Zstd、只留 codec 字段位（阈值自适应规则实测触发率仅 0.05%–0.10%，属闲置分支，见第 22 条）。PostgreSQL 只留账号、存档、经济审计（第 16 条）、每日点账行与拍率纪元表（第 15 条），仍用逐行表；PG 侧审计大表的时间序索引用 BRIN、不用 B-Tree — BRIN 相对 B-Tree 的体积优势须带量级引用：100 万行约 915 倍、1000 万行约 6856 倍
21. **动态层定版**：空间哈希网格＋开放寻址扁平哈希＋SoA 紧凑数组（不用 std::unordered_map 套 vector）。休眠两阶段：静止满 2.0 秒置 at_rest 位（热休眠）；满 60 秒且已脱战的，在检查点批量并入静态快照，内存只保留约 12 字节/实体的映射。轨迹分流：匀速/弹道走轨迹段，玩家走 Dead Reckoning＋误差死区 — 门限可配置（玩家 20–50 毫米、NPC 100–200 毫米），判据用 int64 平方比较、全程零浮点
22. **字节账口径定版（以下为实测值，来源：第二轮补测 bench2-20261210）**：一切字节账必须含存储税（记录头、索引、批头），不许只报裸载荷。自有 Chunk Store 每块总开销实测 63.93 字节（记录头 32＋Hint 索引 32），灌入态盘上 10.28 字节/物体。Compaction 触发阈值默认 30% 死占比（可配置）：稳态约 12.4 字节/物体、写放大（WAF）约 2.3 倍；50% 档备查 — 稳态约 16.1 字节/物体、WAF 约 1.72 倍。快照块 Zstd 不启用（见第 20 条），账本微批 Zstd 维持 — 列式微批实测约 4.3 字节/条、对行式二进制约 6.6 字节/条。PG 对照口径（同轮实测修正）：写放大总口径约 2.19 倍；膨胀 2.91 倍（慢速 churn）／4.13 倍（快速 churn），引用须带更新节奏条件。WAL 按差额计 — 世界数据迁出后 PG 侧 WAL 残量约 3.2%；WAL 是 1 GB 封顶的循环工作空间、非存量占用，不许按全额计入。方案丙对 PG 的收益排序：膨胀可控＞热路径读延迟＞WAL 残量＞Morton 尾延迟（27 邻查询 p99 好约 6.1 倍）。未注明实测来源的数字仍按模型估算对待，引用时须标注「模型估算」

23. **ChunkStore 段格式定版（协议稿 v1.1 §四，C++23／小端序／CRC-32C）**：目录 `data/chunks/entity_map.seg`＋`data/chunks/world_<map_id>/MANIFEST`＋`seg_<id>.chk`／`.hint`，按 `map_id` 物理隔离、冷世界零句柄零内存占用。`ChunkKey` 64 位写死：`[63:60] layer_depth` 4 bit（0＝顶层主世界，1..15＝递归内层，最多 16 级）｜`[59:48] parent_prefix` 12 bit（0＝顶层，1..4095＝内层容器路由前缀，分配见第 24 条）｜`[47:0] chunk_morton48` 48 bit（每轴 16 bit 有符号偏移编码，`u16＝coord＋32768`，范围 `[-32768, +32767]` 块＝每轴 4,194,304 m／约 ±2,097 km）；`map_id` 不编入 `ChunkKey`，跨世界定位用 `(map_id, chunk_key)` 二元组；Compaction 按 `ChunkKey` 无符号升序重排冷段时，同层块天然按 3D Morton 序物理连续。`MANIFEST` 总长 `32＋M*24＋8` 字节：头 32 B（magic `"XMNF"`＋version 1＋flags 0＋map_id＋segment_count＋manifest_seq＋active_hot_file_id＋header_crc32 覆盖 `[0..27]`）＋每条 24 B（file_id＋seg_type 0＝热／1＝冷＋flags＋min_base_t＋max_base_t）＋尾 8 B（entries_crc32＋footer_magic `"EMNF"`）；原子 `write＋fdatasync＋rename`＋目录 `fsync` 更新，启动校验 magic／header_crc32／精确长度／entries_crc32／footer_magic，未登记的孤立段启动清理。段头 `SegmentHeader` 32 B（magic `"XCHK"`＋version 1＋flags bit0＝1 为 Morton 序只读冷段／0 为热追加段＋map_id＋file_id＋created_tick＋reserved＋header_crc32）。记录头 `ChunkRecordHeader` 32 B（magic_flags 高 8 bit 同步魔数 `0xA5`、低 8 bit 标志 bit0＝tombstone 整块清空墓碑＋codec v1 恒写 0＝RAW、预留 1＝ZSTD＋payload_len＋chunk_key＋base_t＋crc32 覆盖 `[0..23]`＋payload＋reserved）。盘上 Hint `HintEntry` 32 B／块（chunk_key＋offset＋record_len＝32＋payload_len＋payload_len＋base_t）。单块开销＝记录头 32＋Hint 32＝64 B／块，补测 5 实测 63.93 B／块、灌入态 10.28 B／物【实测】。`ChunkBlob v1` 块载荷：头 16 B（blob_version 1＋palette_bits∈{0,4,8,16}＋flags＋object_count＋palette_count＋reserved＋openvdb_ext_offset v1 恒 0）＋调色板区 `uint32 template_ids[P]`＋SoA 物体区按 48-bit 局部 Morton 码升序：`morton48` 6N B＋`palette_idx` 按档位字节对齐（0 bit＝0 B、4 bit＝ceil(N/2) B、8 bit＝N B、16 bit＝2N B）＋`rot_scale_state` 每物 3 B（朝向 2 B 写死 yaw-only uint16，水平朝向 `[0°, 360°)` 均匀量化至 0..65535、分辨率约 0.0055°，三轴旋转特殊实体走扩展属性／模板，不扩大基础记录＋缩放／状态位 1 B）＋`delta_t_varint`（相对块头 base_t 的差分变长整数，无变化物共用 base_t、零额外开销）；典型 244 物／块纯载荷约 2.39 KiB（244×10.02 B＝2,445 B）【实测口径】。CRC 全稿统一 CRC-32C（Castagnoli，多项式 `0x1EDC6F41`），与第二轮补测原型所用 IEEE 802.3 多项式不同、功能等价；全部落盘二进制小端序、定宽整数显式序列化、无隐式填充空洞
24. **parent_prefix 分配（收敛）**：父层顺序分配＋持久化＋耗尽报错 — parent_prefix 由父层容器创建时按顺序分配并持久化保存，重启后不重复分配；顶层世界恒为 0；12 bit 域耗尽（4095 个前缀已用完）时分配失败并报错、拒绝创建新内层容器，不静默回绕、不复用已分配前缀
25. **热段滚动（收敛）**：热段滚动 256 MiB 或 30 分钟检查点周期先到为准；检查点周期内无脏块写入（热段为空）时跳过滚动、不产生空 .chk 文件
26. **补偿条目顺序（收敛）**：崩溃窗口 (b) 补偿条目按 (tick, op_id) 升序追加、重放按文件序
27. **has_delta 位图（收敛）与字节账补记**：每块头部附 has_delta 位图，每物 1 bit、共 ceil(N/8) B，标记该物相对 base_t 是否有独立 delta_t；字节账：has_delta 未含在补测 5 的 63.93 B／块内，每块另加 ceil(N/8) B（244 物／块约 +0.127 B／物，总口径约 10.41 B／物；稀疏块约 +1 B／块）
28. **动作账本微批定版（协议稿 v1.1 §4.6）**：卷头 `LedgerVolumeHeader` 32 B（magic `"XLGR"`＋version 1＋flags＋day_index＋epoch_id＋formula_version＋start_tick＋reserved＋header_crc32）；微批头 `LedgerBatchHeader` 32 B（magic_flags 高 8 bit `0xB6`＋codec 0＝RAW／1＝ZSTD_L3＋dict_id 仅 raw_len＜8192 时预留、v1 恒 0＋row_count 攒 4,000–16,000 条、停服／30 分钟检查点不足阈值亦强制 flush＋first_tick＋raw_len＋comp_len＋crc32＋reserved）；列式载荷：actor_table_count uint16＋actor_table[K] uint64（本微批去重后的外部 actor_id 局部表）＋delta_tick 写死 ZigZag＋LEB128 有符号变长整数（常规 0..63 仍占 1 B，同时合法编码负差分）＋op_id_delta 同口径＋local_actor_idx 写死微批内局部表索引 uint16（单批最多 65,535 个不同 actor_id）＋action_type uint16＋flags uint8（bit0＝requires_audit 关联 PG economic_audit_log，bit1＝is_compensation 崩溃窗口 (b) 对账补写条目）＋params_len＋params_bytes；索引文件每微批 32 B（first_tick＋last_tick＋offset＋batch_len＋row_count）。无状态计数器哈希三条硬约束回退定版白名单：仅允许 SplitMix64／固定版本 xxHash64／XXH3／Philox，明令禁止 std::hash 与 FNV-1a（SipHash-2-4 与 ChaCha8 已删除）；salt 域分离（输入按 domain_tag‖tick‖op_id‖seq 隔离）；Lemire 无偏区间映射，禁浮点取模与直接 %N
29. **审计账分流与开服门禁定版（协议稿 v1.1 §三／§6.1）**：`economic_audit_log`（audit_id BIGSERIAL 主键＋tick＋op_id＋account_id＋domain 1＝货币／2＝交易／3＝道具／4＝充值／5＝高价值世界建筑变更＋delta_amount＋item_template_id＋world_side_effect＋payload JSONB＋created_at；UNIQUE(tick, op_id)；BRIN(tick)；(account_id, tick DESC) B-Tree 保留，用途为客服／运营按账号倒序排查个人经济流水，量级 100 万行约 30–40 MiB【模型估算】，经济域占全服事件 ＜1%）；PG 审计事务提交点为经济域不可回滚点，审计账严格只追加、禁 UPDATE／DELETE。检查点 30 分钟（可配置）、热回放窗口 30 天（可配置）、Compaction 阈值默认 30% 死占比（可配置，稳态连写见第 22 条）、快照块 Zstd v1 不启用、仅留 codec 字段位、Compaction 按 ChunkKey 无符号升序（3D Morton 序）重排冷段、读路径 pread 为主、mmap 仅作只读冷扫备选、.chk 与 .hint 不一致时以 .chk 为唯一真相源（校验不通过即扫完好 .chk 全量重建 .hint 并原子 rename）。PG 不可用开服策略写死 fail-closed：PostgreSQL 必需才能开服，原「PG 连不上降级纯账本」模式随本次迁移正式废止，不再保留任何降级路径设计口子
30. **跨存储一致性与恢复定版（协议稿 v1.1 §六／§七）**：写入顺序 — 纯玩法动作（requires_audit＝0）直接顺序追加动作账本微批；含经济副作用的动作先执行 PG 事务写 economic_audit_log（含 UNIQUE(tick, op_id)、world_side_effect＝TRUE、不可变结果 payload），事务 COMMIT 即经济域不可回滚点，再向动作账本追加对应记录（requires_audit＝1、同一 (tick, op_id)），检查点推进 meta.last_checkpoint_tick。崩溃窗口 (a) 动作账本已追加但 PG 未提交：恢复期扫描 tick＞checkpoint_tick 的条目，将 requires_audit＝1 的 (tick, op_id) 批量查 PG，不存在的条目一律丢弃、不重放其世界变更；(b) PG 已提交但 Chunk／动作账本丢失：先载入最新完好检查点，重放核验通过的动作，再查 PG 中 tick＞checkpoint_tick AND world_side_effect＝TRUE 的记录，凡动作账本缺失该 (tick, op_id) 的，依 PG 审计记录的不可变结果 payload 对账补齐世界实体状态，并补写 is_compensation＝1 的补偿条目（ZigZag 有符号 delta_tick 合法编码回溯 tick），不能只靠动作重放；(c) 重复重放：恢复器维护单调已应用游标与 (tick, op_id) 去重集，PG 侧 UNIQUE 保证不重复入库，世界侧按 (tick, op_id) 幂等过滤。单文件尾截断：启动扫描热段 .chk 与当日 .seg 末尾记录，校验 magic＋payload_len＋CRC-32C，半头／半载荷垃圾尾 ftruncate 至最后完整记录边界。休眠实体二级映射 `data/chunks/entity_map.seg`：32 B 文件头（magic `"XEMP"`＋version 1＋entry_count＋base_tick＋crc32）＋按 external_id 升序的 16 B 定长条目（external_id＋internal_slot＋generation＋flags）＋每 256 条一个 16 B 锚点页目录。ID 高水位：meta.next_entity_id 按批量预留步长 1024 向 PG 推进，启动校验 next_entity_id＝max(meta.next_entity_id，块内最大 external_id＋1，动作账本最大 external_id＋1），不足先写回再开服。口径标注：30% 档稳态均值 1.21x／峰值 1.43x／约 12.44 B／物／WAF 约 2.3x 标【反推估算】，50% 档均值 1.57x／峰值 2.10x／约 16.14 B／物／WAF 1.72x 标【实测】，1 亿物高密档 10.08 B／物标【模型估算】；内存账：SoA 统一 12 B／实体，活跃 external_id→slot 扁平哈希 16 B／槽÷0.75＝21.33 B／实体（100 万活跃约 20.35 MiB，活跃常驻总计约 32.02 MiB；1 亿全活跃理论上限约 3.12 GiB），深度休眠 ≥60s 脱战实体在检查点迁出活跃哈希、落盘 entity_map.seg

**总则**：地址长短随所需精细度走、不随世界大小走；一个时空点（八叉树打包地址 8 字节＋t 8 字节）16 字节封顶（按 2000 米见方、毫米精度口径）


## 内部空间绑定分表口径

分表设计，不全塞一张表：模型实体表为既有 `buildings`；内部空间表 `interior_spaces`；空间内小模型/参数表 `interior_props`。分表理由：空间与小模型字段、查询、生命周期不同；空间要递归嵌套靠自引用 `parent_space_id`，小模型只挂空间；塞一张表会让约束与索引互相牵制，AOI 实体表 `world_entities` 也不被内部结构污染。

- `interior_spaces`：`id`（interior_space_seq 9 亿段）、`root_building_id` 冗余根建筑便于整树拉取、`parent_type`（building/space/prop）+`parent_id` 指向任意父模型、`parent_space_id` 自引用形成空间嵌空间递归链、`kind`、`template_id`、相对父级 `rel_x/y/z_mm`、`yaw_mdeg`、`scale_permille`、`params` JSONB、`owner_uid/rev/deleted_at`。
- `interior_props`：`id`（interior_prop_seq 9.1 亿段）、`space_id` 外键挂空间，其余字段同空间表。
- 防环：新建子空间父级必已存在、更新不改父级，链天然无环；子树递归 CTE 截断 64 层兜底（含 prop→space→space）。相对坐标逐层叠加，整栋挪动子级跟随。
- CHECK 收紧（schema.sql 存量幂等补约束 ck_spaces_v2/ck_props_v2/ck_roads_v2）：kind 模式、template_id≥0、rel 域、params 为 ≤4096B JSON 对象、rev/owner 域、space 父级与 parent_space_id 一致；路段非零长、宽 1000–30000mm、坐标域。
- 横滨 Y2–Y4 扩展（幂等迁移）：`road_segments` 补 `y1_mm/y2_mm/deck_h_mm(200..8000)/pier_spacing_mm(0..120000)`，扩 `kind` 含 `elevated_bridge/ramp`，约束非桥/匝道须 `y1_mm=y2_mm=0`；新增 `terrain_zones` 参数表（`formula_ver=1`、优先级索引、水域 `river/sea/harbor/pool/lake` 硬约束 `water_surface_mm - water_bed_mm >= 2000`），配套种子 `db/seed_roads.sql`、`db/seed_terrain.sql`、`db/seed_yokohama_y1.sql`。

## 人物模型与玩家角色表（2026-12-16 新增）

- `character_models`（Meta 正本）：存储全部可选主角的模型资产、脚本标识与版本、贴图/动作包、地面与飞行统一模型标识 `unified_model_key`、身高缩放及基础属性（`base_hp / move_speed / run_speed / fly_speed / jump_speed`）。幂等种子脚本见 `db/seed_characters.sql`。
- `player_characters`（Save 正本）：按 `account_id` 持久化玩家当前选角 `character_code`、世界坐标 `(pos_x, pos_y, pos_z)`、朝向 `heading`、血量 `hp / max_hp`、等级/经验 `level / exp`、外观 JSON 及 `last_seen_at`；不影响既有 `saves` 存档表。


## 统一模型体系表（R5 迁移 `db/migration_model_system.sql` + `db/seed_model_system.sql`）

- **`living_models`**：生物模型表（`player` / `npc` / `hostile_zombie_fast` / `hostile_zombie_slow` / `hostile_zombie_ability` / `animal` / `plant`），包含身高/体重/体型/血量/生命态/移速/跑速/飞速/跳速/攻防/等级/经验/AI行为，以及统一字段 `resource_manifest`、`generator_code`、`draw_spec`、`time_seed`、`change_formula`、`change_params`。
- **`building_models`**：建筑模型表，支持多分类标签 `categories TEXT[]`（`static`/`ambient`/`aging`/`destructible`/`collapsible`/`interactive`）与 4 阶段坍塌几何碰撞表 `collapse_stages`（`intact`/`cracked`/`partial`/`ruins`）。
- **`vehicle_object_models`**：载具与物体模型表，含耐久 `durability_max` 与磨损率 `wear_rate`。
- **`model_generators`** & **`generation_events`**：后端生成器注册表与按 `event_key` 唯一约束的幂等生成流水。
- **`model_instances`**：多对多应用与区域挂载实例表（同模型可被多个玩家按 `owner_uid` 隔离实例化，互不串态；同建筑/怪物按 `zone_key` 记录实时血量、坍塌阶段、损耗与挂载附件，刷新可精确还原）。
- **`model_events`**：破坏/攻击/坍塌/轰飞砸中（含 `source_zone_key`、`landing_zone_key`、`trajectory_json`、`pre_state_json`、`post_state_json`）幂等事件日志。
- **`model_ledger`**：追加式只增账本（`ledger_key UNIQUE`），记录增减量、余额、来源/去向、原因与事件引用。
