#include "db/Database.h"

#include <libpq-fe.h>

#include <cmath>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "util/Json.h"

Database::~Database() { if (conn_) PQfinish(conn_); }

std::string Database::LastError() const {
    std::lock_guard<std::mutex> g(mu_);
    return conn_ ? PQerrorMessage(conn_) : "not connected";
}

bool Database::Connect(const std::string& connInfo) {
    std::lock_guard<std::mutex> g(mu_);
    if (connInfo.empty()) return false;
    connInfo_ = connInfo;
    conn_ = PQconnectdb(connInfo.c_str());
    if (!conn_ || PQstatus(conn_) != CONNECTION_OK) {
        std::fprintf(stderr, "[db] connect failed: %s", conn_ ? PQerrorMessage(conn_) : "no conn\n");
        if (conn_) { PQfinish(conn_); conn_ = nullptr; }
        return false;
    }
    std::fprintf(stderr, "[db] connected: %s\n", PQdb(conn_));
    return true;
}

bool Database::ApplySchema(const std::string& schemaPath) {
    std::lock_guard<std::mutex> g(mu_);
    if (!EnsureConn()) return false;
    std::ifstream f(schemaPath);
    if (!f) { std::fprintf(stderr, "[db] schema file not found: %s\n", schemaPath.c_str()); return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    PGresult* r = PQexec(conn_, ss.str().c_str());
    bool ok = r && (PQresultStatus(r) == PGRES_COMMAND_OK || PQresultStatus(r) == PGRES_TUPLES_OK);
    if (!ok) std::fprintf(stderr, "[db] apply schema failed: %s", PQerrorMessage(conn_));
    if (r) PQclear(r);
    return ok;
}

static std::string D(double v) { char b[40]; std::snprintf(b, sizeof(b), "%.6f", v); return b; }

bool Database::LoadObjects(std::vector<Obj>& out) {
    std::lock_guard<std::mutex> g(mu_);
    if (!EnsureConn()) return false;
    PGresult* r = PQexec(conn_,
        "SELECT id,type,x,y,z,rot,scale,state,t FROM world_objects ORDER BY id");
    if (!r || PQresultStatus(r) != PGRES_TUPLES_OK) {
        std::fprintf(stderr, "[db] load objects failed: %s", PQerrorMessage(conn_));
        if (r) PQclear(r);
        return false;
    }
    int n = PQntuples(r);
    for (int i = 0; i < n; ++i) {
        Obj o;
        o.id = std::atol(PQgetvalue(r, i, 0));
        o.type = PQgetvalue(r, i, 1);
        o.x = std::atof(PQgetvalue(r, i, 2));
        o.y = std::atof(PQgetvalue(r, i, 3));
        o.z = std::atof(PQgetvalue(r, i, 4));
        o.rot = std::atof(PQgetvalue(r, i, 5));
        o.scale = std::atof(PQgetvalue(r, i, 6));
        o.state = PQgetvalue(r, i, 7);
        o.t = std::atof(PQgetvalue(r, i, 8));
        out.push_back(o);
    }
    PQclear(r);
    return true;
}

bool Database::UpsertObject(const Obj& o) {
    std::lock_guard<std::mutex> g(mu_);
    if (!EnsureConn()) return false;
    std::string id = std::to_string(o.id), x = D(o.x), y = D(o.y), z = D(o.z),
                rot = D(o.rot), sc = D(o.scale), t = D(o.t);
    const char* vals[9] = {id.c_str(), o.type.c_str(), x.c_str(), y.c_str(), z.c_str(),
                           rot.c_str(), sc.c_str(), o.state.c_str(), t.c_str()};
    PGresult* r = PQexecParams(conn_,
        "INSERT INTO world_objects(id,type,x,y,z,rot,scale,state,t) "
        "VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9) "
        "ON CONFLICT (id) DO UPDATE SET type=EXCLUDED.type,x=EXCLUDED.x,y=EXCLUDED.y,"
        "z=EXCLUDED.z,rot=EXCLUDED.rot,scale=EXCLUDED.scale,state=EXCLUDED.state,"
        "t=EXCLUDED.t,updated_at=now()",
        9, nullptr, vals, nullptr, nullptr, 0);
    bool ok = r && PQresultStatus(r) == PGRES_COMMAND_OK;
    if (!ok) std::fprintf(stderr, "[db] upsert failed: %s", PQerrorMessage(conn_));
    if (r) PQclear(r);
    return ok;
}

bool Database::DeleteObject(long id) {
    std::lock_guard<std::mutex> g(mu_);
    if (!EnsureConn()) return false;
    std::string s = std::to_string(id);
    const char* vals[1] = {s.c_str()};
    PGresult* r = PQexecParams(conn_, "DELETE FROM world_objects WHERE id=$1",
                               1, nullptr, vals, nullptr, nullptr, 0);
    bool ok = r && PQresultStatus(r) == PGRES_COMMAND_OK;
    if (r) PQclear(r);
    return ok;
}

// ---- 账号模块（SQL 只在本层；全部持锁串行，见 Database.h） ----

bool Database::EnsureConn() {  // 持锁调用
    if (!conn_) return false;
    if (PQstatus(conn_) == CONNECTION_OK) return true;
    std::fprintf(stderr, "[db] connection lost, PQreset reconnect\n");
    PQreset(conn_);
    if (PQstatus(conn_) != CONNECTION_OK && !connInfo_.empty()) {  // reset 不成换新连接
        PQfinish(conn_);
        conn_ = PQconnectdb(connInfo_.c_str());
    }
    inTx_ = false;
    return conn_ && PQstatus(conn_) == CONNECTION_OK;
}

bool Database::BeginTx() {
    if (!ExecOk("BEGIN", {})) return false;
    inTx_ = true;
    return true;
}

int Database::EndTx(int rc) {
    bool ok = ExecOk(rc == 1 ? "COMMIT" : "ROLLBACK", {});
    inTx_ = false;
    return (rc == 1 && !ok) ? -1 : rc;
}

PGresult* Database::Query(const char* sql, const std::vector<std::string>& vals) {
    if (!conn_) return nullptr;
    std::vector<const char*> p;
    for (auto& v : vals) p.push_back(v.c_str());
    for (int attempt = 0; attempt < 2; ++attempt) {
        PGresult* r = PQexecParams(conn_, sql, (int)p.size(), nullptr,
                                   p.empty() ? nullptr : p.data(), nullptr, nullptr, 0);
        ExecStatusType st = r ? PQresultStatus(r) : PGRES_FATAL_ERROR;
        if (st == PGRES_TUPLES_OK || st == PGRES_COMMAND_OK) return r;
        std::fprintf(stderr, "[db] query failed: %s", PQerrorMessage(conn_));
        if (r) PQclear(r);
        // 仅非事务态断线允许重连重试；事务中断线 libpq 返 PQTRANS_UNKNOWN，绝不重试防半截提交
        if (attempt == 0 && !inTx_ && PQstatus(conn_) != CONNECTION_OK &&
            PQtransactionStatus(conn_) != PQTRANS_INTRANS && EnsureConn())
            continue;
        return nullptr;
    }
    return nullptr;
}

bool Database::ExecOk(const char* sql, const std::vector<std::string>& vals) {
    PGresult* r = Query(sql, vals);
    if (r) PQclear(r);
    return r != nullptr;
}

static std::string Col(PGresult* r, int row, int col) {
    return PQgetisnull(r, row, col) ? std::string() : PQgetvalue(r, row, col);
}
static long long ColLL(PGresult* r, int row, int col) {
    return PQgetisnull(r, row, col) ? 0 : std::atoll(PQgetvalue(r, row, col));
}

// 账号列序（各查询共用）：uid,account,nickname,pass_hash,sex,status,is_admin,
// real_name,phone,id_card_set,created_epoch,last_login_epoch[,races]
static const char* kAccountCols =
    "a.id,a.account,a.nickname,a.pass_hash,a.sex,a.status,a.is_admin,"
    "a.real_name,a.phone,(a.id_card_hash IS NOT NULL),"
    "EXTRACT(EPOCH FROM a.created_at)::bigint,"
    "COALESCE(EXTRACT(EPOCH FROM a.last_login_at)::bigint,0),"
    "COALESCE(EXTRACT(EPOCH FROM a.delete_requested_at)::bigint,0),"
    "COALESCE(EXTRACT(EPOCH FROM a.deleted_at)::bigint,0)";
static AccountRecord ReadAccount(PGresult* r, int i) {
    AccountRecord a;
    a.uid = ColLL(r, i, 0);
    a.account = Col(r, i, 1);
    a.nickname = Col(r, i, 2);
    a.passHash = Col(r, i, 3);
    a.sex = (int)ColLL(r, i, 4);
    a.status = (int)ColLL(r, i, 5);
    a.isAdmin = (int)ColLL(r, i, 6);
    a.realName = Col(r, i, 7);
    a.phone = Col(r, i, 8);
    a.idCardSet = Col(r, i, 9) == "t";
    a.createdAt = ColLL(r, i, 10);
    a.lastLoginAt = ColLL(r, i, 11);
    a.deleteRequestedAt = ColLL(r, i, 12);
    a.deletedAt = ColLL(r, i, 13);
    if (PQnfields(r) > 14) a.races = ColLL(r, i, 14);
    return a;
}

int Database::RegisterAccount(const std::string& account, const std::string& nickname,
                              const std::string& passHash, int sex, AccountRecord& out) {
    std::lock_guard<std::mutex> g(mu_);
    std::string sql = std::string(
        "INSERT INTO accounts(account,nickname,pass_hash,sex) VALUES($1,$2,$3,$4) "
        "ON CONFLICT (account) DO NOTHING RETURNING ") +
        // RETURNING 无表别名，列名去前缀 a.
        "id,account,nickname,pass_hash,sex,status,is_admin,real_name,phone,"
        "(id_card_hash IS NOT NULL),EXTRACT(EPOCH FROM created_at)::bigint,"
        "COALESCE(EXTRACT(EPOCH FROM last_login_at)::bigint,0),"
        "COALESCE(EXTRACT(EPOCH FROM delete_requested_at)::bigint,0),"
        "COALESCE(EXTRACT(EPOCH FROM deleted_at)::bigint,0)";
    PGresult* r = Query(sql.c_str(), {account, nickname, passHash, std::to_string(sex)});
    if (!r) return -1;
    int n = PQntuples(r);
    if (n > 0) out = ReadAccount(r, 0);
    PQclear(r);
    return n > 0 ? 1 : 0;
}

bool Database::FindAccount(const char* where, const std::string& key, AccountRecord& out) {
    std::string sql = std::string("SELECT ") + kAccountCols + " FROM accounts a WHERE " + where;
    PGresult* r = Query(sql.c_str(), {key});
    if (!r) return false;
    bool found = PQntuples(r) > 0;
    if (found) out = ReadAccount(r, 0);
    PQclear(r);
    return found;
}
bool Database::FindAccountByName(const std::string& account, AccountRecord& out) {
    std::lock_guard<std::mutex> g(mu_);
    return FindAccount("a.account=$1", account, out);
}
bool Database::FindAccountByUid(long long uid, AccountRecord& out) {
    std::lock_guard<std::mutex> g(mu_);
    return FindAccount("a.id=$1", std::to_string(uid), out);
}
bool Database::TouchLastLogin(long long uid) {
    std::lock_guard<std::mutex> g(mu_);
    return ExecOk("UPDATE accounts SET last_login_at=now() WHERE id=$1 AND status=0",
                  {std::to_string(uid)});
}
bool Database::UpdatePassHash(long long uid, const std::string& passHash) {
    std::lock_guard<std::mutex> g(mu_);
    return ExecOk("UPDATE accounts SET pass_hash=$2 WHERE id=$1 AND status=0",
                  {std::to_string(uid), passHash});
}
int Database::ChangePassword(long long uid, const std::string& passHash,
                             const std::string& keepTokenHash) {
    std::lock_guard<std::mutex> g(mu_);
    std::string id = std::to_string(uid);
    if (!BeginTx()) return -1;
    PGresult* r = Query("UPDATE accounts SET pass_hash=$2 WHERE id=$1 AND status=0 RETURNING id",
                        {id, passHash});
    int rc = !r ? -1 : PQntuples(r) == 1 ? 1 : 0;
    if (r) PQclear(r);
    if (rc == 1 && !ExecOk("UPDATE sessions SET deleted_at=now() WHERE uid=$1 "
                           "AND token_hash<>$2 AND deleted_at IS NULL", {id, keepTokenHash}))
        rc = -1;
    return EndTx(rc);
}
int Database::UpdateProfile(long long uid, const std::string& nickname, int sex) {
    std::lock_guard<std::mutex> g(mu_);
    PGresult* r = Query("UPDATE accounts SET nickname=$2,sex=$3 WHERE id=$1 AND status=0 RETURNING id",
                        {std::to_string(uid), nickname, std::to_string(sex)});
    if (!r) return -1;
    int n = PQntuples(r);
    PQclear(r);
    return n == 1 ? 1 : 0;
}

bool Database::SearchAccounts(const std::string& q, std::vector<AccountRecord>& out) {
    std::lock_guard<std::mutex> g(mu_);
    std::string like = "%";
    for (char c : q) { if (c == '%' || c == '_' || c == '\\') like += '\\'; like += c; }
    like += '%';
    bool numeric = !q.empty() && q.size() <= 18;  // 防 bigint 溢出
    for (char c : q) if (c < '0' || c > '9') numeric = false;
    std::string sql = std::string("SELECT ") + kAccountCols +
        ",CASE WHEN jsonb_typeof(s.data->'results')='array' "
        "THEN jsonb_array_length(s.data->'results') ELSE 0 END FROM accounts a "
        "LEFT JOIN saves s ON s.account_id=a.id AND s.slot=1 AND s.deleted_at IS NULL "
        "WHERE a.status IN (0,1) AND (a.nickname ILIKE $1" +
        (numeric ? " OR a.id=$2::bigint" : "") + ") ORDER BY a.id LIMIT 50";
    PGresult* r = Query(sql.c_str(), numeric ? std::vector<std::string>{like, q}
                                             : std::vector<std::string>{like});
    if (!r) return false;
    for (int i = 0; i < PQntuples(r); ++i) out.push_back(ReadAccount(r, i));
    PQclear(r);
    return true;
}

bool Database::ListAccounts(std::vector<AccountRecord>& out, long long limit, long long offset) {
    std::lock_guard<std::mutex> g(mu_);
    std::string sql = std::string("SELECT ") + kAccountCols +
                      " FROM accounts a ORDER BY a.id LIMIT $1::bigint OFFSET $2::bigint";
    PGresult* r = Query(sql.c_str(), {std::to_string(limit), std::to_string(offset)});
    if (!r) return false;
    for (int i = 0; i < PQntuples(r); ++i) out.push_back(ReadAccount(r, i));
    PQclear(r);
    return true;
}

int Database::SetAccountStatus(long long uid, int status) {
    std::lock_guard<std::mutex> g(mu_);
    std::string id = std::to_string(uid);
    if (!BeginTx()) return -1;
    PGresult* r = Query("UPDATE accounts SET status=$2 WHERE id=$1 AND status IN (0,1) RETURNING id",
                        {id, std::to_string(status)});
    int rc = !r ? -1 : PQntuples(r) == 1 ? 1 : 0;
    if (r) PQclear(r);
    if (rc == 1 && status != 0 &&
        !ExecOk("UPDATE sessions SET deleted_at=now() WHERE uid=$1 AND deleted_at IS NULL", {id}))
        rc = -1;
    return EndTx(rc);
}

int Database::RequestAccountDeletion(long long uid, long long& requestedAt) {
    std::lock_guard<std::mutex> g(mu_);
    std::string id = std::to_string(uid);
    if (!BeginTx()) return -1;
    PGresult* r = Query(
        "UPDATE accounts SET status=2,delete_requested_at=now(),deleted_at=NULL "
        "WHERE id=$1 AND status=0 AND is_admin=0 "
        "RETURNING EXTRACT(EPOCH FROM delete_requested_at)::bigint", {id});
    int rc = !r ? -1 : PQntuples(r) == 1 ? 1 : 0;
    if (rc == 1) requestedAt = ColLL(r, 0, 0);  // 单一时钟源
    if (r) PQclear(r);
    if (rc == 1 &&
        !ExecOk("UPDATE sessions SET deleted_at=now() WHERE uid=$1 AND deleted_at IS NULL", {id}))
        rc = -1;
    return EndTx(rc);
}

int Database::CancelAccountDeletion(long long uid) {
    std::lock_guard<std::mutex> g(mu_);
    PGresult* r = Query(
        "UPDATE accounts SET status=0,delete_requested_at=NULL "
        "WHERE id=$1 AND status=2 AND delete_requested_at>now()-interval '7 days' RETURNING id",
        {std::to_string(uid)});
    if (!r) return -1;
    int n = PQntuples(r);
    PQclear(r);
    return n == 1 ? 1 : 0;
}

bool Database::FinalizeDueAccountDeletions() {
    std::lock_guard<std::mutex> g(mu_);
    // 一条语句原子完成：账号留 uid 墓碑，关联行只写 deleted_at，economic_audit_log 不动。
    return ExecOk(
        "WITH due AS (UPDATE accounts SET status=3,deleted_at=now() "
        "WHERE status=2 AND delete_requested_at<=now()-interval '7 days' RETURNING id), "
        "s AS (UPDATE sessions SET deleted_at=now() WHERE deleted_at IS NULL "
        "AND uid IN (SELECT id FROM due) RETURNING uid), "
        "b AS (UPDATE third_party_bindings SET deleted_at=now() WHERE deleted_at IS NULL "
        "AND uid IN (SELECT id FROM due) RETURNING uid), "
        "v AS (UPDATE saves SET deleted_at=now() WHERE deleted_at IS NULL "
        "AND account_id IN (SELECT id FROM due) RETURNING account_id), "
        "p AS (UPDATE pets SET deleted_at=now() WHERE deleted_at IS NULL "
        "AND owner_uid IN (SELECT id FROM due) RETURNING owner_uid), "
        "c AS (UPDATE cultivation_state SET deleted_at=now() WHERE deleted_at IS NULL "
        "AND uid IN (SELECT id FROM due) RETURNING uid) "
        "SELECT count(*) FROM due", {});
}

int Database::CreateSession(const std::string& tokenHash, long long uid, long long expiresEpoch,
                            const std::string& expectPassHash) {
    std::lock_guard<std::mutex> g(mu_);
    long long now = (long long)std::time(nullptr);
    if (now - lastSessionSweep_ >= 3600) {  // 每小时惰性逻辑删除过期会话，防僵尸行堆积
        lastSessionSweep_ = now;
        ExecOk("UPDATE sessions SET deleted_at=now() WHERE expires_at<=now() AND deleted_at IS NULL", {});
    }
    // 纯 INSERT：已逻辑删除的令牌绝不复活；带 expectPassHash 时原子防改密并发签发旧密会话
    if (expectPassHash.empty())
        return ExecOk("INSERT INTO sessions(token_hash,uid,expires_at) "
                      "VALUES($1,$2,to_timestamp($3::bigint))",
                      {tokenHash, std::to_string(uid), std::to_string(expiresEpoch)}) ? 1 : -1;
    PGresult* r = Query(
        "INSERT INTO sessions(token_hash,uid,expires_at) "
        "SELECT $1,$2::bigint,to_timestamp($3::bigint) "
        "FROM accounts WHERE id=$2::bigint AND status=0 AND pass_hash=$4 RETURNING token_hash",
        {tokenHash, std::to_string(uid), std::to_string(expiresEpoch), expectPassHash});
    if (!r) return -1;
    int n = PQntuples(r);
    PQclear(r);
    return n == 1 ? 1 : 0;
}
bool Database::FindSessionUid(const std::string& tokenHash, long long& uidOut) {
    std::lock_guard<std::mutex> g(mu_);
    PGresult* r = Query("SELECT uid FROM sessions WHERE token_hash=$1 AND expires_at>now() AND deleted_at IS NULL",
                        {tokenHash});
    if (!r) return false;
    bool found = PQntuples(r) > 0;
    if (found) uidOut = ColLL(r, 0, 0);
    PQclear(r);
    return found;
}
bool Database::DeleteSession(const std::string& tokenHash) {
    std::lock_guard<std::mutex> g(mu_);
    return ExecOk("UPDATE sessions SET deleted_at=now() WHERE token_hash=$1 AND deleted_at IS NULL",
                  {tokenHash});
}

int Database::AddRaceResult(long long uid, const RaceResult& r) {
    if (!std::isfinite(r.progress)) return -1;  // NaN/Inf 进 JSONB 会 500，入口先挡
    std::lock_guard<std::mutex> g(mu_);
    char prog[40];
    std::snprintf(prog, sizeof(prog), "%.6f", r.progress);
    std::string elem = "{\"race_id\":" + r.raceIdJson +
        ",\"rank\":" + std::to_string(r.rank) +
        ",\"laps_done\":" + std::to_string(r.lapsDone) +
        ",\"progress\":" + prog +
        ",\"finish_time_ms\":" + (r.hasFinish ? std::to_string(r.finishTimeMs) : "null") +
        ",\"collisions\":" + std::to_string(r.collisions) +
        ",\"created_at\":" + std::to_string(r.createdAt) + "}";
    // 同 race_id 已存在则原样保留（幂等）；RETURNING 验真落库，0 行绝不假报成功。
    PGresult* res = Query(
        "INSERT INTO saves(account_id,slot,data) "
        "SELECT $1::bigint,1,jsonb_build_object('results',jsonb_build_array($2::jsonb)) "
        "WHERE EXISTS(SELECT 1 FROM accounts WHERE id=$1::bigint AND status IN (0,1)) "
        "ON CONFLICT (account_id,slot) DO UPDATE SET updated_at=now(),data="
        "CASE WHEN EXISTS(SELECT 1 FROM jsonb_array_elements("
        "COALESCE(saves.data->'results','[]'::jsonb)) e WHERE e->'race_id'=$2::jsonb->'race_id') "
        "THEN saves.data "
        "ELSE jsonb_set(saves.data,'{results}',"
        "COALESCE(saves.data->'results','[]'::jsonb)||$2::jsonb) END "
        "WHERE saves.deleted_at IS NULL RETURNING account_id",
        {std::to_string(uid), elem});
    if (!res) return -1;
    int n = PQntuples(res);
    PQclear(res);
    return n == 1 ? 1 : 0;
}

bool Database::GetRaceResults(long long uid, std::vector<RaceResult>& out) {
    std::lock_guard<std::mutex> g(mu_);
    PGresult* r = Query(
        "SELECT e->'race_id',COALESCE((e->>'rank')::int,0),COALESCE((e->>'laps_done')::int,0),"
        "COALESCE((e->>'progress')::double precision,0),e->>'finish_time_ms',"
        "COALESCE((e->>'collisions')::int,0),COALESCE((e->>'created_at')::bigint,0) "
        "FROM saves s JOIN accounts a ON a.id=s.account_id AND a.status IN (0,1),"
        "jsonb_array_elements(s.data->'results') e "
        "WHERE s.account_id=$1 AND s.slot=1 AND s.deleted_at IS NULL "
        "AND jsonb_typeof(s.data->'results')='array' "
        "ORDER BY COALESCE((e->>'created_at')::bigint,0) DESC LIMIT 50",
        {std::to_string(uid)});
    if (!r) return false;
    for (int i = 0; i < PQntuples(r); ++i) {
        RaceResult x;
        x.raceIdJson = Col(r, i, 0).empty() ? "null" : Col(r, i, 0);
        x.rank = (int)ColLL(r, i, 1);
        x.lapsDone = (int)ColLL(r, i, 2);
        x.progress = std::atof(Col(r, i, 3).c_str());
        x.hasFinish = !PQgetisnull(r, i, 4);
        x.finishTimeMs = ColLL(r, i, 4);
        x.collisions = (int)ColLL(r, i, 5);
        x.createdAt = ColLL(r, i, 6);
        out.push_back(x);
    }
    PQclear(r);
    return true;
}

bool Database::Stats(long long& accounts, long long& results) {
    std::lock_guard<std::mutex> g(mu_);
    PGresult* r = Query(
        "SELECT (SELECT count(*) FROM accounts WHERE status IN (0,1)),"
        "COALESCE((SELECT sum(jsonb_array_length(s.data->'results')) FROM saves s "
        "JOIN accounts a ON a.id=s.account_id AND a.status IN (0,1) "
        "WHERE s.slot=1 AND s.deleted_at IS NULL AND jsonb_typeof(s.data->'results')='array'),0)", {});
    if (!r || PQntuples(r) == 0) { if (r) PQclear(r); return false; }
    accounts = ColLL(r, 0, 0);
    results = ColLL(r, 0, 1);
    PQclear(r);
    return true;
}
