#include "db/Database.h"

#include <libpq-fe.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>

#include "util/Json.h"

bool Database::Connect(const std::string& connInfo) {
    DbEndpoints eps;
    eps.fallback = connInfo;
    return Connect(eps);
}

bool Database::Connect(const DbEndpoints& eps) {
    return router_.Connect(eps);
}

std::string Database::LastError() const {
    if (auto* s = router_.Route(DbRole::Account)) return s->LastError();
    if (!router_.UniqueSlots().empty()) return router_.UniqueSlots().front()->LastError();
    return "not connected";
}

bool Database::ApplySchema(const std::string& schemaPath) {
    std::ifstream f(schemaPath);
    if (!f) { std::fprintf(stderr, "[db] schema file not found: %s\n", schemaPath.c_str()); return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    std::string sql = ss.str();
    bool allOk = !router_.UniqueSlots().empty();
    for (const auto& slot : router_.UniqueSlots()) {
        std::lock_guard<std::mutex> g(slot->Mutex());
        if (!slot->ExecRaw(sql.c_str())) allOk = false;
    }
    return allOk;
}

static std::string D(double v) { char b[40]; std::snprintf(b, sizeof(b), "%.6f", v); return b; }

static std::string Col(PGresult* r, int row, int col) {
    return PQgetisnull(r, row, col) ? std::string() : PQgetvalue(r, row, col);
}
static long long ColLL(PGresult* r, int row, int col) {
    return PQgetisnull(r, row, col) ? 0 : std::atoll(PQgetvalue(r, row, col));
}
static std::string BigintArrayLiteral(const std::vector<long long>& ids) {
    std::string out = "{";
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i > 0) out += ',';
        out += std::to_string(ids[i]);
    }
    out += '}';
    return out;
}

bool Database::LoadObjects(std::vector<Obj>& out) {
    auto* slot = router_.Route(DbRole::Meta);
    if (!slot) return false;
    std::lock_guard<std::mutex> g(slot->Mutex());
    PGresult* r = slot->Query(
        "SELECT id,type,x,y,z,rot,scale,state,t FROM world_objects ORDER BY id", {});
    if (!r) return false;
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
    auto* slot = router_.Route(DbRole::Meta);
    if (!slot) return false;
    std::lock_guard<std::mutex> g(slot->Mutex());
    return slot->ExecOk(
        "INSERT INTO world_objects(id,type,x,y,z,rot,scale,state,t) "
        "VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9) "
        "ON CONFLICT (id) DO UPDATE SET type=EXCLUDED.type,x=EXCLUDED.x,y=EXCLUDED.y,"
        "z=EXCLUDED.z,rot=EXCLUDED.rot,scale=EXCLUDED.scale,state=EXCLUDED.state,"
        "t=EXCLUDED.t,updated_at=now()",
        {std::to_string(o.id), o.type, D(o.x), D(o.y), D(o.z),
         D(o.rot), D(o.scale), o.state, D(o.t)});
}

bool Database::DeleteObject(long id) {
    auto* slot = router_.Route(DbRole::Meta);
    if (!slot) return false;
    std::lock_guard<std::mutex> g(slot->Mutex());
    return slot->ExecOk("DELETE FROM world_objects WHERE id=$1", {std::to_string(id)});
}

uint64_t Database::InitTickHighWaterMark(uint64_t ticksPerSec) {
    if (ticksPerSec == 0) ticksPerSec = 20;
    const uint64_t nowMs = static_cast<uint64_t>(std::time(nullptr)) * 1000ULL;
    const uint64_t tickMs = std::max<uint64_t>(1, 1000ULL / ticksPerSec);
    uint64_t hwm = nowMs / tickMs;

    if (auto* meta = router_.Route(DbRole::Meta)) {
        std::lock_guard<std::mutex> g(meta->Mutex());
        meta->ExecOk(
            "INSERT INTO tick_rate_epochs(epoch_id,start_tick,tick_duration_ms,started_at_ms,note) "
            "VALUES(1,0,$1::int,$2::bigint,'default 20Hz') ON CONFLICT (epoch_id) DO NOTHING",
            {std::to_string(tickMs), std::to_string(nowMs)});
        if (PGresult* r = meta->Query(
                "SELECT start_tick,tick_duration_ms,started_at_ms FROM tick_rate_epochs "
                "ORDER BY epoch_id DESC LIMIT 1", {})) {
            if (PQntuples(r) > 0) {
                long long startTick = ColLL(r, 0, 0);
                long long durMs = std::max<long long>(1, ColLL(r, 0, 1));
                long long startedMs = ColLL(r, 0, 2);
                long long diffMs = static_cast<long long>(nowMs) - startedMs;
                if (diffMs > 0) {
                    uint64_t wallTick = static_cast<uint64_t>(startTick) +
                                        static_cast<uint64_t>(diffMs / durMs);
                    if (wallTick > hwm) hwm = wallTick;
                }
            }
            PQclear(r);
        }
        if (PGresult* r = meta->Query("SELECT value FROM meta WHERE key='last_tick_hwm'", {})) {
            if (PQntuples(r) > 0) {
                int64_t v = 0;
                if (FlatJson::StrictInt64(Col(r, 0, 0), v) && v > 0)
                    hwm = std::max(hwm, static_cast<uint64_t>(v));
            }
            PQclear(r);
        }
    }
    if (auto* save = router_.Route(DbRole::Save)) {
        std::lock_guard<std::mutex> g(save->Mutex());
        if (PGresult* r = save->Query(
                "SELECT COALESCE(MAX(last_settled_tick),0) FROM cultivation_state", {})) {
            if (PQntuples(r) > 0) {
                long long v = ColLL(r, 0, 0);
                if (v > 0) hwm = std::max(hwm, static_cast<uint64_t>(v));
            }
            PQclear(r);
        }
    }
    if (auto* meta = router_.Route(DbRole::Meta)) {
        std::lock_guard<std::mutex> g(meta->Mutex());
        meta->ExecOk(
            "INSERT INTO meta(key,value) VALUES('last_tick_hwm',$1) "
            "ON CONFLICT (key) DO UPDATE SET value=EXCLUDED.value",
            {std::to_string(hwm)});
    }
    return hwm;
}

