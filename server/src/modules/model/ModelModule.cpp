#include "modules/model/ModelModule.h"
#include <libpq-fe.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>
#include "db/Database.h"
#include "modules/AuthHelper.h"
#include "net/HttpServer.h"
#include "util/Clock.h"
#include "util/Json.h"

namespace {
using S = std::string;
using SV = std::string_view;
using FJ = FlatJson;
constexpr const char* kJ = "application/json; charset=utf-8";

void Err(int fd, int c, const char* m) {
    HttpReply(fd, c, kJ, S("{\"error\":\"") + m + "\"}");
}
S Esc(const S& s) { return FJ::Escape(s); }
S Num(double v) {
    if (!std::isfinite(v)) return "0";
    char b[48];
    std::snprintf(b, sizeof(b), "%.4f", v);
    return b;
}
S QStr(const S& q, const char* key) {
    S p = S(key) + "=";
    for (size_t i = 0, e = 0; i < q.size(); i = e + 1) {
        e = q.find('&', i);
        if (e == S::npos) e = q.size();
        if (e - i >= p.size() && q.compare(i, p.size(), p) == 0)
            return q.substr(i + p.size(), e - i - p.size());
    }
    return {};
}
bool KeyOk(SV s, size_t maxLen = 64) {
    if (s.empty() || s.size() > maxLen) return false;
    for (char c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ':';
        if (!ok) return false;
    }
    return true;
}
S StageFromHp(int hp, int hpMax) {
    if (hp <= 0) return "ruins";
    double pct = hpMax > 0 ? (100.0 * hp / hpMax) : 100.0;
    if (pct <= 35.0) return "partial";
    if (pct <= 70.0) return "cracked";
    return "intact";
}
}  // namespace

