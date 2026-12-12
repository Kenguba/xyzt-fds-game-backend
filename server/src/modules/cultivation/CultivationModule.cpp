#include "modules/cultivation/CultivationModule.h"

#include <libpq-fe.h>

#include <cstdlib>
#include <mutex>
#include <string>

#include "db/Database.h"
#include "modules/AuthHelper.h"
#include "modules/cultivation/CultivationCalc.h"
#include "net/HttpServer.h"
#include "util/Clock.h"
#include "util/Json.h"

namespace {

using cultivation::State;

void Reply(int fd, int code, const std::string& body) {
    HttpReply(fd, code, "application/json; charset=utf-8", body);
}
void Err(int fd, int code, const char* msg) {
    Reply(fd, code, std::string("{\"error\":\"") + msg + "\"}");
}

long long ColLL(PGresult* r, int row, int col) {
    return PQgetisnull(r, row, col) ? 0 : std::atoll(PQgetvalue(r, row, col));
}
std::string ColStr(PGresult* r, int row, int col) {
    return PQgetisnull(r, row, col) ? std::string() : PQgetvalue(r, row, col);
}

const char* kSelectCols =
    "uid,realm,level,exp,pool_exp,last_settled_tick,remainder,buff_bps,"
    "buff_expire_tick,formula_version,config_version,last_from_tick,last_delta_exp,last_req_id";

State ReadState(PGresult* r, int i) {
    State s;
    s.uid = ColLL(r, i, 0);
    s.realm = static_cast<int32_t>(ColLL(r, i, 1));
    s.level = static_cast<int32_t>(ColLL(r, i, 2));
    s.exp = ColLL(r, i, 3);
    s.poolExp = ColLL(r, i, 4);
    s.lastSettledTick = static_cast<uint64_t>(std::max<long long>(0, ColLL(r, i, 5)));
    s.remainder = ColLL(r, i, 6);
    s.buffBps = static_cast<int32_t>(ColLL(r, i, 7));
    s.buffExpireTick = static_cast<uint64_t>(std::max<long long>(0, ColLL(r, i, 8)));
    s.formulaVersion = static_cast<int32_t>(ColLL(r, i, 9));
    s.configVersion = static_cast<int32_t>(ColLL(r, i, 10));
    s.lastFromTick = static_cast<uint64_t>(std::max<long long>(0, ColLL(r, i, 11)));
    s.lastDeltaExp = ColLL(r, i, 12);
    s.lastReqId = ColStr(r, i, 13);
    return s;
}

bool IsForbiddenClientKey(std::string_view k) {
    return k == "rate" || k == "base_rate" || k == "multiplier" || k == "time_scale" ||
           k == "duration" || k == "dt" || k == "delta_exp" || k == "exp" ||
           k == "pool_exp" || k == "uid" || k == "owner_uid" || k == "tick" ||
           k == "server_tick" || k == "buff_bps" || k == "realm" || k == "level";
}

// 校验客户端 body：只允许可选 client_req_id（<=64B 字符串），拒传倍率/时长/收益/uid 等敏感字段。
bool ParseIntentBody(const std::string& body, std::string& clientReqId, std::string& errOut) {
    clientReqId.clear();
    if (body.empty()) return true;
    bool forbidden = false;
    bool badReqId = false;
    bool ok = FlatJson::Parse(body, [&](std::string_view k, std::string_view v, bool isStr) {
        if (IsForbiddenClientKey(k)) {
            forbidden = true;
            return;
        }
        if (k == "client_req_id") {
            if (!isStr) { badReqId = true; return; }
            clientReqId = FlatJson::Str(v);
            if (clientReqId.size() > 64) badReqId = true;
        }
    });
    if (!ok) { errOut = "invalid json"; return false; }
    if (forbidden) { errOut = "client cannot specify settlement parameters"; return false; }
    if (badReqId) { errOut = "invalid client_req_id (max 64 bytes string)"; return false; }
    return true;
}

std::string StateJson(const State& s, uint64_t serverTick, int64_t deltaExp, int64_t overflowExp,
                      bool cappedWindow, bool idempotent, int64_t requiredExp) {
    return std::string("{\"uid\":") + std::to_string(s.uid) +
           ",\"realm\":" + std::to_string(s.realm) +
           ",\"level\":" + std::to_string(s.level) +
           ",\"exp\":" + std::to_string(s.exp) +
           ",\"pool_exp\":" + std::to_string(s.poolExp) +
           ",\"remainder\":" + std::to_string(s.remainder) +
           ",\"base_rate\":" + std::to_string(cultivation::BaseRateOf(s.realm, s.level)) +
           ",\"time_scale\":" + std::to_string(cultivation::kTimeScale) +
           ",\"buff_bps\":" + std::to_string(s.buffBps) +
           ",\"buff_expire_tick\":" + std::to_string(s.buffExpireTick) +
           ",\"last_settled_tick\":" + std::to_string(s.lastSettledTick) +
           ",\"last_from_tick\":" + std::to_string(s.lastFromTick) +
           ",\"delta_exp\":" + std::to_string(deltaExp) +
           ",\"overflow_exp\":" + std::to_string(overflowExp) +
           ",\"capped_window\":" + (cappedWindow ? "true" : "false") +
           ",\"idempotent\":" + (idempotent ? "true" : "false") +
           ",\"server_tick\":" + std::to_string(serverTick) +
           ",\"next_breakthrough_exp\":" + std::to_string(requiredExp) +
           ",\"formula_version\":" + std::to_string(s.formulaVersion) +
           ",\"config_version\":" + std::to_string(s.configVersion) + "}";
}

bool PersistState(PgConnSlot* save, const State& s, const std::string& reqId) {
    return save->ExecOk(
        "UPDATE cultivation_state SET realm=$2,level=$3,exp=$4,pool_exp=$5,"
        "last_settled_tick=$6,remainder=$7,buff_bps=$8,buff_expire_tick=$9,"
        "formula_version=$10,config_version=$11,last_from_tick=$12,last_delta_exp=$13,"
        "last_req_id=$14,updated_at=now() WHERE uid=$1 AND deleted_at IS NULL",
        {std::to_string(s.uid), std::to_string(s.realm), std::to_string(s.level),
         std::to_string(s.exp), std::to_string(s.poolExp), std::to_string(s.lastSettledTick),
         std::to_string(s.remainder), std::to_string(s.buffBps), std::to_string(s.buffExpireTick),
         std::to_string(s.formulaVersion), std::to_string(s.configVersion),
         std::to_string(s.lastFromTick), std::to_string(s.lastDeltaExp), reqId});
}

}  // namespace