// ---- 账号模块（Account 域；存档/战绩经 Save 域，零跨库 JOIN） ----

static const char* kAccountCols =
    "a.id,a.account,a.nickname,a.pass_hash,a.sex,a.status,a.is_admin,a.is_guest,"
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
    a.isGuest = (int)ColLL(r, i, 7);
    a.realName = Col(r, i, 8);
    a.phone = Col(r, i, 9);
    a.idCardSet = Col(r, i, 10) == "t";
    a.createdAt = ColLL(r, i, 11);
    a.lastLoginAt = ColLL(r, i, 12);
    a.deleteRequestedAt = ColLL(r, i, 13);
    a.deletedAt = ColLL(r, i, 14);
    if (PQnfields(r) > 15) a.races = ColLL(r, i, 15);
    return a;
}

int Database::RegisterAccount(const std::string& account, const std::string& nickname,
                              const std::string& passHash, int sex, AccountRecord& out) {
    auto* slot = router_.Route(DbRole::Account);
    if (!slot) return -1;
    std::lock_guard<std::mutex> g(slot->Mutex());
    std::string sql = std::string(
        "INSERT INTO accounts(account,nickname,pass_hash,sex) VALUES($1,$2,$3,$4) "
        "ON CONFLICT (account) DO NOTHING RETURNING ") +
        "id,account,nickname,pass_hash,sex,status,is_admin,is_guest,real_name,phone,"
        "(id_card_hash IS NOT NULL),EXTRACT(EPOCH FROM created_at)::bigint,"
        "COALESCE(EXTRACT(EPOCH FROM last_login_at)::bigint,0),"
        "COALESCE(EXTRACT(EPOCH FROM delete_requested_at)::bigint,0),"
        "COALESCE(EXTRACT(EPOCH FROM deleted_at)::bigint,0)";
    PGresult* r = slot->Query(sql.c_str(), {account, nickname, passHash, std::to_string(sex)});
    if (!r) return -1;
    int n = PQntuples(r);
    if (n > 0) out = ReadAccount(r, 0);
    PQclear(r);
    return n > 0 ? 1 : 0;
}

