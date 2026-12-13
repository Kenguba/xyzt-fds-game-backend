#include "modules/pet/PetModule.h"

#include <libpq-fe.h>

#include <cstdlib>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#include "db/Database.h"
#include "modules/AuthHelper.h"
#include "modules/pet/PetRules.h"
#include "net/HttpServer.h"
#include "util/Clock.h"
#include "util/Json.h"

namespace {

using pet::PetRecord;

void Reply(int fd, int code, const std::string& body) {
    HttpReply(fd, code, "application/json; charset=utf-8", body);
}
void Err(int fd, int code, const char* msg) {
    Reply(fd, code, std::string("{\"error\":\"") + msg + "\"}");
}
std::string Q(const std::string& s) { return "\"" + FlatJson::Escape(s) + "\""; }

long long ColLL(PGresult* r, int row, int col) {
    return PQgetisnull(r, row, col) ? 0 : std::atoll(PQgetvalue(r, row, col));
}
std::string ColStr(PGresult* r, int row, int col) {
    return PQgetisnull(r, row, col) ? std::string() : PQgetvalue(r, row, col);
}

const char* kPetCols =
    "id,owner_uid,name,species_id,level,exp,status,attrs::text,"
    "EXTRACT(EPOCH FROM acquired_at)::bigint,"
    "EXTRACT(EPOCH FROM created_at)::bigint,"
    "EXTRACT(EPOCH FROM updated_at)::bigint";

PetRecord ReadPet(PGresult* r, int i) {
    PetRecord p;
    p.id = ColLL(r, i, 0);
    p.ownerUid = ColLL(r, i, 1);
    p.name = ColStr(r, i, 2);
    p.speciesId = ColStr(r, i, 3);
    p.level = static_cast<int>(ColLL(r, i, 4));
    p.exp = ColLL(r, i, 5);
    p.status = static_cast<int>(ColLL(r, i, 6));
    p.attrsJson = ColStr(r, i, 7);
    if (p.attrsJson.empty()) p.attrsJson = "{}";
    p.acquiredAt = ColLL(r, i, 8);
    p.createdAt = ColLL(r, i, 9);
    p.updatedAt = ColLL(r, i, 10);
    return p;
}

std::string PetJson(const PetRecord& p, long long nowEpoch) {
    auto g = pet::ComputeGrowth(p, nowEpoch);
    return std::string("{\"id\":") + std::to_string(p.id) +
           ",\"owner_uid\":" + std::to_string(p.ownerUid) +
           ",\"name\":" + Q(p.name) +
           ",\"species_id\":" + Q(p.speciesId) +
           ",\"level\":" + std::to_string(p.level) +
           ",\"exp\":" + std::to_string(p.exp) +
           ",\"status\":" + std::to_string(p.status) +
           ",\"attrs\":" + p.attrsJson +
           ",\"growth_stage\":" + Q(g.stage) +
           ",\"scale_permille\":" + std::to_string(g.scalePermille) +
           ",\"game_days\":" + std::to_string(g.gameDays) +
           ",\"growth_capped\":" + (g.capped ? "true" : "false") +
           ",\"acquired_at\":" + std::to_string(p.acquiredAt) +
           ",\"created_at\":" + std::to_string(p.createdAt) +
           ",\"updated_at\":" + std::to_string(p.updatedAt) + "}";
}

std::string PetsListJson(const std::vector<PetRecord>& list, long long nowEpoch) {
    std::string out = "[";
    for (size_t i = 0; i < list.size(); ++i) {
        if (i > 0) out += ',';
        out += PetJson(list[i], nowEpoch);
    }
    out += ']';
    return out;
}

bool QueryActivePets(PgConnSlot* save, long long ownerUid, std::vector<PetRecord>& out) {
    std::lock_guard<std::mutex> g(save->Mutex());
    std::string sql = std::string("SELECT ") + kPetCols +
                      " FROM pets WHERE owner_uid=$1 AND deleted_at IS NULL ORDER BY id";
    PGresult* r = save->Query(sql.c_str(), {std::to_string(ownerUid)});
    if (!r) return false;
    for (int i = 0; i < PQntuples(r); ++i) out.push_back(ReadPet(r, i));
    PQclear(r);
    return true;
}

// 事务内插入宠物：校验活跃数 < 64；返回 1 成功 / 0 超限 / -1 DB 错
int InsertPetWithCap(PgConnSlot* save, long long ownerUid, const std::string& name,
                     const std::string& speciesId, const std::string& attrsJson, PetRecord& out) {
    std::lock_guard<std::mutex> g(save->Mutex());
    if (!save->BeginTx()) return -1;
    std::string uidStr = std::to_string(ownerUid);
    // 锁住该 uid 活跃行防止并发突破 64 上限
    PGresult* cntRes = save->Query(
        "SELECT id FROM pets WHERE owner_uid=$1 AND deleted_at IS NULL FOR UPDATE", {uidStr});
    if (!cntRes) { save->EndTx(0); return -1; }
    int activeCnt = PQntuples(cntRes);
    PQclear(cntRes);
    if (activeCnt >= pet::kMaxActivePets) {
        save->EndTx(0);
        return 0;
    }
    std::string sql = std::string(
        "INSERT INTO pets(owner_uid,name,species_id,attrs) VALUES($1,$2,$3,$4::jsonb) RETURNING ") +
        kPetCols;
    PGresult* ins = save->Query(sql.c_str(), {uidStr, name, speciesId, attrsJson});
    if (!ins || PQntuples(ins) != 1) {
        if (ins) PQclear(ins);
        save->EndTx(0);
        return -1;
    }
    out = ReadPet(ins, 0);
    PQclear(ins);
    return save->EndTx(1);
}

// 内部发放 Save 事务：按 (owner_uid, grant_op_id) 幂等复用已有宠；未命中则锁校验 64 上限并原子落宠。
pet::GrantSaveStatus InsertOrFindGrantPet(PgConnSlot* save, long long ownerUid, long long opId,
                                          const std::string& name, const std::string& speciesId,
                                          const std::string& attrsJson, PetRecord& out) {
    std::lock_guard<std::mutex> g(save->Mutex());
    if (!save->BeginTx()) return pet::GrantSaveStatus::DbError;
    std::string uidStr = std::to_string(ownerUid);
    std::string opStr = std::to_string(opId);
    std::string findSql = std::string("SELECT ") + kPetCols +
                          " FROM pets WHERE owner_uid=$1 AND grant_op_id=$2 FOR UPDATE";
    PGresult* cur = save->Query(findSql.c_str(), {uidStr, opStr});
    if (!cur) { save->EndTx(0); return pet::GrantSaveStatus::DbError; }
    if (PQntuples(cur) == 1) {
        out = ReadPet(cur, 0);
        PQclear(cur);
        return save->EndTx(1) == 1 ? pet::GrantSaveStatus::Existing : pet::GrantSaveStatus::DbError;
    }
    PQclear(cur);

    PGresult* cntRes = save->Query(
        "SELECT id FROM pets WHERE owner_uid=$1 AND deleted_at IS NULL FOR UPDATE", {uidStr});
    if (!cntRes) { save->EndTx(0); return pet::GrantSaveStatus::DbError; }
    int activeCnt = PQntuples(cntRes);
    PQclear(cntRes);
    if (activeCnt >= pet::kMaxActivePets) {
        save->EndTx(0);
        return pet::GrantSaveStatus::CapReached;
    }

    std::string insSql = std::string(
        "INSERT INTO pets(owner_uid,name,species_id,attrs,grant_op_id) VALUES($1,$2,$3,$4::jsonb,$5) "
        "ON CONFLICT (owner_uid,grant_op_id) WHERE grant_op_id IS NOT NULL DO NOTHING RETURNING ") + kPetCols;
    PGresult* ins = save->Query(insSql.c_str(), {uidStr, name, speciesId, attrsJson, opStr});
    if (!ins) { save->EndTx(0); return pet::GrantSaveStatus::DbError; }
    if (PQntuples(ins) == 1) {
        out = ReadPet(ins, 0);
        PQclear(ins);
        return save->EndTx(1) == 1 ? pet::GrantSaveStatus::Inserted : pet::GrantSaveStatus::DbError;
    }
    PQclear(ins);

    // 并发 0 行竞态触发唯一约束冲突：回查胜出记录返回同一 pet_id
    PGresult* dup = save->Query(findSql.c_str(), {uidStr, opStr});
    if (!dup || PQntuples(dup) != 1) {
        if (dup) PQclear(dup);
        save->EndTx(0);
        return pet::GrantSaveStatus::DbError;
    }
    out = ReadPet(dup, 0);
    PQclear(dup);
    return save->EndTx(1) == 1 ? pet::GrantSaveStatus::Existing : pet::GrantSaveStatus::DbError;
}

// 审计写失败补偿：逻辑删该未入账宠物并释放 grant_op_id，确保不留无账活跃宠且允许同 op_id 重试。
bool CompensateGrantPet(PgConnSlot* save, long long ownerUid, long long petId, long long opId) {
    std::lock_guard<std::mutex> g(save->Mutex());
    PGresult* r = save->Query(
        "UPDATE pets SET deleted_at=now(),status=0,grant_op_id=NULL,updated_at=now() "
        "WHERE id=$1 AND owner_uid=$2 AND grant_op_id=$3 AND deleted_at IS NULL RETURNING id",
        {std::to_string(petId), std::to_string(ownerUid), std::to_string(opId)});
    if (!r) return false;
    bool ok = (PQntuples(r) == 1);
    PQclear(r);
    return ok;
}

}  // namespace

