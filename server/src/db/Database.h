// db/Database.h — 数据层（PostgreSQL + DbRouter 分库 4A）
//
// 全后端只有这一层碰数据库：业务模块只认结构体，不写 SQL。
// 所有查询按 DbRole（Account / Save / Audit / Meta）经 DbRouter 路由；
// 零跨库 JOIN / 外键，默认单连接串下 4 角色复用同一物理连接槽。
#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "core/Object.h"
#include "db/DbRouter.h"

// 账号行（accounts 的对外形状；时间一律 epoch 秒整数，与旧前端一致）
struct AccountRecord {
    long long uid = 0;
    std::string account, nickname, passHash, realName, phone;
    int sex = 0, status = 0, isAdmin = 0, isGuest = 0;
    bool idCardSet = false;
    long long createdAt = 0, lastLoginAt = 0;  // lastLoginAt=0 表示从未登录
    long long deleteRequestedAt = 0, deletedAt = 0;  // 注销冷静期/逻辑注销时间，0=无
    long long races = 0;                       // 战绩条数（搜索时两趟回填）
};

// 一场战绩（落 saves slot=1 的 data JSONB {"results":[...]}）
struct ModelAssetRecord{int templateId=0,lod=0,version=1;std::string sha256,format,urlPath,depsJson;long long sizeBytes=0;};

struct RaceResult {
    std::string raceIdJson;  // race_id 的 JSON 原样（数字或带引号字符串），按它幂等
    int rank = 0, lapsDone = 0, collisions = 0;
    double progress = 0;
    bool hasFinish = false;
    long long finishTimeMs = 0, createdAt = 0;  // epoch 秒
};

struct CharacterModelRecord {
    std::string code, name, modelAsset, scriptId, scriptVer, texturesJson, animationsJson, unifiedModelKey, animationMountsJson;
    double heightM = 1.72, scale = 1.0, moveSpeed = 3.2, runSpeed = 6.2, flySpeed = 38.0, jumpSpeed = 6.4;
    int baseHp = 100, sortOrder = 0;
    std::string pricingTier = "paid";
    int price = 100;
};
struct PlayerCharacterRecord {
    long long accountId = 0, exp = 0;
    std::string characterCode = "soldier", appearanceJson = "{}", lastSeenAt;
    double posX = -20.0, posY = 0.0, posZ = 3.4, heading = 1.57079632679;
    int hp = 100, maxHp = 100, level = 1;
};

class Database {
public:
    ~Database() = default;
    bool Connect(const std::string& connInfo);   // 单库快捷入口（4 角色共用）
    bool Connect(const DbEndpoints& eps);        // 4A 分库入口（同串自动去重）
    bool Connected() const { return router_.AnyConnected(); }
    DbRouter& Router() { return router_; }
    const DbRouter& Router() const { return router_; }
    bool ApplySchema(const std::string& schemaPath);  // 对每个唯一物理库幂等应用 db/schema.sql
    bool LoadObjects(std::vector<Obj>& out);     // 启动时把当前世界快照读进内存（Meta）
    bool UpsertObject(const Obj& o);             // 建/改后同步快照（Meta）
    bool DeleteObject(long id);                  // 删除快照（Meta）
    // 权威 tick 启动续接：读/种 tick_rate_epochs，取 max(墙钟, meta.last_tick_hwm, max(last_settled_tick))
    uint64_t InitTickHighWaterMark(uint64_t ticksPerSec = 20);
    std::string LastError() const;

    // ---- 账号模块（DbRole::Account；战绩/存档走 DbRole::Save，零跨库 JOIN） ----
    // 注册：1 成功（out 已填）/ 0 账号重复 / -1 数据库错误
    int RegisterAccount(const std::string& account, const std::string& nickname,
                        const std::string& passHash, int sex, AccountRecord& out);
    int RegisterGuestAccount(const std::string& account, const std::string& nickname,
                             const std::string& passHash, const std::string& devHash,
                             const std::string& ipDevHash, AccountRecord& out);
    bool FindGuestByIpDevice(const std::string& ipDevHash, AccountRecord& out);
    bool FindGuestByDevice(const std::string& devHash, AccountRecord& out);
    bool UpdateGuestIpDeviceHash(long long uid, const std::string& ipDevHash);
    bool FindAccountByName(const std::string& account, AccountRecord& out);
    bool FindAccountByUid(long long uid, AccountRecord& out);
    bool TouchLastLogin(long long uid);
    bool UpdatePassHash(long long uid, const std::string& passHash);  // 旧哈希登录后重哈希写回
    // 自助改密：同事务换哈希 + 逻辑删除其余会话（保留当前令牌）；三态同下
    int ChangePassword(long long uid, const std::string& passHash, const std::string& keepTokenHash,
                       const std::string& newAccount = {});
    // 以下状态写统一三态：1 成功 / 0 状态不满足 / -1 数据库错误
    int UpdateProfile(long long uid, const std::string& nickname, int sex);
    bool SearchAccounts(const std::string& q, std::vector<AccountRecord>& out);  // 两趟：Account 查账号 + Save 批回填战绩数
    bool ListAccounts(std::vector<AccountRecord>& out, long long limit, long long offset);  // 管理员列表（分页）
    int SetAccountStatus(long long uid, int status);  // 封禁同事务逻辑删除全部会话；不许改注销中/已注销账号
    // 自助注销（ken 定版）：7 天冷静期，全部逻辑删除、绝不物理删除。
    int RequestAccountDeletion(long long uid, long long& requestedAt);  // status 0→2，逻辑删会话，requestedAt=PG 时钟
    int CancelAccountDeletion(long long uid);   // 冷静期内登录取消：status 2→0
    // 满 7 天：Account 库同事务写墓碑+sessions/bindings+outbox；Save 库幂等清 saves/pets/cultivation_state 后回写 outbox
    bool FinalizeDueAccountDeletions();
    // 会话：只存令牌的 SHA256 hex；expectPassHash 非空时原子校验密码哈希未被并发改密替换（1/0/-1）
    int CreateSession(const std::string& tokenHash, long long uid, long long expiresEpoch,
                      const std::string& expectPassHash = {});
    bool FindSessionUid(const std::string& tokenHash, long long& uidOut);
    bool DeleteSession(const std::string& tokenHash);
    // 战绩：Account 验状态 + Save 幂等追加；查询直查 Save 倒序最近 50
    int AddRaceResult(long long uid, const RaceResult& r);  // 0=未落库（注销中/存档已逻辑删）
    bool GetRaceResults(long long uid, std::vector<RaceResult>& out);
    bool UpsertModelAsset(const ModelAssetRecord& a);
    bool ListModelAssets(const std::vector<int>& tids,int lod,std::vector<ModelAssetRecord>& out);
    bool ListParcelTemplateIds(int mid,long long x0,long long x1,long long z0,long long z1,std::vector<int>& out);
    bool ListCharacterModels(std::vector<CharacterModelRecord>& out);
    bool GetOrInitPlayerCharacter(long long uid, PlayerCharacterRecord& out);
    bool ListAccountUnlockedCharacters(long long uid, std::vector<std::string>& out);
    int UnlockCharacterForAccount(long long uid, const std::string& code, int& outPrice, std::string& outTier);
    int UpsertPlayerCharacter(long long uid, PlayerCharacterRecord& io, bool isGuest = false);
    bool Stats(long long& accounts, long long& results);    // 两趟：Account 计数 + Save 战绩求和

private:
    DbRouter router_;
    std::atomic<long long> lastSessionSweep_{0};  // 过期会话惰性清理节流（每小时）
    bool FindAccount(const char* where, const std::string& key, AccountRecord& out);
};