bool Database::FindAccount(const char* where, const std::string& key, AccountRecord& out) {
    auto* slot = router_.Route(DbRole::Account);
    if (!slot) return false;
    std::lock_guard<std::mutex> g(slot->Mutex());
    std::string sql = std::string("SELECT ") + kAccountCols + " FROM accounts a WHERE " + where;
    PGresult* r = slot->Query(sql.c_str(), {key});
    if (!r) return false;
    bool found = PQntuples(r) > 0;
    if (found) out = ReadAccount(r, 0);
    PQclear(r);
    return found;
}
bool Database::FindAccountByName(const std::string& account, AccountRecord& out) {
    return FindAccount("a.account=$1", account, out);
}
bool Database::FindAccountByUid(long long uid, AccountRecord& out) {
    return FindAccount("a.id=$1", std::to_string(uid), out);
}
int Database::RegisterGuestAccount(const std::string& account, const std::string& nickname,
                                   const std::string& passHash, const std::string& devHash,
                                   const std::string& ipDevHash, AccountRecord& out) {
    auto* slot = router_.Route(DbRole::Account);
    if (!slot) return -1;
    std::lock_guard<std::mutex> g(slot->Mutex());
    std::string sql = std::string(
        "INSERT INTO accounts(account,nickname,pass_hash,sex,is_guest,guest_device_hash,guest_ip_device_hash) "
        "VALUES($1,$2,$3,0,1,$4,$5) ON CONFLICT DO NOTHING RETURNING ") +
        "id,account,nickname,pass_hash,sex,status,is_admin,is_guest,real_name,phone,"
        "(id_card_hash IS NOT NULL),EXTRACT(EPOCH FROM created_at)::bigint,"
        "COALESCE(EXTRACT(EPOCH FROM last_login_at)::bigint,0),"
        "COALESCE(EXTRACT(EPOCH FROM delete_requested_at)::bigint,0),"
        "COALESCE(EXTRACT(EPOCH FROM deleted_at)::bigint,0)";
    PGresult* r = slot->Query(sql.c_str(), {account, nickname, passHash, devHash, ipDevHash});
    if (!r) return -1;
    int n = PQntuples(r);
    if (n > 0) out = ReadAccount(r, 0);
    PQclear(r);
    return n > 0 ? 1 : 0;
}
bool Database::FindGuestByIpDevice(const std::string& ipDevHash, AccountRecord& out) {
    return FindAccount("a.guest_ip_device_hash=$1 AND a.is_guest=1", ipDevHash, out);
}
bool Database::FindGuestByDevice(const std::string& devHash, AccountRecord& out) {
    return FindAccount("a.guest_device_hash=$1 AND a.is_guest=1", devHash, out);
}
bool Database::UpdateGuestIpDeviceHash(long long uid, const std::string& ipDevHash) {
    auto* slot = router_.Route(DbRole::Account, static_cast<uint64_t>(uid));
    if (!slot) return false;
    std::lock_guard<std::mutex> g(slot->Mutex());
    return slot->ExecOk("UPDATE accounts SET guest_ip_device_hash=$2 WHERE id=$1 AND is_guest=1",
                        {std::to_string(uid), ipDevHash});
}
bool Database::TouchLastLogin(long long uid) {
    auto* slot = router_.Route(DbRole::Account, static_cast<uint64_t>(uid));
    if (!slot) return false;
    std::lock_guard<std::mutex> g(slot->Mutex());
    return slot->ExecOk("UPDATE accounts SET last_login_at=now() WHERE id=$1 AND status=0",
                        {std::to_string(uid)});
}
bool Database::UpdatePassHash(long long uid, const std::string& passHash) {
    auto* slot = router_.Route(DbRole::Account, static_cast<uint64_t>(uid));
    if (!slot) return false;
    std::lock_guard<std::mutex> g(slot->Mutex());
    return slot->ExecOk("UPDATE accounts SET pass_hash=$2 WHERE id=$1 AND status=0",
                        {std::to_string(uid), passHash});
}
int Database::ChangePassword(long long uid, const std::string& passHash,
                             const std::string& keepTokenHash, const std::string& newAccount) {
    auto* slot = router_.Route(DbRole::Account, static_cast<uint64_t>(uid));
    if (!slot) return -1;
    std::lock_guard<std::mutex> g(slot->Mutex());
    std::string id = std::to_string(uid);
    if (!slot->BeginTx()) return -1;
    PGresult* r = newAccount.empty()
        ? slot->Query("UPDATE accounts SET pass_hash=$2,is_guest=0,guest_device_hash=NULL,"
                      "guest_ip_device_hash=NULL WHERE id=$1 AND status=0 RETURNING id",
                      {id, passHash})
        : slot->Query("UPDATE accounts SET account=$3,pass_hash=$2,is_guest=0,guest_device_hash=NULL,"
                      "guest_ip_device_hash=NULL WHERE id=$1 AND status=0 AND is_guest=1 RETURNING id",
                      {id, passHash, newAccount});
    int rc = !r ? -1 : PQntuples(r) == 1 ? 1 : 0;
    if (r) PQclear(r);
    if (rc == 1 && !slot->ExecOk("UPDATE sessions SET deleted_at=now() WHERE uid=$1 "
                                 "AND token_hash<>$2 AND deleted_at IS NULL", {id, keepTokenHash}))
        rc = -1;
    return slot->EndTx(rc);
}
int Database::UpdateProfile(long long uid, const std::string& nickname, int sex) {
    auto* slot = router_.Route(DbRole::Account, static_cast<uint64_t>(uid));
    if (!slot) return -1;
    std::lock_guard<std::mutex> g(slot->Mutex());
    PGresult* r = slot->Query("UPDATE accounts SET nickname=$2,sex=$3 WHERE id=$1 AND status=0 RETURNING id",
                              {std::to_string(uid), nickname, std::to_string(sex)});
    if (!r) return -1;
    int n = PQntuples(r);
    PQclear(r);
    return n == 1 ? 1 : 0;
}