void RegisterCultivationModule(HttpServer& http, Database& db, ServerClock& clock) {
    // GET /api/cultivation — 纯只读内存预览，严禁任何写库
    http.Route("GET", "/api/cultivation", false, [&db, &clock](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        auto* save = db.Router().Route(DbRole::Save, static_cast<uint64_t>(me.uid));
        if (!save) return Err(fd, 503, "save db unavailable");

        const uint64_t nowTick = clock.NowTick();
        State cur;
        cur.uid = me.uid;
        cur.lastSettledTick = nowTick;
        {
            std::lock_guard<std::mutex> g(save->Mutex());
            std::string sql = std::string("SELECT ") + kSelectCols +
                              " FROM cultivation_state WHERE uid=$1 AND deleted_at IS NULL";
            PGresult* res = save->Query(sql.c_str(), {std::to_string(me.uid)});
            if (!res) return Err(fd, 500, "db error");
            if (PQntuples(res) > 0) cur = ReadState(res, 0);
            PQclear(res);
        }
        auto preview = cultivation::SettlePreview(cur, nowTick);
        int64_t reqExp = cultivation::BreakthroughCost(preview.next.realm, preview.next.level);
        Reply(fd, 200, StateJson(preview.next, nowTick, preview.deltaExp, preview.overflowExp,
                                 preview.cappedWindow, false, reqExp));
    });

    // POST /api/cultivation/settle — 行锁 CAS + client_req_id 幂等落盘
    http.Route("POST", "/api/cultivation/settle", false, [&db, &clock](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        std::string reqId, parseErr;
        if (!ParseIntentBody(r.body, reqId, parseErr)) return Err(fd, 400, parseErr.c_str());
        auto* save = db.Router().Route(DbRole::Save, static_cast<uint64_t>(me.uid));
        if (!save) return Err(fd, 503, "save db unavailable");

        const uint64_t nowTick = clock.NowTick();
        std::string uidStr = std::to_string(me.uid);
        std::lock_guard<std::mutex> g(save->Mutex());
        if (!save->BeginTx()) return Err(fd, 500, "db error");

        if (!save->ExecOk(
                "INSERT INTO cultivation_state(uid,last_settled_tick) VALUES($1,$2) "
                "ON CONFLICT (uid) DO NOTHING", {uidStr, std::to_string(nowTick)})) {
            save->EndTx(0);
            return Err(fd, 500, "db error");
        }
        std::string sql = std::string("SELECT ") + kSelectCols +
                          " FROM cultivation_state WHERE uid=$1 AND deleted_at IS NULL FOR UPDATE";
        PGresult* res = save->Query(sql.c_str(), {uidStr});
        if (!res || PQntuples(res) == 0) {
            if (res) PQclear(res);
            save->EndTx(0);
            return Err(fd, 403, "account unavailable");
        }
        State cur = ReadState(res, 0);
        PQclear(res);

        // 幂等重放：相同非空 client_req_id 直接回上次结算结果，绝不双发
        if (!reqId.empty() && cur.lastReqId == reqId) {
            save->EndTx(1);
            int64_t reqExp = cultivation::BreakthroughCost(cur.realm, cur.level);
            Reply(fd, 200, StateJson(cur, nowTick, cur.lastDeltaExp, 0, false, true, reqExp));
            return;
        }

        auto settled = cultivation::SettlePreview(cur, nowTick);
        if (!PersistState(save, settled.next, reqId.empty() ? cur.lastReqId : reqId)) {
            save->EndTx(0);
            return Err(fd, 500, "db error");
        }
        if (save->EndTx(1) != 1) return Err(fd, 500, "db error");
        int64_t reqExp = cultivation::BreakthroughCost(settled.next.realm, settled.next.level);
        Reply(fd, 200, StateJson(settled.next, nowTick, settled.deltaExp, settled.overflowExp,
                                 settled.cappedWindow, false, reqExp));
    });

    // POST /api/cultivation/breakthrough — 单事务先结算至 NowTick 再判突破，不满足 409 回最新态
    http.Route("POST", "/api/cultivation/breakthrough", false, [&db, &clock](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        std::string reqId, parseErr;
        if (!ParseIntentBody(r.body, reqId, parseErr)) return Err(fd, 400, parseErr.c_str());
        auto* save = db.Router().Route(DbRole::Save, static_cast<uint64_t>(me.uid));
        if (!save) return Err(fd, 503, "save db unavailable");

        const uint64_t nowTick = clock.NowTick();
        std::string uidStr = std::to_string(me.uid);
        std::lock_guard<std::mutex> g(save->Mutex());
        if (!save->BeginTx()) return Err(fd, 500, "db error");

        if (!save->ExecOk(
                "INSERT INTO cultivation_state(uid,last_settled_tick) VALUES($1,$2) "
                "ON CONFLICT (uid) DO NOTHING", {uidStr, std::to_string(nowTick)})) {
            save->EndTx(0);
            return Err(fd, 500, "db error");
        }
        std::string sql = std::string("SELECT ") + kSelectCols +
                          " FROM cultivation_state WHERE uid=$1 AND deleted_at IS NULL FOR UPDATE";
        PGresult* res = save->Query(sql.c_str(), {uidStr});
        if (!res || PQntuples(res) == 0) {
            if (res) PQclear(res);
            save->EndTx(0);
            return Err(fd, 403, "account unavailable");
        }
        State cur = ReadState(res, 0);
        PQclear(res);

        auto settled = cultivation::SettlePreview(cur, nowTick);
        auto br = cultivation::TryBreakthrough(settled.next);
        const State& finalState = br.ok ? br.next : settled.next;
        if (!PersistState(save, finalState, reqId.empty() ? cur.lastReqId : reqId)) {
            save->EndTx(0);
            return Err(fd, 500, "db error");
        }
        if (save->EndTx(1) != 1) return Err(fd, 500, "db error");

        int64_t nextReq = cultivation::BreakthroughCost(finalState.realm, finalState.level);
        Reply(fd, br.ok ? 200 : 409,
              StateJson(finalState, nowTick, settled.deltaExp, settled.overflowExp,
                        settled.cappedWindow, false, nextReq));
    });
}
