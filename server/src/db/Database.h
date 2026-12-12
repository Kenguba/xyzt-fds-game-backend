// db/Database.h — 数据层（PostgreSQL）
//
// 全后端只有这一层碰数据库：业务模块只认结构体，不写 SQL。
// 以后换数据库（或换语言重写）只换这一层 — 接口不变，上层无感。
// 写法：全部走 PQexecParams 参数化查询（防注入 + 免手工转义）。
// 并发：HTTP 是 thread-per-connection、PGconn 只有一个，故全部方法互斥串行。
#pragma once
#include <mutex>
#include <string>
#include <vector>

#include "core/Object.h"

struct pg_conn;
typedef struct pg_conn PGconn;
struct pg_result;
typedef struct pg_result PGresult;

// 账号行（accounts 的对外形状；时间一律 epoch 秒整数，与旧前端一致）
struct AccountRecord {
    long long uid = 0;
    std::string account, nickname, passHash, realName, phone;
    int sex = 0, status = 0, isAdmin = 0;
    bool idCardSet = false;
    long long createdAt = 0, lastLoginAt = 0;  // lastLoginAt=0 表示从未登录
    long long deleteRequestedAt = 0, deletedAt = 0;  // 注销冷静期/逻辑注销时间，0=无
    long long races = 0;                       // 战绩条数（搜索时填充）
};

// 一场战绩（落 saves slot=1 的 data JSONB {"results":[...]}）
struct RaceResult {
    std::string raceIdJson;  // race_id 的 JSON 原样（数字或带引号字符串），按它幂等
    int rank = 0, lapsDone = 0, collisions = 0;
    double progress = 0;
    bool hasFinish = false;
    long long finishTimeMs = 0, createdAt = 0;  // epoch 秒
};

class Database {
public:
    ~Database();
    bool Connect(const std::string& connInfo);   // 失败只降级（账本模式），不退出
    bool Connected() const { std::lock_guard<std::mutex> g(mu_); return conn_ != nullptr; }
    bool ApplySchema(const std::string& schemaPath);  // 执行 db/schema.sql（幂等）
    bool LoadObjects(std::vector<Obj>& out);     // 启动时把当前世界快照读进内存
    bool UpsertObject(const Obj& o);             // 建/改后同步快照
    bool DeleteObject(long id);
    std::string LastError() const;

    // ---- 账号模块 ----
    // 注册：1 成功（out 已填）/ 0 账号重复 / -1 数据库错误
    int RegisterAccount(const std::string& account, const std::string& nickname,
                        const std::string& passHash, int sex, AccountRecord& out);
    bool FindAccountByName(const std::string& account, AccountRecord& out);
    bool FindAccountByUid(long long uid, AccountRecord& out);
    bool TouchLastLogin(long long uid);
    bool UpdatePassHash(long long uid, const std::string& passHash);  // 旧哈希登录后重哈希写回
    // 自助改密：同事务换哈希 + 逻辑删除其余会话（保留当前令牌）；三态同下
    int ChangePassword(long long uid, const std::string& passHash, const std::string& keepTokenHash);
    // 以下状态写统一三态：1 成功 / 0 状态不满足 / -1 数据库错误
    int UpdateProfile(long long uid, const std::string& nickname, int sex);
    bool SearchAccounts(const std::string& q, std::vector<AccountRecord>& out);  // 仅昵称/精确 uid，带战绩数（不搜不暴露登录名）
    bool ListAccounts(std::vector<AccountRecord>& out, long long limit, long long offset);  // 管理员列表（分页）
    int SetAccountStatus(long long uid, int status);  // 封禁同事务逻辑删除全部会话；不许改注销中/已注销账号
    // 自助注销（ken 定版）：7 天冷静期，全部逻辑删除、绝不物理删除。
    int RequestAccountDeletion(long long uid, long long& requestedAt);  // status 0→2，逻辑删会话，requestedAt=PG 时钟
    int CancelAccountDeletion(long long uid);   // 冷静期内登录取消：status 2→0
    bool FinalizeDueAccountDeletions();          // 满 7 天：status 2→3，会话/绑定/存档写 deleted_at，审计保留
    // 会话：只存令牌的 SHA256 hex；expectPassHash 非空时原子校验密码哈希未被并发改密替换（1/0/-1）
    int CreateSession(const std::string& tokenHash, long long uid, long long expiresEpoch,
                      const std::string& expectPassHash = {});
    bool FindSessionUid(const std::string& tokenHash, long long& uidOut);
    bool DeleteSession(const std::string& tokenHash);
    // 战绩：按 race_id 幂等追加；查询倒序最近 50
    int AddRaceResult(long long uid, const RaceResult& r);  // 0=未落库（注销中/存档已逻辑删）
    bool GetRaceResults(long long uid, std::vector<RaceResult>& out);
    bool Stats(long long& accounts, long long& results);

private:
    PGconn* conn_ = nullptr;
    std::string connInfo_;            // 断线 PQreset 重连用
    long long lastSessionSweep_ = 0;  // 过期会话惰性清理节流（每小时）
    bool inTx_ = false;               // 事务态：断线绝不重连重试（防 PQTRANS_UNKNOWN 自动提交）
    mutable std::mutex mu_;
    bool EnsureConn();  // 持锁调用：连接坏了 PQreset 重连
    bool BeginTx();
    int EndTx(int rc);
    // 以下均须持锁调用。Query 成功返回结果集（调用方 PQclear），失败返回 nullptr 并打日志。
    PGresult* Query(const char* sql, const std::vector<std::string>& vals);
    bool ExecOk(const char* sql, const std::vector<std::string>& vals);
    bool FindAccount(const char* where, const std::string& key, AccountRecord& out);
};