bool Database::SearchAccounts(const std::string& q, std::vector<AccountRecord>& out) {
    auto* accSlot = router_.Route(DbRole::Account);
    if (!accSlot) return false;
    std::string like = "%";
    for (char c : q) { if (c == '%' || c == '_' || c == '\\') like += '\\'; like += c; }
    like += '%';
    bool numeric = !q.empty() && q.size() <= 18;
    for (char c : q) if (c < '0' || c > '9') numeric = false;

    const size_t startIdx = out.size();
    std::vector<long long> uids;
    {
        std::lock_guard<std::mutex> g(accSlot->Mutex());
        std::string sql = std::string("SELECT ") + kAccountCols +
            " FROM accounts a WHERE a.status IN (0,1) AND (a.nickname ILIKE $1" +
            (numeric ? " OR a.id=$2::bigint" : "") + ") ORDER BY a.id LIMIT 50";
        PGresult* r = accSlot->Query(sql.c_str(), numeric ? std::vector<std::string>{like, q}
                                                          : std::vector<std::string>{like});
        if (!r) return false;
        int n = PQntuples(r);
        uids.reserve(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            out.push_back(ReadAccount(r, i));
            uids.push_back(out.back().uid);
        }
        PQclear(r);
    }
    if (uids.empty()) return true;

    // 第二趟（DbRole::Save）：按 uid 批量回填战绩条数，消除跨库 LEFT JOIN
    auto* saveSlot = router_.Route(DbRole::Save);
    if (!saveSlot) return true;
    std::unordered_map<long long, long long> raceCounts;
    {
        std::lock_guard<std::mutex> g(saveSlot->Mutex());
        PGresult* r = saveSlot->Query(
            "SELECT account_id, CASE WHEN jsonb_typeof(data->'results')='array' "
            "THEN jsonb_array_length(data->'results') ELSE 0 END "
            "FROM saves WHERE account_id = ANY($1::bigint[]) AND slot=1 AND deleted_at IS NULL",
            {BigintArrayLiteral(uids)});
        if (!r) return false;
        for (int i = 0; i < PQntuples(r); ++i)
            raceCounts[ColLL(r, i, 0)] = ColLL(r, i, 1);
        PQclear(r);
    }
    for (size_t i = startIdx; i < out.size(); ++i) {
        auto it = raceCounts.find(out[i].uid);
        if (it != raceCounts.end()) out[i].races = it->second;
    }
    return true;
}

bool Database::ListAccounts(std::vector<AccountRecord>& out, long long limit, long long offset) {
    auto* slot = router_.Route(DbRole::Account);
    if (!slot) return false;
    std::lock_guard<std::mutex> g(slot->Mutex());
    std::string sql = std::string("SELECT ") + kAccountCols +
                      " FROM accounts a ORDER BY a.id LIMIT $1::bigint OFFSET $2::bigint";
    PGresult* r = slot->Query(sql.c_str(), {std::to_string(limit), std::to_string(offset)});
    if (!r) return false;
    for (int i = 0; i < PQntuples(r); ++i) out.push_back(ReadAccount(r, i));
    PQclear(r);
    return true;
}

int Database::SetAccountStatus(long long uid, int status) {
    auto* slot = router_.Route(DbRole::Account, static_cast<uint64_t>(uid));
    if (!slot) return -1;
    std::lock_guard<std::mutex> g(slot->Mutex());
    std::string id = std::to_string(uid);
    if (!slot->BeginTx()) return -1;
    PGresult* r = slot->Query("UPDATE accounts SET status=$2 WHERE id=$1 AND status IN (0,1) RETURNING id",
                              {id, std::to_string(status)});
    int rc = !r ? -1 : PQntuples(r) == 1 ? 1 : 0;
    if (r) PQclear(r);
    if (rc == 1 && status != 0 &&
        !slot->ExecOk("UPDATE sessions SET deleted_at=now() WHERE uid=$1 AND deleted_at IS NULL", {id}))
        rc = -1;
    return slot->EndTx(rc);
}

int Database::RequestAccountDeletion(long long uid, long long& requestedAt) {
    auto* slot = router_.Route(DbRole::Account, static_cast<uint64_t>(uid));
    if (!slot) return -1;
    std::lock_guard<std::mutex> g(slot->Mutex());
    std::string id = std::to_string(uid);
    if (!slot->BeginTx()) return -1;
    PGresult* r = slot->Query(
        "UPDATE accounts SET status=2,delete_requested_at=now(),deleted_at=NULL "
        "WHERE id=$1 AND status=0 AND is_admin=0 "
        "RETURNING EXTRACT(EPOCH FROM delete_requested_at)::bigint", {id});
    int rc = !r ? -1 : PQntuples(r) == 1 ? 1 : 0;
    if (rc == 1) requestedAt = ColLL(r, 0, 0);
    if (r) PQclear(r);
    if (rc == 1 &&
        !slot->ExecOk("UPDATE sessions SET deleted_at=now() WHERE uid=$1 AND deleted_at IS NULL", {id}))
        rc = -1;
    return slot->EndTx(rc);
}

int Database::CancelAccountDeletion(long long uid) {
    auto* slot = router_.Route(DbRole::Account, static_cast<uint64_t>(uid));
    if (!slot) return -1;
    std::lock_guard<std::mutex> g(slot->Mutex());
    PGresult* r = slot->Query(
        "UPDATE accounts SET status=0,delete_requested_at=NULL "
        "WHERE id=$1 AND status=2 AND delete_requested_at>now()-interval '7 days' RETURNING id",
        {std::to_string(uid)});
    if (!r) return -1;
    int n = PQntuples(r);
    PQclear(r);
    return n == 1 ? 1 : 0;
}