void RegisterModelModule(HttpServer& http, Database& db, ServerClock&) {
    auto rl = Policy::RateLimit, rp = Policy::ReadPull;

    // 1. GET /api/models?category=living|building|vehicle_object|all（公开只读，前后端同源）
    http.Route("GET", "/api/models", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S cat = QStr(r.query, "category");
        std::lock_guard<std::mutex> g(s->Mutex());
        S out = "{";
        bool firstSection = true;
        auto addLiving = [&]() {
            PGresult* res = s->Query(
                "SELECT model_code,sub_type,name,height_m,weight_kg,body_type,hp_max,life_state,"
                "move_speed,run_speed,fly_speed,jump_speed,attack,defense,base_level,exp_reward,"
                "role_behavior::text,resource_manifest::text,generator_code,draw_spec::text,"
                "time_seed,change_formula,change_params::text,"
                "model_format,jsd_path,builder_id,spatial_spec::text,bbox_spec::text,model_version,pricing_tier,price,"
                "COALESCE((SELECT jsonb_agg(jsonb_build_object("
                "'state',m.state,'anim_code',a.anim_code,'name',a.name,'clip_source',a.clip_source,'clip_name',a.clip_name,"
                "'duration',a.duration_s,'loop',(a.loop_mode='repeat'),'speed_scale',m.speed_scale,'priority',m.priority,"
                "'mount_type',m.mount_type,'skeleton_type',a.skeleton_type,'retarget_profile',m.retarget_profile,'prop_code',a.prop_code,'weapon_prop',CASE WHEN m.weapon_override<>'' THEN m.weapon_override ELSE a.weapon_prop END,'weapon_bone',a.weapon_bone,'version',a.version) "
                "ORDER BY m.state, m.priority DESC, a.anim_code) "
                "FROM model_animation_mounts m JOIN animation_library a ON a.anim_code=m.anim_code "
                "WHERE m.model_code=living_models.model_code AND m.enabled=TRUE AND a.enabled=TRUE), '[]'::jsonb)::text "
                "FROM living_models WHERE enabled=TRUE ORDER BY sub_type, model_code LIMIT 1000", {});
            if (!firstSection) out += ",";
            firstSection = false;
            out += "\"living_models\":[";
            if (res) {
                for (int i = 0; i < PQntuples(res); ++i) {
                    if (i) out += ",";
                    auto G = [&](int c) { return S(PQgetvalue(res, i, c)); };
                    out += "{\"model_code\":\"" + Esc(G(0)) + "\",\"sub_type\":\"" + Esc(G(1)) +
                           "\",\"name\":\"" + Esc(G(2)) + "\",\"height_m\":" + G(3) +
                           ",\"weight_kg\":" + G(4) + ",\"body_type\":\"" + Esc(G(5)) +
                           "\",\"hp_max\":" + G(6) + ",\"life_state\":\"" + Esc(G(7)) +
                           "\",\"move_speed\":" + G(8) + ",\"run_speed\":" + G(9) +
                           ",\"fly_speed\":" + G(10) + ",\"jump_speed\":" + G(11) +
                           ",\"attack\":" + G(12) + ",\"defense\":" + G(13) +
                           ",\"base_level\":" + G(14) + ",\"exp_reward\":" + G(15) +
                           ",\"role_behavior\":" + G(16) + ",\"resource_manifest\":" + G(17) +
                           ",\"generator_code\":\"" + Esc(G(18)) + "\",\"draw_spec\":" + G(19) +
                           ",\"time_seed\":" + G(20) + ",\"change_formula\":\"" + Esc(G(21)) +
                           "\",\"change_params\":" + G(22) +
                           ",\"model_format\":\"" + Esc(G(23)) + "\",\"jsd_path\":\"" + Esc(G(24)) +
                           "\",\"builder_id\":\"" + Esc(G(25)) + "\",\"spatial_spec\":" + G(26) +
                           ",\"bbox_spec\":" + G(27) + ",\"model_version\":\"" + Esc(G(28)) + "\",\"pricing_tier\":\"" + Esc(G(29)) + "\",\"price\":" + G(30) + ",\"animation_mounts\":" + G(31) + "}";
                }
                PQclear(res);
            }
            out += "]";
        };
        auto addBuilding = [&]() {
            PGresult* res = s->Query(
                "SELECT model_code,name,array_to_json(categories)::text,hp_max,collapse_stages::text,"
                "resource_manifest::text,generator_code,draw_spec::text,time_seed,change_formula,change_params::text,"
                "model_format,jsd_path,builder_id,spatial_spec::text,bbox_spec::text,model_version "
                "FROM building_models WHERE enabled=TRUE ORDER BY model_code LIMIT 1000", {});
            if (!firstSection) out += ",";
            firstSection = false;
            out += "\"building_models\":[";
            if (res) {
                for (int i = 0; i < PQntuples(res); ++i) {
                    if (i) out += ",";
                    auto G = [&](int c) { return S(PQgetvalue(res, i, c)); };
                    out += "{\"model_code\":\"" + Esc(G(0)) + "\",\"name\":\"" + Esc(G(1)) +
                           "\",\"categories\":" + G(2) + ",\"hp_max\":" + G(3) +
                           ",\"collapse_stages\":" + G(4) + ",\"resource_manifest\":" + G(5) +
                           ",\"generator_code\":\"" + Esc(G(6)) + "\",\"draw_spec\":" + G(7) +
                           ",\"time_seed\":" + G(8) + ",\"change_formula\":\"" + Esc(G(9)) +
                           "\",\"change_params\":" + G(10) +
                           ",\"model_format\":\"" + Esc(G(11)) + "\",\"jsd_path\":\"" + Esc(G(12)) +
                           "\",\"builder_id\":\"" + Esc(G(13)) + "\",\"spatial_spec\":" + G(14) +
                           ",\"bbox_spec\":" + G(15) + ",\"model_version\":\"" + Esc(G(16)) + "\"}";
                }
                PQclear(res);
            }
            out += "]";
        };
        auto addVehObj = [&]() {
            PGresult* res = s->Query(
                "SELECT model_code,sub_type,name,durability_max,wear_rate,resource_manifest::text,"
                "generator_code,draw_spec::text,time_seed,change_formula,change_params::text,"
                "model_format,jsd_path,builder_id,spatial_spec::text,bbox_spec::text,model_version "
                "FROM vehicle_object_models WHERE enabled=TRUE ORDER BY sub_type, model_code LIMIT 1000", {});
            if (!firstSection) out += ",";
            firstSection = false;
            out += "\"vehicle_object_models\":[";
            if (res) {
                for (int i = 0; i < PQntuples(res); ++i) {
                    if (i) out += ",";
                    auto G = [&](int c) { return S(PQgetvalue(res, i, c)); };
                    out += "{\"model_code\":\"" + Esc(G(0)) + "\",\"sub_type\":\"" + Esc(G(1)) +
                           "\",\"name\":\"" + Esc(G(2)) + "\",\"durability_max\":" + G(3) +
                           ",\"wear_rate\":" + G(4) + ",\"resource_manifest\":" + G(5) +
                           ",\"generator_code\":\"" + Esc(G(6)) + "\",\"draw_spec\":" + G(7) +
                           ",\"time_seed\":" + G(8) + ",\"change_formula\":\"" + Esc(G(9)) +
                           "\",\"change_params\":" + G(10) +
                           ",\"model_format\":\"" + Esc(G(11)) + "\",\"jsd_path\":\"" + Esc(G(12)) +
                           "\",\"builder_id\":\"" + Esc(G(13)) + "\",\"spatial_spec\":" + G(14) +
                           ",\"bbox_spec\":" + G(15) + ",\"model_version\":\"" + Esc(G(16)) + "\"}";
                }
                PQclear(res);
            }
            out += "]";
        };
        if (cat.empty() || cat == "all" || cat == "living") addLiving();
        if (cat.empty() || cat == "all" || cat == "building") addBuilding();
        if (cat.empty() || cat == "all" || cat == "vehicle_object") addVehObj();
        out += "}";
        HttpReplyEx(fd, 200, kJ, out, "Cache-Control: public, max-age=30\r\n");
    }, rp);

    // 2. POST /api/models/generate — 后端生成器按 event_key 幂等生成模型实例
    http.Route("POST", "/api/models/generate", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S eventKey, genCode, zoneKey = "yokohama_core";
        double posX = 0, posY = 0, posZ = 0, yaw = 0;
        int64_t count = 1, ownerUid = 0;
        bool bad = false;
        if (!FJ::Parse(r.body, [&](SV k, SV v, bool st) {
            if (k == "event_key" && st) eventKey = FJ::Str(v);
            else if (k == "generator_code" && st) genCode = FJ::Str(v);
            else if (k == "zone_key" && st) zoneKey = FJ::Str(v);
            else if (k == "pos_x" && !st) posX = std::strtod(S(v).c_str(), nullptr);
            else if (k == "pos_y" && !st) posY = std::strtod(S(v).c_str(), nullptr);
            else if (k == "pos_z" && !st) posZ = std::strtod(S(v).c_str(), nullptr);
            else if (k == "yaw" && !st) yaw = std::strtod(S(v).c_str(), nullptr);
            else if (k == "count" && !st) { if (!FJ::StrictInt64(v, count) || count < 1 || count > 20) bad = true; }
            else if (k == "owner_uid" && !st) { if (!FJ::StrictInt64(v, ownerUid) || ownerUid < 0) bad = true; }
        }) || bad || !KeyOk(eventKey, 120) || !KeyOk(genCode, 64) || !KeyOk(zoneKey, 64)) {
            return Err(fd, 400, "bad_body");
        }
        std::lock_guard<std::mutex> g(s->Mutex());
        // 先查幂等表：同 event_key 直接回原结果，不重复刷怪/刷楼
        if (PGresult* ex = s->Query("SELECT spawned_count, instance_ids::text FROM generation_events WHERE event_key=$1", {eventKey})) {
            if (PQntuples(ex) > 0) {
                S sc = PQgetvalue(ex, 0, 0), ids = PQgetvalue(ex, 0, 1);
                PQclear(ex);
                HttpReply(fd, 200, kJ, "{\"idempotent_replay\":true,\"event_key\":\"" + Esc(eventKey) +
                          "\",\"spawned_count\":" + sc + ",\"instance_ids\":" + ids + "}");
                return;
            }
            PQclear(ex);
        }
        PGresult* gr = s->Query(
            "SELECT target_table, model_code, max_active FROM model_generators WHERE generator_code=$1 AND enabled=TRUE",
            {genCode});
        if (!gr || PQntuples(gr) == 0) { if (gr) PQclear(gr); return Err(fd, 404, "unknown_generator"); }
        S targetTable = PQgetvalue(gr, 0, 0), modelCode = PQgetvalue(gr, 0, 1);
        PQclear(gr);
        int hpMax = 100;
        if (targetTable == "living_models") {
            if (PGresult* hr = s->Query("SELECT hp_max FROM living_models WHERE model_code=$1", {modelCode})) {
                if (PQntuples(hr) > 0) hpMax = std::atoi(PQgetvalue(hr, 0, 0));
                PQclear(hr);
            }
        } else if (targetTable == "building_models") {
            if (PGresult* hr = s->Query("SELECT hp_max FROM building_models WHERE model_code=$1", {modelCode})) {
                if (PQntuples(hr) > 0) hpMax = std::atoi(PQgetvalue(hr, 0, 0));
                PQclear(hr);
            }
        }
        S idsJson = "[";
        int spawned = 0;
        for (int64_t i = 0; i < count; ++i) {
            S instKey = eventKey + "_" + std::to_string(i);
            double ox = posX + (i % 4) * 2.2, oz = posZ + (i / 4) * 2.2;
            PGresult* ir = s->Query(
                "INSERT INTO model_instances(instance_key,model_table,model_code,zone_key,owner_uid,"
                "pos_x,pos_y,pos_z,yaw,hp,hp_max,life_state,collapse_stage) "
                "VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$10,'alive','intact') "
                "ON CONFLICT (instance_key) DO UPDATE SET updated_at=NOW() RETURNING id",
                {instKey, targetTable, modelCode, zoneKey, std::to_string(ownerUid),
                 Num(ox), Num(posY), Num(oz), Num(yaw), std::to_string(hpMax)});
            if (ir && PQntuples(ir) > 0) {
                if (spawned++) idsJson += ",";
                idsJson += PQgetvalue(ir, 0, 0);
            }
            if (ir) PQclear(ir);
        }
        idsJson += "]";
        if (PGresult* ev = s->Query(
            "INSERT INTO generation_events(event_key,generator_code,zone_key,spawned_count,instance_ids) "
            "VALUES($1,$2,$3,$4,$5::jsonb) ON CONFLICT (event_key) DO NOTHING",
            {eventKey, genCode, zoneKey, std::to_string(spawned), idsJson})) {
            PQclear(ev);
        }
        HttpReply(fd, 200, kJ, "{\"idempotent_replay\":false,\"event_key\":\"" + Esc(eventKey) +
                  "\",\"model_code\":\"" + Esc(modelCode) + "\",\"zone_key\":\"" + Esc(zoneKey) +
                  "\",\"spawned_count\":" + std::to_string(spawned) + ",\"instance_ids\":" + idsJson + "}");
    }, rl);

    // 3. GET /api/models/instances?zone_key=...&model_code=... — 拉取区域实时实例状态（刷新可还原坍塌/残血/挂载）
    http.Route("GET", "/api/models/instances", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S zoneKey = QStr(r.query, "zone_key"), modelCode = QStr(r.query, "model_code");
        S minX = QStr(r.query, "min_x"), maxX = QStr(r.query, "max_x");
        S minZ = QStr(r.query, "min_z"), maxZ = QStr(r.query, "max_z");
        S chunkX = QStr(r.query, "chunk_x"), chunkZ = QStr(r.query, "chunk_z"), chunkSz = QStr(r.query, "chunk_size");
        int64_t limit = 200, offset = 0;
        {
            S ls = QStr(r.query, "limit"), os = QStr(r.query, "offset");
            if (!ls.empty()) FJ::StrictInt64(ls, limit);
            if (!os.empty()) FJ::StrictInt64(os, offset);
            if (limit < 1) limit = 1;
            if (limit > 1000) limit = 1000;
            if (offset < 0) offset = 0;
        }
        if (minX.empty() && !chunkX.empty() && !chunkZ.empty()) {
            double cx = std::strtod(chunkX.c_str(), nullptr);
            double cz = std::strtod(chunkZ.c_str(), nullptr);
            double sz = chunkSz.empty() ? 64.0 : std::max(8.0, std::strtod(chunkSz.c_str(), nullptr));
            minX = Num(cx * sz); maxX = Num((cx + 1.0) * sz);
            minZ = Num(cz * sz); maxZ = Num((cz + 1.0) * sz);
        }
        std::vector<S> params;
        S where = "WHERE 1=1";
        auto addCond = [&](const char* expr, const S& val) {
            params.push_back(val);
            where += " AND " + S(expr) + "$" + std::to_string(params.size());
        };
        if (!zoneKey.empty()) addCond("zone_key=", zoneKey);
        if (!modelCode.empty()) addCond("model_code=", modelCode);
        if (!minX.empty() && !maxX.empty() && !minZ.empty() && !maxZ.empty()) {
            addCond("pos_x>=", minX);
            addCond("pos_x<=", maxX);
            addCond("pos_z>=", minZ);
            addCond("pos_z<=", maxZ);
        }
        params.push_back(std::to_string(limit));
        S limRef = "$" + std::to_string(params.size());
        params.push_back(std::to_string(offset));
        S offRef = "$" + std::to_string(params.size());
        std::lock_guard<std::mutex> g(s->Mutex());
        PGresult* res = s->Query(
            ("SELECT id,instance_key,model_table,model_code,zone_key,owner_uid,pos_x,pos_y,pos_z,yaw,"
            "scale,hp,hp_max,life_state,collapse_stage,wear_pct,time_seed,attachments_json::text,state_json::text,rev "
            "FROM model_instances " + where + " ORDER BY id ASC LIMIT " + limRef + " OFFSET " + offRef).c_str(), params);
        S out = "{\"limit\":" + std::to_string(limit) + ",\"offset\":" + std::to_string(offset) + ",\"instances\":[";
        if (res) {
            for (int i = 0; i < PQntuples(res); ++i) {
                if (i) out += ",";
                auto G = [&](int c) { return S(PQgetvalue(res, i, c)); };
                out += "{\"id\":" + G(0) + ",\"instance_key\":\"" + Esc(G(1)) +
                       "\",\"model_table\":\"" + Esc(G(2)) + "\",\"model_code\":\"" + Esc(G(3)) +
                       "\",\"zone_key\":\"" + Esc(G(4)) + "\",\"owner_uid\":" + G(5) +
                       ",\"pos_x\":" + G(6) + ",\"pos_y\":" + G(7) + ",\"pos_z\":" + G(8) +
                       ",\"yaw\":" + G(9) + ",\"scale\":" + G(10) + ",\"hp\":" + G(11) +
                       ",\"hp_max\":" + G(12) + ",\"life_state\":\"" + Esc(G(13)) +
                       "\",\"collapse_stage\":\"" + Esc(G(14)) + "\",\"wear_pct\":" + G(15) +
                       ",\"time_seed\":" + G(16) + ",\"attachments\":" + G(17) +
                       ",\"state\":" + G(18) + ",\"rev\":" + G(19) + "}";
            }
            PQclear(res);
        }
        out += "]}";
        HttpReply(fd, 200, kJ, out);
    }, rp);

    // 4a. GET /api/models/events — 只读拉取区域/实例破坏与修复事件账本（用于刷新重放与审计）
    http.Route("GET", "/api/models/events", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S zone = QStr(r.query, "zone_key"), tid = QStr(r.query, "target_instance_id");
        int lim = std::clamp(std::atoi(QStr(r.query, "limit").c_str()), 1, 500);
        if (QStr(r.query, "limit").empty()) lim = 200;
        std::vector<S> params; S where;
        if (!zone.empty()) { params.push_back(zone); where += (where.empty() ? " WHERE " : " AND ") + S("source_zone_key=$") + std::to_string(params.size()); }
        if (!tid.empty()) { params.push_back(tid); where += (where.empty() ? " WHERE " : " AND ") + S("target_instance_id=$") + std::to_string(params.size()); }
        params.push_back(std::to_string(lim));
        S limRef = "$" + std::to_string(params.size());
        S out = "{\"events\":[";
        std::lock_guard<std::mutex> g(s->Mutex());
        if (PGresult* res = s->Query(
            ("SELECT id,event_key,event_type,actor_instance_id,target_instance_id,source_zone_key,damage,pre_state_json::text,post_state_json::text,EXTRACT(EPOCH FROM created_at)::bigint FROM model_events" +
             where + " ORDER BY id ASC LIMIT " + limRef).c_str(), params)) {
            for (int i = 0; i < PQntuples(res); ++i) {
                auto G = [&](int c) -> S { return PQgetisnull(res, i, c) ? "" : PQgetvalue(res, i, c); };
                if (i) out += ',';
                out += "{\"id\":" + G(0) + ",\"event_key\":\"" + Esc(G(1)) + "\",\"event_type\":\"" + Esc(G(2)) +
                       "\",\"actor_instance_id\":" + G(3) + ",\"target_instance_id\":" + G(4) +
                       ",\"source_zone_key\":\"" + Esc(G(5)) + "\",\"damage\":" + G(6) +
                       ",\"pre_state\":" + (G(7).empty() ? "{}" : G(7)) + ",\"post_state\":" + (G(8).empty() ? "{}" : G(8)) +
                       ",\"created_at\":" + G(9) + "}";
            }
            PQclear(res);
        }
        HttpReply(fd, 200, kJ, out + "]}");
    }, rl);

    // 4. POST /api/models/events — 幂等记录攻击/破坏/坍塌/轰飞砸中双方变动
    http.Route("POST", "/api/models/events", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S eventKey, eventType = "damage", srcZone, landZone, trajJson = "{}";
        int64_t actorId = 0, targetId = 0, damage = 0;
        bool bad = false;
        if (!FJ::Parse(r.body, [&](SV k, SV v, bool st) {
            if (k == "event_key" && st) eventKey = FJ::Str(v);
            else if (k == "event_type" && st) eventType = FJ::Str(v);
            else if (k == "source_zone_key" && st) srcZone = FJ::Str(v);
            else if (k == "landing_zone_key" && st) landZone = FJ::Str(v);
            else if (k == "actor_instance_id" && !st) { if (!FJ::StrictInt64(v, actorId) || actorId < 0) bad = true; }
            else if (k == "target_instance_id" && !st) { if (!FJ::StrictInt64(v, targetId) || targetId < 0) bad = true; }
            else if (k == "damage" && !st) { if (!FJ::StrictInt64(v, damage) || damage < 0 || damage > 1000000) bad = true; }
            else if (k == "trajectory" && !st && !v.empty() && v.front() == '{') trajJson = S(v);
        }) || bad || !KeyOk(eventKey, 120)) {
            return Err(fd, 400, "bad_body");
        }
        std::lock_guard<std::mutex> g(s->Mutex());
        if (PGresult* ex = s->Query("SELECT id, post_state_json::text FROM model_events WHERE event_key=$1", {eventKey})) {
            if (PQntuples(ex) > 0) {
                S eid = PQgetvalue(ex, 0, 0), ps = PQgetvalue(ex, 0, 1);
                PQclear(ex);
                HttpReply(fd, 200, kJ, "{\"idempotent_replay\":true,\"event_id\":" + eid + ",\"post_state\":" + ps + "}");
                return;
            }
            PQclear(ex);
        }
        S preState = "{}", postState = "{}";
        if (targetId > 0) {
            PGresult* tr = s->Query("SELECT hp, hp_max, life_state, collapse_stage FROM model_instances WHERE id=$1",
                                    {std::to_string(targetId)});
            if (tr && PQntuples(tr) > 0) {
                int hp = std::atoi(PQgetvalue(tr, 0, 0)), hpMax = std::atoi(PQgetvalue(tr, 0, 1));
                S ls = PQgetvalue(tr, 0, 2), cs = PQgetvalue(tr, 0, 3);
                PQclear(tr);
                preState = "{\"hp\":" + std::to_string(hp) + ",\"life_state\":\"" + ls + "\",\"collapse_stage\":\"" + cs + "\"}";
                int newHp = eventType == "repair" ? std::min(hpMax, hp + (int)damage) : std::max(0, hp - (int)damage);
                S newLs = newHp <= 0 ? "dead" : (newHp < hpMax ? "injured" : "alive");
                S newCs = StageFromHp(newHp, hpMax);
                postState = "{\"hp\":" + std::to_string(newHp) + ",\"life_state\":\"" + newLs + "\",\"collapse_stage\":\"" + newCs + "\"}";
                if (PGresult* ur = s->Query(
                    "UPDATE model_instances SET hp=$1, life_state=$2, collapse_stage=$3, rev=rev+1, updated_at=NOW() WHERE id=$4",
                    {std::to_string(newHp), newLs, newCs, std::to_string(targetId)})) {
                    PQclear(ur);
                }
            } else if (tr) {
                PQclear(tr);
            }
        }
        S eid = "0";
        if (PGresult* ir = s->Query(
            "INSERT INTO model_events(event_key,event_type,actor_instance_id,target_instance_id,"
            "source_zone_key,landing_zone_key,damage,pre_state_json,post_state_json,trajectory_json) "
            "VALUES($1,$2,$3,$4,$5,$6,$7,$8::jsonb,$9::jsonb,$10::jsonb) RETURNING id",
            {eventKey, eventType, std::to_string(actorId), std::to_string(targetId),
             srcZone, landZone, std::to_string(damage), preState, postState, trajJson})) {
            if (PQntuples(ir) > 0) eid = PQgetvalue(ir, 0, 0);
            PQclear(ir);
        }
        HttpReply(fd, 200, kJ, "{\"idempotent_replay\":false,\"event_id\":" + eid +
                  ",\"event_type\":\"" + Esc(eventType) + "\",\"pre_state\":" + preState +
                  ",\"post_state\":" + postState + "}");
    }, rl);

    // 5. GET/POST /api/models/ledger — 追加式只增账本（按 ledger_key 幂等）
    http.Route("POST", "/api/models/ledger", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S ledgerKey, modelCode, srcRef, dstRef, reason, eventRef;
        int64_t accountId = 0, instId = 0, delta = 0, balAfter = 0;
        bool bad = false;
        if (!FJ::Parse(r.body, [&](SV k, SV v, bool st) {
            if (k == "ledger_key" && st) ledgerKey = FJ::Str(v);
            else if (k == "model_code" && st) modelCode = FJ::Str(v);
            else if (k == "source_ref" && st) srcRef = FJ::Str(v);
            else if (k == "dest_ref" && st) dstRef = FJ::Str(v);
            else if (k == "reason" && st) reason = FJ::Str(v);
            else if (k == "event_ref" && st) eventRef = FJ::Str(v);
            else if (k == "account_id" && !st) { if (!FJ::StrictInt64(v, accountId)) bad = true; }
            else if (k == "instance_id" && !st) { if (!FJ::StrictInt64(v, instId)) bad = true; }
            else if (k == "delta" && !st) { if (!FJ::StrictInt64(v, delta)) bad = true; }
            else if (k == "balance_after" && !st) { if (!FJ::StrictInt64(v, balAfter)) bad = true; }
        }) || bad || !KeyOk(ledgerKey, 120)) {
            return Err(fd, 400, "bad_body");
        }
        std::lock_guard<std::mutex> g(s->Mutex());
        if (PGresult* ex = s->Query("SELECT id, delta, balance_after FROM model_ledger WHERE ledger_key=$1", {ledgerKey})) {
            if (PQntuples(ex) > 0) {
                S id = PQgetvalue(ex, 0, 0), dl = PQgetvalue(ex, 0, 1), ba = PQgetvalue(ex, 0, 2);
                PQclear(ex);
                HttpReply(fd, 200, kJ, "{\"idempotent_replay\":true,\"id\":" + id + ",\"delta\":" + dl + ",\"balance_after\":" + ba + "}");
                return;
            }
            PQclear(ex);
        }
        S id = "0";
        if (PGresult* ir = s->Query(
            "INSERT INTO model_ledger(ledger_key,account_id,instance_id,model_code,delta,balance_after,"
            "source_ref,dest_ref,reason,event_ref) VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9,$10) RETURNING id",
            {ledgerKey, std::to_string(accountId), std::to_string(instId), modelCode,
             std::to_string(delta), std::to_string(balAfter), srcRef, dstRef, reason, eventRef})) {
            if (PQntuples(ir) > 0) id = PQgetvalue(ir, 0, 0);
            PQclear(ir);
        }
        HttpReply(fd, 200, kJ, "{\"idempotent_replay\":false,\"id\":" + id + ",\"ledger_key\":\"" + Esc(ledgerKey) + "\"}");
    }, rl);

    // 6. GET /api/models/eval-time?model_code=...&day=... — 确定性时间种子+变化公式求值（植物生长/建筑老化）
    http.Route("GET", "/api/models/eval-time", false, [&db](int fd, const Request& r) {
        S code = QStr(r.query, "model_code");
        S dayStr = QStr(r.query, "day");
        double day = dayStr.empty() ? 95.0 : std::strtod(dayStr.c_str(), nullptr);
        if (!std::isfinite(day) || day < 0) day = 0;
        if (code == "plant_sakura_tree") {
            double cycle = std::fmod(day, 365.0);
            double bloom = std::max(0.0, 1.0 - std::abs(cycle - 95.0) / 30.0);
            double scale = std::min(1.45, 0.85 + day * 0.0025);
            HttpReply(fd, 200, kJ, "{\"model_code\":\"plant_sakura_tree\",\"time_seed\":20260401,"
                      "\"change_formula\":\"seasonal_growth\",\"day\":" + Num(day) +
                      ",\"scale\":" + Num(scale) + ",\"bloom_intensity\":" + Num(bloom) + "}");
            return;
        }
        if (code == "bld_old_warehouse") {
            double years = day / 365.0;
            double rust = std::min(0.92, years * 0.06);
            int hp = std::max(80, 450 - (int)std::round(years * 8.0));
            HttpReply(fd, 200, kJ, "{\"model_code\":\"bld_old_warehouse\",\"time_seed\":20200101,"
                      "\"change_formula\":\"weathering_decay\",\"day\":" + Num(day) +
                      ",\"rust_ratio\":" + Num(rust) + ",\"effective_hp\":" + std::to_string(hp) +
                      ",\"collapse_stage\":\"" + StageFromHp(hp, 450) + "\"}");
            return;
        }
        HttpReply(fd, 200, kJ, "{\"model_code\":\"" + Esc(code) + "\",\"day\":" + Num(day) +
                  ",\"change_formula\":\"none\",\"scale\":1.0}");
    }, rp);

    // 7. GET /api/animations?model_code=... — 动作库正本与模型挂载清单（只读公开）
    http.Route("GET", "/api/animations", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S modelCode = QStr(r.query, "model_code");
        std::lock_guard<std::mutex> g(s->Mutex());
        S out = "{\"animations\":[";
        if (PGresult* ar = s->Query(
            "SELECT anim_code,name,mount_type,clip_source,clip_name,duration_s,loop_mode,skeleton_type,prop_code,weapon_prop,weapon_bone,version "
            "FROM animation_library WHERE enabled=TRUE ORDER BY anim_code LIMIT 500", {})) {
            for (int i = 0; i < PQntuples(ar); ++i) {
                if (i) out += ",";
                auto G = [&](int c) { return S(PQgetvalue(ar, i, c)); };
                out += "{\"anim_code\":\"" + Esc(G(0)) + "\",\"name\":\"" + Esc(G(1)) +
                       "\",\"mount_type\":\"" + Esc(G(2)) +
                       "\",\"clip_source\":\"" + Esc(G(3)) + "\",\"clip_name\":\"" + Esc(G(4)) +
                       "\",\"duration\":" + G(5) + ",\"loop\":" + (G(6) == "repeat" ? "true" : "false") +
                       ",\"skeleton_type\":\"" + Esc(G(7)) + "\",\"prop_code\":\"" + Esc(G(8)) +
                       "\",\"weapon_prop\":\"" + Esc(G(9)) + "\",\"weapon_bone\":\"" + Esc(G(10)) +
                       "\",\"version\":\"" + Esc(G(11)) + "\"}";
            }
            PQclear(ar);
        }
        out += "],\"mounts\":[";
        PGresult* mr = modelCode.empty()
            ? s->Query(
                "SELECT m.model_code,m.state,m.anim_code,a.name,a.clip_source,a.clip_name,"
                "a.duration_s,a.loop_mode,m.priority,m.speed_scale,a.skeleton_type,m.retarget_profile,a.version "
                "FROM model_animation_mounts m JOIN animation_library a ON a.anim_code=m.anim_code "
                "WHERE m.enabled=TRUE AND a.enabled=TRUE ORDER BY m.model_code, m.state, m.priority DESC LIMIT 2000", {})
            : s->Query(
                "SELECT m.model_code,m.state,m.anim_code,a.name,a.clip_source,a.clip_name,"
                "a.duration_s,a.loop_mode,m.priority,m.speed_scale,a.skeleton_type,m.retarget_profile,a.version "
                "FROM model_animation_mounts m JOIN animation_library a ON a.anim_code=m.anim_code "
                "WHERE m.model_code=$1 AND m.enabled=TRUE AND a.enabled=TRUE ORDER BY m.state, m.priority DESC LIMIT 200", {modelCode});
        if (mr) {
            for (int i = 0; i < PQntuples(mr); ++i) {
                if (i) out += ",";
                auto G = [&](int c) { return S(PQgetvalue(mr, i, c)); };
                out += "{\"model_code\":\"" + Esc(G(0)) + "\",\"state\":\"" + Esc(G(1)) +
                       "\",\"anim_code\":\"" + Esc(G(2)) + "\",\"name\":\"" + Esc(G(3)) +
                       "\",\"clip_source\":\"" + Esc(G(4)) + "\",\"clip_name\":\"" + Esc(G(5)) +
                       "\",\"duration\":" + G(6) + ",\"loop\":" + (G(7) == "repeat" ? "true" : "false") +
                       ",\"priority\":" + G(8) + ",\"speed_scale\":" + G(9) +
                       ",\"skeleton_type\":\"" + Esc(G(10)) + "\",\"retarget_profile\":\"" + Esc(G(11)) +
                       "\",\"version\":\"" + Esc(G(12)) + "\"}";
            }
            PQclear(mr);
        }
        out += "]}";
        HttpReplyEx(fd, 200, kJ, out, "Cache-Control: public, max-age=30\r\n");
    }, rp);
}