void RegisterPetModule(HttpServer& http, Database& db, ServerClock& clock) {
    // GET /api/users/<uid>/pets — 公开两趟查询（Account 验正常态 + Save 查活跃宠），status!=0 统一 404，不回 account
    http.RouteSuffix("GET", "/api/users/", "/pets", [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        const std::string prefix = "/api/users/", suffix = "/pets";
        std::string idStr = r.path.substr(prefix.size(), r.path.size() - prefix.size() - suffix.size());
        int64_t uid = 0;
        if (!FlatJson::StrictInt64(idStr, uid) || uid <= 0) return Err(fd, 404, "no such user");

        AccountRecord a;
        if (!db.FindAccountByUid(uid, a) || a.status != 0) return Err(fd, 404, "no such user");

        auto* save = db.Router().Route(DbRole::Save, static_cast<uint64_t>(uid));
        if (!save) return Err(fd, 503, "save db unavailable");
        std::vector<PetRecord> list;
        if (!QueryActivePets(save, uid, list)) return Err(fd, 500, "db error");

        long long nowEpoch = static_cast<long long>(std::time(nullptr));
        Reply(fd, 200, "{\"user\":{\"uid\":" + std::to_string(a.uid) +
                       ",\"nickname\":" + Q(a.nickname) +
                       "},\"pets\":" + PetsListJson(list, nowEpoch) + "}");
    });

    // GET /api/pets/mine — 查本人活跃宠物
    http.Route("GET", "/api/pets/mine", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        auto* save = db.Router().Route(DbRole::Save, static_cast<uint64_t>(me.uid));
        if (!save) return Err(fd, 503, "save db unavailable");
        std::vector<PetRecord> list;
        if (!QueryActivePets(save, me.uid, list)) return Err(fd, 500, "db error");
        long long nowEpoch = static_cast<long long>(std::time(nullptr));
        Reply(fd, 200, "{\"pets\":" + PetsListJson(list, nowEpoch) + "}");
    });

    // POST /api/pets — 玩家领养宠物（禁 body 传 owner_uid/uid；第 65 只 400）
    http.Route("POST", "/api/pets", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");

        std::string name, speciesId, attrs = "{}";
        bool hasName = false, hasSpecies = false, forbidden = false, badAttrs = false;
        if (!FlatJson::Parse(r.body, [&](std::string_view k, std::string_view v, bool isStr) {
                if (k == "owner_uid" || k == "uid" || k == "account") forbidden = true;
                else if (k == "name" && isStr) { name = FlatJson::Str(v); hasName = true; }
                else if (k == "species_id" && isStr) { speciesId = FlatJson::Str(v); hasSpecies = true; }
                else if (k == "attrs") {
                    if (isStr) badAttrs = true;
                    else attrs = std::string(v);
                }
            }))
            return Err(fd, 400, "invalid json");
        if (forbidden) return Err(fd, 400, "owner_uid not allowed in body");
        if (!hasName || !pet::ValidateName(name)) return Err(fd, 400, "invalid pet name (1..32 bytes)");
        if (!hasSpecies || !pet::ValidateSpeciesId(speciesId))
            return Err(fd, 400, "invalid species_id ([a-z0-9_], 1..32 bytes)");
        if (badAttrs || !pet::ValidateAttrsJson(attrs))
            return Err(fd, 400, "invalid attrs (json object <=4096B, depth<=3, no uid keys)");

        auto* save = db.Router().Route(DbRole::Save, static_cast<uint64_t>(me.uid));
        if (!save) return Err(fd, 503, "save db unavailable");
        PetRecord created;
        int rc = InsertPetWithCap(save, me.uid, name, speciesId, attrs, created);
        if (rc == 0) return Err(fd, 400, "active pet limit reached (max 64)");
        if (rc < 0) return Err(fd, 500, "db error");
        Reply(fd, 200, PetJson(created, static_cast<long long>(std::time(nullptr))));
    });

    // POST /api/pets/status — 切换宠物状态（0 正常 / 1 休眠 / 2 出战；事务内校验出战 <3；越权 404）
    http.Route("POST", "/api/pets/status", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");

        int64_t petId = 0, status = -1;
        bool hasId = false, hasStatus = false, forbidden = false;
        if (!FlatJson::Parse(r.body, [&](std::string_view k, std::string_view v, bool isStr) {
                if (k == "owner_uid" || k == "uid" || k == "account") forbidden = true;
                else if (k == "pet_id" && !isStr) hasId = FlatJson::StrictInt64(v, petId);
                else if (k == "status" && !isStr) hasStatus = FlatJson::StrictInt64(v, status);
            }))
            return Err(fd, 400, "invalid json");
        if (forbidden) return Err(fd, 400, "owner_uid not allowed in body");
        if (!hasId || petId <= 0 || !hasStatus || status < 0 || status > 2)
            return Err(fd, 400, "invalid pet_id or status (0/1/2)");

        auto* save = db.Router().Route(DbRole::Save, static_cast<uint64_t>(me.uid));
        if (!save) return Err(fd, 503, "save db unavailable");
        std::lock_guard<std::mutex> g(save->Mutex());
        if (!save->BeginTx()) return Err(fd, 500, "db error");

        std::string uidStr = std::to_string(me.uid);
        PGresult* rows = save->Query(
            "SELECT id,status FROM pets WHERE owner_uid=$1 AND deleted_at IS NULL FOR UPDATE",
            {uidStr});
        if (!rows) { save->EndTx(0); return Err(fd, 500, "db error"); }
        bool found = false;
        int curStatus = 0, deployedCount = 0;
        for (int i = 0; i < PQntuples(rows); ++i) {
            long long id = ColLL(rows, i, 0);
            int st = static_cast<int>(ColLL(rows, i, 1));
            if (st == 2) ++deployedCount;
            if (id == petId) { found = true; curStatus = st; }
        }
        PQclear(rows);
        if (!found) { save->EndTx(0); return Err(fd, 404, "pet not found"); }
        if (status == 2 && curStatus != 2 && deployedCount >= pet::kMaxDeployedPets) {
            save->EndTx(0);
            return Err(fd, 400, "deployed pet limit reached (max 3)");
        }
        std::string sql = std::string(
            "UPDATE pets SET status=$3,updated_at=now() WHERE id=$1 AND owner_uid=$2 "
            "AND deleted_at IS NULL RETURNING ") + kPetCols;
        PGresult* upd = save->Query(sql.c_str(),
                                    {std::to_string(petId), uidStr, std::to_string(status)});
        if (!upd || PQntuples(upd) != 1) {
            if (upd) PQclear(upd);
            save->EndTx(0);
            return Err(fd, 500, "db error");
        }
        PetRecord updated = ReadPet(upd, 0);
        PQclear(upd);
        if (save->EndTx(1) != 1) return Err(fd, 500, "db error");
        Reply(fd, 200, PetJson(updated, static_cast<long long>(std::time(nullptr))));
    });

    // POST /api/pets/rename — 宠物改名（owner 条件防越权）
    http.Route("POST", "/api/pets/rename", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");

        int64_t petId = 0;
        std::string name;
        bool hasId = false, hasName = false, forbidden = false;
        if (!FlatJson::Parse(r.body, [&](std::string_view k, std::string_view v, bool isStr) {
                if (k == "owner_uid" || k == "uid" || k == "account") forbidden = true;
                else if (k == "pet_id" && !isStr) hasId = FlatJson::StrictInt64(v, petId);
                else if (k == "name" && isStr) { name = FlatJson::Str(v); hasName = true; }
            }))
            return Err(fd, 400, "invalid json");
        if (forbidden) return Err(fd, 400, "owner_uid not allowed in body");
        if (!hasId || petId <= 0 || !hasName || !pet::ValidateName(name))
            return Err(fd, 400, "invalid pet_id or name (1..32 bytes)");

        auto* save = db.Router().Route(DbRole::Save, static_cast<uint64_t>(me.uid));
        if (!save) return Err(fd, 503, "save db unavailable");
        std::lock_guard<std::mutex> g(save->Mutex());
        std::string sql = std::string(
            "UPDATE pets SET name=$3,updated_at=now() WHERE id=$1 AND owner_uid=$2 "
            "AND deleted_at IS NULL RETURNING ") + kPetCols;
        PGresult* res = save->Query(sql.c_str(),
                                    {std::to_string(petId), std::to_string(me.uid), name});
        if (!res) return Err(fd, 500, "db error");
        if (PQntuples(res) != 1) { PQclear(res); return Err(fd, 404, "pet not found"); }
        PetRecord updated = ReadPet(res, 0);
        PQclear(res);
        Reply(fd, 200, PetJson(updated, static_cast<long long>(std::time(nullptr))));
    });

    // DELETE /api/pets/<pet_id> — 逻辑删除宠物（owner 条件防越权）
    http.Route("DELETE", "/api/pets/", true, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        std::string idStr = r.path.substr(std::string("/api/pets/").size());
        int64_t petId = 0;
        if (!FlatJson::StrictInt64(idStr, petId) || petId <= 0) return Err(fd, 404, "pet not found");

        auto* save = db.Router().Route(DbRole::Save, static_cast<uint64_t>(me.uid));
        if (!save) return Err(fd, 503, "save db unavailable");
        std::lock_guard<std::mutex> g(save->Mutex());
        PGresult* res = save->Query(
            "UPDATE pets SET deleted_at=now(),status=0,updated_at=now() "
            "WHERE id=$1 AND owner_uid=$2 AND deleted_at IS NULL RETURNING id",
            {std::to_string(petId), std::to_string(me.uid)});
        if (!res) return Err(fd, 500, "db error");
        int n = PQntuples(res);
        PQclear(res);
        if (n != 1) return Err(fd, 404, "pet not found");
        Reply(fd, 200, "{\"ok\":true,\"deleted_id\":" + std::to_string(petId) + "}");
    });

    // POST /api/internal/pets/grant — 付费/商城内部发放（Service 令牌 + economic_audit_log domain=3 写账）
    http.Route("POST", "/api/internal/pets/grant", false, [&db, &clock](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        int64_t uid = 0, opId = 0, deltaAmount = 0, itemTemplateId = 0;
        std::string name, speciesId, attrs = "{}";
        bool hasUid = false, hasOpId = false, hasName = false, hasSpecies = false, badAttrs = false;
        if (!FlatJson::Parse(r.body, [&](std::string_view k, std::string_view v, bool isStr) {
                if (k == "uid" && !isStr) hasUid = FlatJson::StrictInt64(v, uid);
                else if (k == "op_id" && !isStr) hasOpId = FlatJson::StrictInt64(v, opId);
                else if (k == "delta_amount" && !isStr) FlatJson::StrictInt64(v, deltaAmount);
                else if (k == "item_template_id" && !isStr) FlatJson::StrictInt64(v, itemTemplateId);
                else if (k == "name" && isStr) { name = FlatJson::Str(v); hasName = true; }
                else if (k == "species_id" && isStr) { speciesId = FlatJson::Str(v); hasSpecies = true; }
                else if (k == "attrs") {
                    if (isStr) badAttrs = true;
                    else attrs = std::string(v);
                }
            }))
            return Err(fd, 400, "invalid json");
        if (!hasUid || uid <= 0 || !hasOpId || opId <= 0) return Err(fd, 400, "invalid uid or op_id");
        if (!hasName || !pet::ValidateName(name) || !hasSpecies || !pet::ValidateSpeciesId(speciesId))
            return Err(fd, 400, "invalid name or species_id");
        if (badAttrs || !pet::ValidateAttrsJson(attrs)) return Err(fd, 400, "invalid attrs");

        AccountRecord a;
        if (!db.FindAccountByUid(uid, a) || a.status != 0) return Err(fd, 404, "no such user");

        auto* save = db.Router().Route(DbRole::Save, static_cast<uint64_t>(uid));
        auto* audit = db.Router().Route(DbRole::Audit);
        if (!save || !audit) return Err(fd, 503, "db unavailable");

        // 按 (owner_uid, grant_op_id) 幂等落宠；写审计失败则立即补偿逻辑删并清空 grant_op_id，绝不留无账活跃宠
        auto gr = pet::ExecutePetGrant(
            [&](PetRecord& out) {
                return InsertOrFindGrantPet(save, uid, opId, name, speciesId, attrs, out);
            },
            [&](const PetRecord& created) {
                const uint64_t tick = clock.NowTick();
                std::string auditPayload = "{\"action\":\"pet_grant\",\"pet_id\":" + std::to_string(created.id) +
                                           ",\"species_id\":" + Q(speciesId) + ",\"name\":" + Q(name) + "}";
                std::lock_guard<std::mutex> g(audit->Mutex());
                PGresult* ar = audit->Query(
                    "INSERT INTO economic_audit_log(tick,op_id,account_id,domain,delta_amount,"
                    "item_template_id,world_side_effect,payload) "
                    "VALUES($1,$2,$3,3,$4,$5,FALSE,$6::jsonb) "
                    "ON CONFLICT (tick,op_id) DO NOTHING RETURNING audit_id",
                    {std::to_string(tick), std::to_string(opId), std::to_string(uid),
                     std::to_string(deltaAmount), std::to_string(itemTemplateId), auditPayload});
                if (!ar) return false;
                PQclear(ar);
                return true;
            },
            [&](long long petId) { return CompensateGrantPet(save, uid, petId, opId); });

        if (gr.outcome == pet::GrantOutcome::CapReached)
            return Err(fd, 400, "active pet limit reached (max 64)");
        if (gr.outcome == pet::GrantOutcome::SaveError)
            return Err(fd, 500, "db error");
        if (gr.outcome == pet::GrantOutcome::AuditError) {
            return Reply(fd, 500, std::string("{\"error\":\"audit db error\",\"compensated\":") +
                                      (gr.compensated ? "true}" : "false}"));
        }
        std::string body = PetJson(gr.pet, static_cast<long long>(std::time(nullptr)));
        body.pop_back();
        body += ",\"idempotent\":";
        body += (gr.outcome == pet::GrantOutcome::IdempotentReplay ? "true}" : "false}");
        Reply(fd, 200, body);
    }, Policy::Service);
}