bool Database::FinalizeDueAccountDeletions() {
    auto* accSlot = router_.Route(DbRole::Account);
    auto* saveSlot = router_.Route(DbRole::Save);
    if (!accSlot) return false;

    // 阶段 1（Account 库单语句原子 CTE）：满 7 天账号写墓碑 + 逻辑删会话/绑定 + 记 outbox
    std::vector<long long> pendingUids;
    {
        std::lock_guard<std::mutex> g(accSlot->Mutex());
        if (!accSlot->ExecOk(
                "WITH due AS (UPDATE accounts SET status=3,deleted_at=now() "
                "WHERE status=2 AND delete_requested_at<=now()-interval '7 days' RETURNING id), "
                "s AS (UPDATE sessions SET deleted_at=now() WHERE deleted_at IS NULL "
                "AND uid IN (SELECT id FROM due) RETURNING uid), "
                "b AS (UPDATE third_party_bindings SET deleted_at=now() WHERE deleted_at IS NULL "
                "AND uid IN (SELECT id FROM due) RETURNING uid), "
                "o AS (INSERT INTO account_deletion_outbox(uid) SELECT id FROM due "
                "ON CONFLICT (uid) DO NOTHING RETURNING uid) "
                "SELECT count(*) FROM due", {}))
            return false;

        PGresult* r = accSlot->Query(
            "SELECT uid FROM account_deletion_outbox WHERE saves_synced_at IS NULL "
            "ORDER BY created_at LIMIT 200", {});
        if (!r) return false;
        for (int i = 0; i < PQntuples(r); ++i)
            pendingUids.push_back(ColLL(r, i, 0));
        PQclear(r);
    }
    if (pendingUids.empty() || !saveSlot) return true;

    // 阶段 2（Save 库幂等补偿）：逻辑删 saves / pets / cultivation_state；economic_audit_log 绝不动
    const std::string uidArr = BigintArrayLiteral(pendingUids);
    {
        std::lock_guard<std::mutex> g(saveSlot->Mutex());
        if (!saveSlot->ExecOk(
                "WITH v AS (UPDATE saves SET deleted_at=now() WHERE deleted_at IS NULL "
                "AND account_id = ANY($1::bigint[]) RETURNING account_id), "
                "p AS (UPDATE pets SET deleted_at=now() WHERE deleted_at IS NULL "
                "AND owner_uid = ANY($1::bigint[]) RETURNING owner_uid), "
                "c AS (UPDATE cultivation_state SET deleted_at=now() WHERE deleted_at IS NULL "
                "AND uid = ANY($1::bigint[]) RETURNING uid) "
                "SELECT 1", {uidArr}))
            return false;
    }

    // 阶段 3（Account 库确认 outbox 已同步）
    std::lock_guard<std::mutex> g(accSlot->Mutex());
    return accSlot->ExecOk(
        "UPDATE account_deletion_outbox SET saves_synced_at=now() "
        "WHERE uid = ANY($1::bigint[]) AND saves_synced_at IS NULL", {uidArr});
}

int Database::CreateSession(const std::string& tokenHash, long long uid, long long expiresEpoch,
                            const std::string& expectPassHash) {
    auto* slot = router_.Route(DbRole::Account, static_cast<uint64_t>(uid));
    if (!slot) return -1;
    std::lock_guard<std::mutex> g(slot->Mutex());
    long long now = (long long)std::time(nullptr);
    long long prev = lastSessionSweep_.load(std::memory_order_relaxed);
    if (now - prev >= 3600 && lastSessionSweep_.compare_exchange_strong(prev, now)) {
        slot->ExecOk("UPDATE sessions SET deleted_at=now() WHERE expires_at<=now() AND deleted_at IS NULL", {});
    }
    if (expectPassHash.empty())
        return slot->ExecOk("INSERT INTO sessions(token_hash,uid,expires_at) "
                            "VALUES($1,$2,to_timestamp($3::bigint))",
                            {tokenHash, std::to_string(uid), std::to_string(expiresEpoch)}) ? 1 : -1;
    PGresult* r = slot->Query(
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
    auto* slot = router_.Route(DbRole::Account);
    if (!slot) return false;
    std::lock_guard<std::mutex> g(slot->Mutex());
    PGresult* r = slot->Query(
        "SELECT uid FROM sessions WHERE token_hash=$1 AND expires_at>now() AND deleted_at IS NULL",
        {tokenHash});
    if (!r) return false;
    bool found = PQntuples(r) > 0;
    if (found) uidOut = ColLL(r, 0, 0);
    PQclear(r);
    return found;
}

bool Database::DeleteSession(const std::string& tokenHash) {
    auto* slot = router_.Route(DbRole::Account);
    if (!slot) return false;
    std::lock_guard<std::mutex> g(slot->Mutex());
    return slot->ExecOk("UPDATE sessions SET deleted_at=now() WHERE token_hash=$1 AND deleted_at IS NULL",
                        {tokenHash});
}

int Database::AddRaceResult(long long uid, const RaceResult& r) {
    if (!std::isfinite(r.progress)) return -1;
    auto* accSlot = router_.Route(DbRole::Account, static_cast<uint64_t>(uid));
    auto* saveSlot = router_.Route(DbRole::Save, static_cast<uint64_t>(uid));
    if (!accSlot || !saveSlot) return -1;

    // 第一趟（Account 库）：校验账号存在且未进入注销流程（status IN (0,1)）
    {
        std::lock_guard<std::mutex> g(accSlot->Mutex());
        PGresult* chk = accSlot->Query(
            "SELECT 1 FROM accounts WHERE id=$1::bigint AND status IN (0,1)",
            {std::to_string(uid)});
        if (!chk) return -1;
        bool ok = PQntuples(chk) == 1;
        PQclear(chk);
        if (!ok) return 0;
    }

    char prog[40];
    std::snprintf(prog, sizeof(prog), "%.6f", r.progress);
    std::string elem = "{\"race_id\":" + r.raceIdJson +
        ",\"rank\":" + std::to_string(r.rank) +
        ",\"laps_done\":" + std::to_string(r.lapsDone) +
        ",\"progress\":" + prog +
        ",\"finish_time_ms\":" + (r.hasFinish ? std::to_string(r.finishTimeMs) : "null") +
        ",\"collisions\":" + std::to_string(r.collisions) +
        ",\"created_at\":" + std::to_string(r.createdAt) + "}";

    // 第二趟（Save 库）：按 race_id 幂等写入 saves slot=1，无跨库子查询
    std::lock_guard<std::mutex> g(saveSlot->Mutex());
    PGresult* res = saveSlot->Query(
        "INSERT INTO saves(account_id,slot,data) "
        "VALUES($1::bigint,1,jsonb_build_object('results',jsonb_build_array($2::jsonb))) "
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
    auto* saveSlot = router_.Route(DbRole::Save, static_cast<uint64_t>(uid));
    if (!saveSlot) return false;
    std::lock_guard<std::mutex> g(saveSlot->Mutex());
    PGresult* r = saveSlot->Query(
        "SELECT e->'race_id',COALESCE((e->>'rank')::int,0),COALESCE((e->>'laps_done')::int,0),"
        "COALESCE((e->>'progress')::double precision,0),e->>'finish_time_ms',"
        "COALESCE((e->>'collisions')::int,0),COALESCE((e->>'created_at')::bigint,0) "
        "FROM saves s, jsonb_array_elements(s.data->'results') e "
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
    auto* accSlot = router_.Route(DbRole::Account);
    auto* saveSlot = router_.Route(DbRole::Save);
    if (!accSlot || !saveSlot) return false;
    {
        std::lock_guard<std::mutex> g(accSlot->Mutex());
        PGresult* r = accSlot->Query("SELECT count(*) FROM accounts WHERE status IN (0,1)", {});
        if (!r || PQntuples(r) == 0) { if (r) PQclear(r); return false; }
        accounts = ColLL(r, 0, 0);
        PQclear(r);
    }
    {
        std::lock_guard<std::mutex> g(saveSlot->Mutex());
        PGresult* r = saveSlot->Query(
            "SELECT COALESCE(sum(jsonb_array_length(data->'results')),0) FROM saves "
            "WHERE slot=1 AND deleted_at IS NULL AND jsonb_typeof(data->'results')='array'", {});
        if (!r || PQntuples(r) == 0) { if (r) PQclear(r); return false; }
        results = ColLL(r, 0, 0);
        PQclear(r);
    }
    return true;
}

bool Database::UpsertModelAsset(const ModelAssetRecord&a){
 auto*s=router_.Route(DbRole::Meta);if(!s)return false;
 auto T=[](auto v){return std::to_string(v);};
 std::lock_guard<std::mutex>g(s->Mutex());
 return s->ExecOk("INSERT INTO model_assets(template_id,lod,version,sha256,size_bytes,format,url_path,deps_json)"
  "VALUES($1,$2,$3,$4,$5,$6,$7,$8)ON CONFLICT(template_id,lod)DO UPDATE SET version=EXCLUDED.version,"
  "sha256=EXCLUDED.sha256,size_bytes=EXCLUDED.size_bytes,format=EXCLUDED.format,url_path=EXCLUDED.url_path,"
  "deps_json=EXCLUDED.deps_json,updated_at=now()",
  {T(a.templateId),T(a.lod),T(a.version),a.sha256,T(a.sizeBytes),a.format,a.urlPath,a.depsJson});
}
bool Database::ListModelAssets(const std::vector<int>&t,int lod,std::vector<ModelAssetRecord>&o){
 o.clear();if(t.empty())return true;
 auto*s=router_.Route(DbRole::Meta);if(!s)return false;
 std::string a="{";for(size_t i=0;i<t.size()&&i<128;++i){if(i)a+=',';a+=std::to_string(t[i]);}a+='}';
 std::lock_guard<std::mutex>g(s->Mutex());
 PGresult*r=s->Query("SELECT template_id,lod,version,sha256,size_bytes,format,url_path,deps_json "
  "FROM model_assets WHERE lod=$1 AND template_id=ANY($2::int[])ORDER BY template_id ASC LIMIT 128",{std::to_string(lod),a});
 if(!r)return false;
 auto G=[&](int i,int c){return PQgetvalue(r,i,c);};
 for(int i=0;i<PQntuples(r);++i)o.push_back({std::atoi(G(i,0)),std::atoi(G(i,1)),std::atoi(G(i,2)),G(i,3),G(i,5),G(i,6),G(i,7),std::atoll(G(i,4))});
 PQclear(r);return true;
}
bool Database::ListParcelTemplateIds(int m,long long x0,long long x1,long long z0,long long z1,std::vector<int>&o){
 o.clear();auto*s=router_.Route(DbRole::Meta);if(!s)return false;
 auto T=[](auto v){return std::to_string(v);};
 std::lock_guard<std::mutex>g(s->Mutex());
 PGresult*r=s->Query("SELECT DISTINCT template_id FROM buildings WHERE deleted_at IS NULL AND map_id=$1 "
  "AND template_id>0 AND anchor_x_mm BETWEEN $2 AND $3 AND anchor_z_mm BETWEEN $4 AND $5 ORDER BY template_id ASC LIMIT 128",
  {T(m),T(x0),T(x1),T(z0),T(z1)});
 if(!r)return false;
 for(int i=0;i<PQntuples(r);++i)o.push_back(std::atoi(PQgetvalue(r,i,0)));
 PQclear(r);return true;
}

bool Database::ListCharacterModels(std::vector<CharacterModelRecord>& o) {
    o.clear();
    auto* s = router_.Route(DbRole::Meta);
    if (!s) return false;
    std::lock_guard<std::mutex> g(s->Mutex());
    PGresult* r = s->Query(
        "SELECT c.code,c.name,c.model_asset,c.script_id,c.script_ver,c.textures_json::text,c.animations_json::text,"
        "c.unified_model_key,c.height_m,c.scale,c.base_hp,c.move_speed,c.run_speed,c.fly_speed,c.jump_speed,c.sort_order,"
        "COALESCE((SELECT jsonb_agg(jsonb_build_object("
        "'state',m.state,'anim_code',a.anim_code,'name',a.name,'clip_source',a.clip_source,'clip_name',a.clip_name,"
        "'duration',a.duration_s,'loop',(a.loop_mode='repeat'),'speed_scale',m.speed_scale,'stride',m.stride,'priority',m.priority,"
        "'mount_type',m.mount_type,'skeleton_type',a.skeleton_type,'retarget_profile',m.retarget_profile,'prop_code',a.prop_code,'weapon_prop',CASE WHEN m.weapon_override<>'' THEN m.weapon_override ELSE a.weapon_prop END,'weapon_bone',a.weapon_bone,'version',a.version) "
        "ORDER BY m.state, m.priority DESC, a.anim_code) "
        "FROM model_animation_mounts m JOIN animation_library a ON a.anim_code=m.anim_code "
        "WHERE m.model_code=c.code AND m.enabled=TRUE AND a.enabled=TRUE), '[]'::jsonb)::text "
        ",c.pricing_tier,c.price "
        "FROM character_models c WHERE c.enabled=TRUE ORDER BY c.sort_order ASC, c.code ASC LIMIT 64", {});
    if (!r) return false;
    auto G = [&](int i, int col) { return PQgetvalue(r, i, col); };
    for (int i = 0; i < PQntuples(r); ++i) {
        o.push_back({G(i,0), G(i,1), G(i,2), G(i,3), G(i,4), G(i,5), G(i,6), G(i,7), G(i,16),
                     std::atof(G(i,8)), std::atof(G(i,9)), std::atof(G(i,11)), std::atof(G(i,12)),
                     std::atof(G(i,13)), std::atof(G(i,14)), std::atoi(G(i,10)), std::atoi(G(i,15)),
                     G(i,17), std::atoi(G(i,18))});
    }
    PQclear(r);
    return true;
}

bool Database::GetOrInitPlayerCharacter(long long uid, PlayerCharacterRecord& o) {
    auto* s = router_.Route(DbRole::Save);
    if (!s) return false;
    std::string su = std::to_string(uid);
    std::lock_guard<std::mutex> g(s->Mutex());
    s->ExecOk(
        "INSERT INTO player_characters(account_id,character_code,pos_x,pos_y,pos_z,heading,hp,max_hp,level,exp) "
        "VALUES($1,'soldier',-20.0,0.0,3.4,1.57079632679,100,100,1,0) ON CONFLICT(account_id) DO NOTHING", {su});
    PGresult* r = s->Query(
        "SELECT account_id,character_code,pos_x,pos_y,pos_z,heading,hp,max_hp,level,exp,appearance_json::text,"
        "to_char(last_seen_at AT TIME ZONE 'UTC','YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
        "FROM player_characters WHERE account_id=$1", {su});
    if (!r || PQntuples(r) == 0) { if (r) PQclear(r); return false; }
    auto G = [&](int col) { return PQgetvalue(r, 0, col); };
    o = {std::atoll(G(0)), std::atoll(G(9)), G(1), G(10), G(11),
         std::atof(G(2)), std::atof(G(3)), std::atof(G(4)), std::atof(G(5)),
         std::atoi(G(6)), std::atoi(G(7)), std::atoi(G(8))};
    PQclear(r);
    return true;
}

bool Database::ListAccountUnlockedCharacters(long long uid, std::vector<std::string>& out) {
    out.clear();
    auto* s = router_.Route(DbRole::Save);
    if (!s || uid <= 0) return false;
    std::lock_guard<std::mutex> g(s->Mutex());
    PGresult* r = s->Query(
        "SELECT character_code FROM account_character_unlocks WHERE account_id=$1 ORDER BY unlocked_at ASC",
        {std::to_string(uid)});
    if (!r) return false;
    for (int i = 0; i < PQntuples(r); ++i) out.emplace_back(PQgetvalue(r, i, 0));
    PQclear(r);
    return true;
}

int Database::UnlockCharacterForAccount(long long uid, const std::string& code, int& outPrice, std::string& outTier) {
    auto* ms = router_.Route(DbRole::Meta);
    auto* ss = router_.Route(DbRole::Save);
    if (!ms || !ss || uid <= 0) return -1;
    {
        std::lock_guard<std::mutex> g(ms->Mutex());
        PGresult* mr = ms->Query(
            "SELECT pricing_tier, price FROM character_models WHERE code=$1 AND enabled=TRUE", {code});
        if (!mr) return -1;
        if (PQntuples(mr) == 0) { PQclear(mr); return 0; }
        outTier = PQgetvalue(mr, 0, 0);
        outPrice = std::atoi(PQgetvalue(mr, 0, 1));
        PQclear(mr);
    }
    const std::string src = (outTier == "free") ? "free" : "purchase";
    const int paid = (outTier == "free") ? 0 : outPrice;
    std::lock_guard<std::mutex> g(ss->Mutex());
    bool ok = ss->ExecOk(
        "INSERT INTO account_character_unlocks(account_id,character_code,unlock_source,price_paid,unlocked_at) "
        "VALUES($1,$2,$3,$4,NOW()) ON CONFLICT(account_id,character_code) DO NOTHING",
        {std::to_string(uid), code, src, std::to_string(paid)});
    return ok ? 1 : -1;
}

int Database::UpsertPlayerCharacter(long long uid, PlayerCharacterRecord& io, bool isGuest) {
    auto* ms = router_.Route(DbRole::Meta);
    auto* ss = router_.Route(DbRole::Save);
    if (!ms || !ss) return -1;
    int maxHp = 100;
    std::string tier = "paid";
    {
        std::lock_guard<std::mutex> g(ms->Mutex());
        PGresult* mr = ms->Query("SELECT base_hp, pricing_tier FROM character_models WHERE code=$1 AND enabled=TRUE", {io.characterCode});
        if (!mr) return -1;
        if (PQntuples(mr) == 0) { PQclear(mr); return 0; }
        maxHp = std::atoi(PQgetvalue(mr, 0, 0));
        tier = PQgetvalue(mr, 0, 1);
        PQclear(mr);
    }
    if (tier != "free") {
        if (isGuest) return -2;
        std::lock_guard<std::mutex> g(ss->Mutex());
        PGresult* ur = ss->Query(
            "SELECT 1 FROM account_character_unlocks WHERE account_id=$1 AND character_code=$2 LIMIT 1",
            {std::to_string(uid), io.characterCode});
        if (!ur) return -1;
        bool hasUnlock = PQntuples(ur) > 0;
        PQclear(ur);
        if (!hasUnlock) return -3;
    }
    io.maxHp = maxHp > 0 ? maxHp : 100;
    if (io.hp > io.maxHp) io.hp = io.maxHp;
    if (io.hp < 0) io.hp = 0;
    auto D = [](double v) { char b[48]; std::snprintf(b, sizeof(b), "%.6f", v); return std::string(b); };
    std::lock_guard<std::mutex> g(ss->Mutex());
    PGresult* r = ss->Query(
        "INSERT INTO player_characters(account_id,character_code,pos_x,pos_y,pos_z,heading,hp,max_hp,level,exp,appearance_json,last_seen_at,updated_at) "
        "VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11::jsonb,NOW(),NOW()) "
        "ON CONFLICT(account_id) DO UPDATE SET character_code=EXCLUDED.character_code,pos_x=EXCLUDED.pos_x,"
        "pos_y=EXCLUDED.pos_y,pos_z=EXCLUDED.pos_z,heading=EXCLUDED.heading,hp=EXCLUDED.hp,max_hp=EXCLUDED.max_hp,"
        "level=EXCLUDED.level,exp=EXCLUDED.exp,appearance_json=EXCLUDED.appearance_json,last_seen_at=NOW(),updated_at=NOW() "
        "RETURNING to_char(last_seen_at AT TIME ZONE 'UTC','YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')",
        {std::to_string(uid), io.characterCode, D(io.posX), D(io.posY), D(io.posZ), D(io.heading),
         std::to_string(io.hp), std::to_string(io.maxHp), std::to_string(io.level), std::to_string(io.exp),
         io.appearanceJson.empty() ? "{}" : io.appearanceJson});
    if (!r || PQntuples(r) == 0) { if (r) PQclear(r); return -1; }
    io.lastSeenAt = PQgetvalue(r, 0, 0);
    PQclear(r);
    return 1;
}
