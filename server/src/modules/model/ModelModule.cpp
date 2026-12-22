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
S PhysJson(PGresult* r, int i, int c, bool h = true) {
    auto V = [&](int k) { return PQgetisnull(r, i, c + k) ? S("") : S(PQgetvalue(r, i, c + k)); };
    S px = V(4); if (px.empty()) px = "{}";
    return S(",\"is_static\":") + (V(0)=="t"?"true":"false") + ",\"mass_kg\":" + (PQgetisnull(r,i,c+1)?S("null"):V(1)) +
           ",\"restitution\":" + (V(2).empty()?".2":V(2)) + ",\"friction\":" + (V(3).empty()?".7":V(3)) +
           ",\"collision_proxy\":" + px + ",\"launch_threshold_mps\":" + (V(5).empty()?"4":V(5)) +
           ",\"cog_y_m\":" + (V(6).empty()?".85":V(6)) + (h ? (",\"content_hash\":\"" + Esc(V(7)) + "\"") : "");
}
constexpr const char* kP = ",is_static,mass_kg,restitution,friction,collision_proxy::text,launch_threshold_mps,cog_y_m,trim(content_hash)";
}  // namespace

void RegisterModelModule(HttpServer& http, Database& db, ServerClock& clock) {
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
            PGresult* res = s->Query((S(
                "SELECT model_code,sub_type,name,height_m,weight_kg,body_type,hp_max,life_state,"
                "move_speed,run_speed,fly_speed,jump_speed,attack,defense,base_level,exp_reward,"
                "role_behavior::text,resource_manifest::text,generator_code,draw_spec::text,"
                "time_seed,change_formula,change_params::text,"
                "model_format,jsd_path,builder_id,spatial_spec::text,bbox_spec::text,model_version,pricing_tier,price,"
                "COALESCE((SELECT jsonb_agg(jsonb_build_object("
                "'state',m.state,'anim_code',a.anim_code,'name',a.name,'clip_source',a.clip_source,'clip_name',a.clip_name,"
                "'duration',a.duration_s,'loop',(a.loop_mode='repeat'),'speed_scale',m.speed_scale,'stride',m.stride,'priority',m.priority,"
                "'mount_type',m.mount_type,'skeleton_type',a.skeleton_type,'retarget_profile',m.retarget_profile,'prop_code',a.prop_code,'weapon_prop',CASE WHEN m.weapon_override<>'' THEN m.weapon_override ELSE a.weapon_prop END,'weapon_bone',a.weapon_bone,'version',a.version) "
                "ORDER BY m.state, m.priority DESC, a.anim_code) "
                "FROM model_animation_mounts m JOIN animation_library a ON a.anim_code=m.anim_code "
                "WHERE m.model_code=living_models.model_code AND m.enabled=TRUE AND a.enabled=TRUE), '[]'::jsonb)::text") + kP +
                " FROM living_models WHERE enabled=TRUE ORDER BY sub_type, model_code LIMIT 1000").c_str(), {});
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
                           ",\"bbox_spec\":" + G(27) + ",\"model_version\":\"" + Esc(G(28)) + "\",\"pricing_tier\":\"" + Esc(G(29)) + "\",\"price\":" + G(30) + ",\"animation_mounts\":" + G(31) + PhysJson(res, i, 32) + "}";
                }
                PQclear(res);
            }
            out += "]";
        };
        auto addBuilding = [&]() {
            PGresult* res = s->Query((S(
                "SELECT model_code,name,array_to_json(categories)::text,hp_max,collapse_stages::text,"
                "resource_manifest::text,generator_code,draw_spec::text,time_seed,change_formula,change_params::text,"
                "model_format,jsd_path,builder_id,spatial_spec::text,bbox_spec::text,model_version") + kP +
                " FROM building_models WHERE enabled=TRUE ORDER BY model_code LIMIT 1000").c_str(), {});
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
                           ",\"bbox_spec\":" + G(15) + ",\"model_version\":\"" + Esc(G(16)) + "\"" + PhysJson(res, i, 17) + "}";
                }
                PQclear(res);
            }
            out += "]";
        };
        auto addVehObj = [&]() {
            PGresult* res = s->Query((S(
                "SELECT model_code,sub_type,name,durability_max,wear_rate,resource_manifest::text,"
                "generator_code,draw_spec::text,time_seed,change_formula,change_params::text,"
                "model_format,jsd_path,builder_id,spatial_spec::text,bbox_spec::text,model_version") + kP +
                " FROM vehicle_object_models WHERE enabled=TRUE ORDER BY sub_type, model_code LIMIT 1000").c_str(), {});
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
                           ",\"bbox_spec\":" + G(15) + ",\"model_version\":\"" + Esc(G(16)) + "\"" + PhysJson(res, i, 17) + "}";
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

    http.Route("GET","/api/models/manifest",false,[&db](int fd,const Request& r){
        if(!db.Connected())return Err(fd,503,"db_down"); auto*s=db.Router().Route(DbRole::Meta); if(!s)return Err(fd,503,"db_down");
        S items="["; uint64_t eh=14695981039346656037ULL; int cnt=0;
        { std::lock_guard<std::mutex> g(s->Mutex());
          for(const char*t:{"living_models","building_models","vehicle_object_models"}){
            if(PGresult*res=s->Query((S("SELECT model_code,model_version,trim(content_hash),updated_at::text,model_format,COALESCE(NULLIF(jsd_path,''),resource_manifest->>'glb','')")+kP+" FROM "+t+" WHERE enabled=TRUE ORDER BY model_code LIMIT 1000").c_str(),{})){
              for(int i=0;i<PQntuples(res);++i){ if(cnt++)items+=","; auto G=[&](int c){return S(PQgetvalue(res,i,c));};
                for(unsigned char ch:G(0)+G(1)+G(2)){eh^=ch;eh*=1099511628211ULL;}
                items+=S("{\"table\":\"")+t+"\",\"model_code\":\""+Esc(G(0))+"\",\"model_version\":\""+Esc(G(1))+"\",\"content_hash\":\""+Esc(G(2))+"\",\"updated_at\":\""+Esc(G(3))+"\",\"model_format\":\""+Esc(G(4))+"\",\"url\":\""+Esc(G(5))+"\",\"physics\":{"+PhysJson(res,i,6,false).substr(1)+"}}";
              } PQclear(res);
            }
          }
        }
        char eb[24]; std::snprintf(eb,sizeof(eb),"\"r25-%016llx\"",(unsigned long long)eh);
        if(r.Header("if-none-match")==eb)return HttpReplyEx(fd,304,kJ,"",S("ETag: ")+eb+"\r\n");
        HttpReplyEx(fd,200,kJ,"{\"manifest_version\":\"r25\",\"count\":"+std::to_string(cnt)+",\"items\":"+items+"]}",S("ETag: ")+eb+"\r\nCache-Control: public, max-age=30\r\n");
    },rp);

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
        S qCountry = QStr(r.query, "country"), qProv = QStr(r.query, "province"), qRegion = QStr(r.query, "region");
        S qCx = QStr(r.query, "cx"), qCz = QStr(r.query, "cz"), qRad = QStr(r.query, "r");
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
        if (!qCountry.empty()) { params.push_back(qCountry); where += " AND region_id IN (SELECT id FROM world_regions WHERE country_code=$" + std::to_string(params.size()) + " AND deleted_at IS NULL)"; }
        if (!qProv.empty()) { params.push_back(qProv); where += " AND region_id IN (SELECT id FROM world_regions WHERE subdivision_code=$" + std::to_string(params.size()) + " AND deleted_at IS NULL)"; }
        if (!qRegion.empty()) { params.push_back(qRegion); where += " AND region_id IN (SELECT id FROM world_regions WHERE (region_code=$" + std::to_string(params.size()) + " OR id::text=$" + std::to_string(params.size()) + ") AND deleted_at IS NULL)"; }
        if (!qCx.empty() && !qCz.empty() && !qRad.empty()) {
            params.push_back(qCx); S cxR = "$" + std::to_string(params.size());
            params.push_back(qCz); S czR = "$" + std::to_string(params.size());
            params.push_back(qRad); S rR = "$" + std::to_string(params.size());
            where += " AND ((pos_x-" + cxR + "::double precision)*(pos_x-" + cxR + "::double precision)+(pos_z-" + czR + "::double precision)*(pos_z-" + czR + "::double precision))<=(" + rR + "::double precision*" + rR + "::double precision)";
        }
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
        S regMap = "{";
        if (PGresult* rr = s->Query("SELECT id,region_code,country_code,subdivision_code,region_name,display_name FROM world_regions WHERE deleted_at IS NULL", {})) {
            for (int i = 0; i < PQntuples(rr); ++i) {
                if (i) regMap += ",";
                regMap += "\"" + S(PQgetvalue(rr,i,0)) + "\":{\"code\":\"" + Esc(PQgetvalue(rr,i,1)) + "\",\"country\":\"" + Esc(PQgetvalue(rr,i,2)) + "\",\"province\":\"" + Esc(PQgetvalue(rr,i,3)) + "\",\"name\":\"" + Esc(PQgetvalue(rr,i,4)) + "\",\"display\":\"" + Esc(PQgetvalue(rr,i,5)) + "\"}";
            }
            PQclear(rr);
        }
        regMap += "}";
        PGresult* res = s->Query(
            ("SELECT id,instance_key,model_table,model_code,zone_key,owner_uid,pos_x,pos_y,pos_z,yaw,"
            "scale,hp,hp_max,life_state,collapse_stage,wear_pct,time_seed,attachments_json::text,state_json::text,rev,COALESCE(region_id,0) "
            "FROM model_instances " + where + " ORDER BY id ASC LIMIT " + limRef + " OFFSET " + offRef).c_str(), params);
        S out = "{\"limit\":" + std::to_string(limit) + ",\"offset\":" + std::to_string(offset) + ",\"regions\":" + regMap + ",\"instances\":[";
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
                       ",\"state\":" + G(18) + ",\"rev\":" + G(19) + ",\"region_id\":" + G(20) + "}";
            }
            PQclear(res);
        }
        out += "]}";
        HttpReply(fd, 200, kJ, out);
    }, rp);

    // 4a. GET /api/models/events — 只读拉取破坏与修复事件账本（路由至 DbRole::Audit）
    http.Route("GET", "/api/models/events", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Audit);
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

    // 5. POST /api/models/ledger — 追加式只增账本（路由至 DbRole::Audit，按 ledger_key 幂等）
    http.Route("POST", "/api/models/ledger", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Audit);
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

    // 6b. GET /api/models/traffic?zone_key=yokohama_core&map_id=0 — 后端按地图道路+载具表+时间种子幂等生成车辆实例（汽车24+单车6+摩托6=36）
    http.Route("GET", "/api/models/traffic", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S zoneKey = QStr(r.query, "zone_key");
        if (zoneKey.empty() || !KeyOk(zoneKey, 64)) zoneKey = "yokohama_core";
        int64_t mapId = 0;
        { S ms = QStr(r.query, "map_id"); if (!ms.empty()) FJ::StrictInt64(ms, mapId); }

        struct VehDef {
            S code, name, glb, kind, phys;
            double targetH = 1.5, maxSpeed = 22.0, cruiseMin = 7.5, cruiseMax = 10.3, laneOffset = 1.8, radius = 1.55;
            int seats = 4; bool requiresRider = false; S bboxJson = "{}";
        };
        std::vector<VehDef> defs;
        std::unordered_map<S, size_t> defIdx;
        int carCount = 24, bikeCount = 6, mopedCount = 6;
        int64_t seed = 20261218;
        int roadCount = 0;
        // 从 road_segments 派生 4 条环线坐标（道路表变动自动跟随）
        double coreMinX = -116.0, coreMaxX = 74.0, eastMaxX = 126.0;
        double southZ = -40.0, mainZ = 0.0, northZ = 52.0;
        double outerMinX = -220.0, outerMaxX = 220.0, outerMinZ = -100.0, outerMaxZ = 140.0;

        struct InstOverride { double x = 0, y = 0, z = 0, yaw = 0, wear = 0; S state; };
        std::unordered_map<S, InstOverride> overrides;

        {
            std::lock_guard<std::mutex> g(s->Mutex());
            if (PGresult* vr = s->Query((S(
                "SELECT model_code, name, COALESCE(NULLIF(resource_manifest->>'glb',''), resource_manifest->>'jsd', ''), "
                "COALESCE(draw_spec->>'kind','car'), COALESCE((draw_spec->>'target_h')::double precision, 1.5), "
                "COALESCE((draw_spec->>'max_speed')::double precision, 22), "
                "COALESCE((draw_spec->>'cruise_min')::double precision, 7.5), "
                "COALESCE((draw_spec->>'cruise_max')::double precision, 10.3), "
                "COALESCE((draw_spec->>'lane_offset')::double precision, 1.8), "
                "COALESCE((draw_spec->>'radius')::double precision, 1.55), "
                "COALESCE((draw_spec->>'seats')::int, 4), "
                "COALESCE((draw_spec->>'requires_rider')::boolean, false), "
                "COALESCE(bbox_spec::text, '{}')") + kP +
                " FROM vehicle_object_models WHERE sub_type='vehicle' AND enabled=TRUE ORDER BY time_seed ASC, model_code ASC LIMIT 64").c_str(), {})) {
                for (int i = 0; i < PQntuples(vr); ++i) {
                    VehDef d;
                    d.code = PQgetvalue(vr, i, 0);
                    d.name = PQgetvalue(vr, i, 1);
                    d.glb = PQgetvalue(vr, i, 2);
                    d.kind = PQgetvalue(vr, i, 3);
                    d.targetH = std::strtod(PQgetvalue(vr, i, 4), nullptr);
                    d.maxSpeed = std::strtod(PQgetvalue(vr, i, 5), nullptr);
                    d.cruiseMin = std::strtod(PQgetvalue(vr, i, 6), nullptr);
                    d.cruiseMax = std::strtod(PQgetvalue(vr, i, 7), nullptr);
                    d.laneOffset = std::strtod(PQgetvalue(vr, i, 8), nullptr);
                    d.radius = std::strtod(PQgetvalue(vr, i, 9), nullptr);
                    d.seats = std::atoi(PQgetvalue(vr, i, 10));
                    d.requiresRider = (S(PQgetvalue(vr, i, 11)) == "t");
                    d.bboxJson = PQgetvalue(vr, i, 12);
                    d.phys = PhysJson(vr, i, 13);
                    if (!d.glb.empty()) {
                        defIdx[d.code] = defs.size();
                        defs.push_back(std::move(d));
                    }
                }
                PQclear(vr);
            }
            if (PGresult* gr = s->Query(
                "SELECT COALESCE((formula_params->>'car_count')::int, 24), "
                "COALESCE((formula_params->>'bike_count')::int, 6), "
                "COALESCE((formula_params->>'moped_count')::int, 6), "
                "COALESCE((formula_params->>'seed')::bigint, 20261218), max_active "
                "FROM model_generators WHERE generator_code='gen_city_traffic' AND enabled=TRUE LIMIT 1", {})) {
                if (PQntuples(gr) > 0) {
                    carCount = std::max(0, std::min(120, std::atoi(PQgetvalue(gr, 0, 0))));
                    bikeCount = std::max(0, std::min(40, std::atoi(PQgetvalue(gr, 0, 1))));
                    mopedCount = std::max(0, std::min(40, std::atoi(PQgetvalue(gr, 0, 2))));
                    seed = std::strtoll(PQgetvalue(gr, 0, 3), nullptr, 10);
                    int maxAct = std::atoi(PQgetvalue(gr, 0, 4));
                    if (maxAct > 0 && carCount + bikeCount + mopedCount > maxAct) {
                        carCount = std::max(0, maxAct - bikeCount - mopedCount);
                    }
                }
                PQclear(gr);
            }
            if (PGresult* rr = s->Query(
                "SELECT x1_mm, z1_mm, x2_mm, z2_mm FROM road_segments "
                "WHERE map_id=$1 AND deleted_at IS NULL AND kind NOT IN ('elevated','bridge') ORDER BY id LIMIT 200",
                {std::to_string(mapId)})) {
                roadCount = PQntuples(rr);
                double rMinX = 1e9, rMaxX = -1e9, rMinZ = 1e9, rMaxZ = -1e9;
                for (int i = 0; i < roadCount; ++i) {
                    double x1 = std::strtod(PQgetvalue(rr, i, 0), nullptr) / 1000.0;
                    double z1 = std::strtod(PQgetvalue(rr, i, 1), nullptr) / 1000.0;
                    double x2 = std::strtod(PQgetvalue(rr, i, 2), nullptr) / 1000.0;
                    double z2 = std::strtod(PQgetvalue(rr, i, 3), nullptr) / 1000.0;
                    rMinX = std::min({rMinX, x1, x2}); rMaxX = std::max({rMaxX, x1, x2});
                    rMinZ = std::min({rMinZ, z1, z2}); rMaxZ = std::max({rMaxZ, z1, z2});
                }
                if (roadCount > 0 && rMaxX > rMinX && rMaxZ > rMinZ) {
                    outerMinX = std::max(-240.0, std::min(-160.0, rMinX * 0.6));
                    outerMaxX = std::min(240.0, std::max(160.0, rMaxX * 0.6));
                    outerMinZ = std::max(-120.0, std::min(-80.0, rMinZ * 0.45));
                    outerMaxZ = std::min(160.0, std::max(100.0, rMaxZ * 0.5));
                }
                PQclear(rr);
            }
            if (PGresult* ir = s->Query(
                "SELECT instance_key, pos_x, pos_y, pos_z, yaw, wear_pct, COALESCE(state_json->>'drive_state','') "
                "FROM model_instances WHERE model_table='vehicle_object_models' AND zone_key=$1 AND instance_key LIKE 'veh_inst_%' LIMIT 200",
                {zoneKey})) {
                for (int i = 0; i < PQntuples(ir); ++i) {
                    InstOverride ov;
                    ov.x = std::strtod(PQgetvalue(ir, i, 1), nullptr);
                    ov.y = std::strtod(PQgetvalue(ir, i, 2), nullptr);
                    ov.z = std::strtod(PQgetvalue(ir, i, 3), nullptr);
                    ov.yaw = std::strtod(PQgetvalue(ir, i, 4), nullptr);
                    ov.wear = std::strtod(PQgetvalue(ir, i, 5), nullptr);
                    ov.state = PQgetvalue(ir, i, 6);
                    overrides[PQgetvalue(ir, i, 0)] = ov;
                }
                PQclear(ir);
            }
        }

        // 按 sub_type='vehicle' 表内容分类（不硬编码前端模型清单）
        std::vector<const VehDef*> carDefs, bikeDefs, mopedDefs;
        for (const auto& d : defs) {
            if (d.kind == "bike") bikeDefs.push_back(&d);
            else if (d.kind == "moped") mopedDefs.push_back(&d);
            else carDefs.push_back(&d);
        }

        const char* riderPool[6] = {"char_woman","char_office","char_runner","char_worker","char_nurse","char_doctor"};
        struct LoopSpec { const char* id; double pts[4][2]; };
        LoopSpec loops[4] = {
            {"A", {{coreMinX, mainZ}, {coreMaxX, mainZ}, {coreMaxX, southZ}, {coreMinX, southZ}}},
            {"B", {{coreMinX, northZ}, {coreMaxX, northZ}, {coreMaxX, mainZ}, {coreMinX, mainZ}}},
            {"C", {{coreMaxX, mainZ}, {eastMaxX, mainZ}, {eastMaxX, southZ}, {coreMaxX, southZ}}},
            {"D", {{outerMinX, outerMinZ}, {outerMaxX, outerMinZ}, {outerMaxX, outerMaxZ}, {outerMinX, outerMaxZ}}}
        };

        auto emitPt = [&](double x, double z) { return "[" + Num(x) + "," + Num(z) + "]"; };
        S out = "{\"zone_key\":\"" + Esc(zoneKey) + "\",\"map_id\":" + std::to_string(mapId) +
                ",\"generator\":{\"code\":\"gen_city_traffic\",\"car_count\":" + std::to_string(carCount) +
                ",\"bike_count\":" + std::to_string(bikeCount) + ",\"moped_count\":" + std::to_string(mopedCount) +
                ",\"total\":" + std::to_string(carCount + bikeCount + mopedCount) +
                ",\"seed\":" + std::to_string(seed) + ",\"road_count\":" + std::to_string(roadCount) + "},\"loops\":{";
        for (int li = 0; li < 4; ++li) {
            if (li) out += ",";
            out += "\"" + S(loops[li].id) + "\":[";
            for (int pi = 0; pi < 4; ++pi) {
                if (pi) out += ",";
                out += emitPt(loops[li].pts[pi][0], loops[li].pts[pi][1]);
            }
            out += "]";
        }
        out += "},\"models\":[";
        for (size_t i = 0; i < defs.size(); ++i) {
            if (i) out += ",";
            const auto& d = defs[i];
            out += "{\"model_code\":\"" + Esc(d.code) + "\",\"name\":\"" + Esc(d.name) +
                   "\",\"url\":\"" + Esc(d.glb) + "\",\"kind\":\"" + Esc(d.kind) +
                   "\",\"target_h\":" + Num(d.targetH) + ",\"seats\":" + std::to_string(d.seats) +
                   ",\"max_speed\":" + Num(d.maxSpeed) + ",\"lane_offset\":" + Num(d.laneOffset) +
                   ",\"radius\":" + Num(d.radius) + d.phys +
                   ",\"requires_rider\":" + (d.requiresRider ? "true" : "false") + ",\"bbox\":" + d.bboxJson + "}";
        }
        out += "],\"instances\":[";

        int instCount = 0;
        auto pushInst = [&](const S& instKey, const VehDef* d, const char* loopId, bool rev, double sFrac, double spd, const char* riderCode, double laneOv = -1.0) {
            if (!d) return;
            if (instCount++) out += ",";
            auto it = overrides.find(instKey);
            bool hasOv = (it != overrides.end() && it->second.state == "parked");
            out += "{\"instance_key\":\"" + Esc(instKey) + "\",\"model_code\":\"" + Esc(d->code) +
                   "\",\"kind\":\"" + Esc(d->kind) + "\",\"url\":\"" + Esc(d->glb) +
                   "\",\"target_h\":" + Num(d->targetH) + ",\"loop\":\"" + S(loopId) +
                   "\",\"reverse\":" + (rev ? "true" : "false") + ",\"lane_offset\":" + Num(laneOv > 0 ? laneOv : d->laneOffset) +
                   ",\"s_frac\":" + Num(sFrac) + ",\"speed\":" + Num(spd) +
                   ",\"max_speed\":" + Num(d->maxSpeed) + ",\"radius\":" + Num(d->radius) +
                   ",\"seats\":" + std::to_string(d->seats) + ",\"rider_model_code\":\"" + Esc(riderCode ? riderCode : "") +
                   "\",\"state\":\"" + (hasOv ? "parked" : "auto") + "\"";
            if (hasOv) {
                out += ",\"pos_x\":" + Num(it->second.x) + ",\"pos_y\":" + Num(it->second.y) +
                       ",\"pos_z\":" + Num(it->second.z) + ",\"yaw\":" + Num(it->second.yaw) +
                       ",\"wear_pct\":" + Num(it->second.wear);
            }
            out += "}";
        };

        // 汽车 24 辆：按道路环线均匀双向分布，种子幂等
        const char* carLoopSeq[12] = {"A","A","A","A","B","B","B","B","C","C","D","D"};
        const bool carRevSeq[12]   = {false,false,true,true,false,false,true,true,false,true,false,true};
        if (!carDefs.empty()) {
            for (int i = 0; i < carCount; ++i) {
                const VehDef* d = carDefs[(static_cast<size_t>(i) + static_cast<size_t>(seed % 7)) % carDefs.size()];
                const char* lid = carLoopSeq[i % 12];
                bool rev = carRevSeq[i % 12];
                double sFrac = std::fmod(i * 0.213 + ((seed % 97) / 970.0), 1.0);
                double spd = d->cruiseMin + (i % 3) * ((d->cruiseMax - d->cruiseMin) * 0.48);
                double carLane = (i % 2 == 0) ? 1.75 : 5.25;
                pushInst("veh_inst_car_" + std::to_string(i + 1), d, lid, rev, sFrac, spd, "", carLane);
            }
        }
        // 单车 6 辆（挂载活体骑手模型编号）
        const char* bikeLoops[6] = {"A","A","A","B","B","B"};
        const bool bikeRevs[6]   = {false,false,true,false,false,true};
        if (!bikeDefs.empty()) {
            for (int i = 0; i < bikeCount; ++i) {
                const VehDef* d = bikeDefs[i % bikeDefs.size()];
                double sFrac = std::fmod(i * 0.41 + 0.13, 1.0);
                double spd = d->cruiseMin + (i % 3) * 0.4;
                pushInst("veh_inst_bike_" + std::to_string(i + 1), d, bikeLoops[i % 6], bikeRevs[i % 6], sFrac, spd, riderPool[i % 6]);
            }
        }
        // 摩托 6 辆（挂载活体骑手模型编号）
        const char* mopedLoops[6] = {"A","A","B","B","C","D"};
        const bool mopedRevs[6]   = {true,true,false,false,true,true};
        if (!mopedDefs.empty()) {
            for (int i = 0; i < mopedCount; ++i) {
                const VehDef* d = mopedDefs[i % mopedDefs.size()];
                double sFrac = std::fmod(i * 0.43 + 0.29, 1.0);
                double spd = d->cruiseMin + (i % 3) * 1.1;
                pushInst("veh_inst_moped_" + std::to_string(i + 1), d, mopedLoops[i % 6], mopedRevs[i % 6], sFrac, spd, riderPool[(i + 3) % 6]);
            }
        }
        out += "]}";
        HttpReplyEx(fd, 200, kJ, out, "Cache-Control: public, max-age=15\r\n");
    }, rp);

    // 6c. POST /api/models/traffic/state — 玩家驾驶下车/载具磨损状态回存后端 model_instances
    http.Route("POST", "/api/models/traffic/state", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S instKey, modelCode, zoneKey = "yokohama_core", driveState = "parked";
        double posX = 0, posY = 0, posZ = 0, yaw = 0, wear = 0;
        if (!FJ::Parse(r.body, [&](SV k, SV v, bool st) {
            if (k == "instance_key" && st) instKey = FJ::Str(v);
            else if (k == "model_code" && st) modelCode = FJ::Str(v);
            else if (k == "zone_key" && st) zoneKey = FJ::Str(v);
            else if (k == "state" && st) driveState = FJ::Str(v);
            else if (k == "pos_x" && !st) posX = std::strtod(S(v).c_str(), nullptr);
            else if (k == "pos_y" && !st) posY = std::strtod(S(v).c_str(), nullptr);
            else if (k == "pos_z" && !st) posZ = std::strtod(S(v).c_str(), nullptr);
            else if (k == "yaw" && !st) yaw = std::strtod(S(v).c_str(), nullptr);
            else if (k == "wear_pct" && !st) wear = std::max(0.0, std::min(100.0, std::strtod(S(v).c_str(), nullptr)));
        }) || !KeyOk(instKey, 120) || !KeyOk(modelCode, 64) || !KeyOk(zoneKey, 64)) {
            return Err(fd, 400, "bad_body");
        }
        S stateJson = "{\"drive_state\":\"" + Esc(driveState) + "\"}";
        std::lock_guard<std::mutex> g(s->Mutex());
        if (PGresult* ir = s->Query(
            "INSERT INTO model_instances(instance_key,model_table,model_code,zone_key,owner_uid,"
            "pos_x,pos_y,pos_z,yaw,wear_pct,state_json) "
            "VALUES($1,'vehicle_object_models',$2,$3,0,$4,$5,$6,$7,$8,$9::jsonb) "
            "ON CONFLICT (instance_key) DO UPDATE SET pos_x=EXCLUDED.pos_x,pos_y=EXCLUDED.pos_y,"
            "pos_z=EXCLUDED.pos_z,yaw=EXCLUDED.yaw,wear_pct=EXCLUDED.wear_pct,"
            "state_json=EXCLUDED.state_json,rev=model_instances.rev+1,updated_at=NOW()",
            {instKey, modelCode, zoneKey, Num(posX), Num(posY), Num(posZ), Num(yaw), Num(wear), stateJson})) {
            PQclear(ir);
        }
        HttpReply(fd, 200, kJ, "{\"ok\":true,\"instance_key\":\"" + Esc(instKey) + "\",\"state\":\"" + Esc(driveState) + "\"}");
    }, rl);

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
                "a.duration_s,a.loop_mode,m.priority,m.speed_scale,a.skeleton_type,m.retarget_profile,a.version,m.stride "
                "FROM model_animation_mounts m JOIN animation_library a ON a.anim_code=m.anim_code "
                "WHERE m.enabled=TRUE AND a.enabled=TRUE ORDER BY m.model_code, m.state, m.priority DESC LIMIT 2000", {})
            : s->Query(
                "SELECT m.model_code,m.state,m.anim_code,a.name,a.clip_source,a.clip_name,"
                "a.duration_s,a.loop_mode,m.priority,m.speed_scale,a.skeleton_type,m.retarget_profile,a.version,m.stride "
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
                       "\",\"version\":\"" + Esc(G(12)) + "\",\"stride\":" + (PQgetisnull(mr,i,13)?S("null"):G(13)) + "}";
            }
            PQclear(mr);
        }
        out += "]}";
        HttpReplyEx(fd, 200, kJ, out, "Cache-Control: public, max-age=30\r\n");
    }, rp);

    // 8. POST /api/models/demolish — 原子拆楼写接口（鉴权 + FOR UPDATE + expected_rev CAS -> 409 + 稀疏快照 + Audit 账本）
    http.Route("POST", "/api/models/demolish", false, [&db, &clock](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me); rc != 0) return Err(fd, rc, "unauthorized");
        auto* meta = db.Router().Route(DbRole::Meta);
        auto* audit = db.Router().Route(DbRole::Audit);
        if (!meta || !audit) return Err(fd, 503, "db_down");
        S op = "hit", eventKey, toolCode = "sledgehammer", stage = "intact", maskHex, hpJson = "{}";
        int64_t bid = 0, mapId = 0, expRev = 0, intactPct = 100, dmg = 0, hx = 0, hy = 0, hz = 0, revEvt = 0;
        bool bad = false;
        if (!FJ::Parse(r.body, [&](SV k, SV v, bool st) {
            if (k == "op" && st) op = FJ::Str(v);
            else if (k == "event_key" && st) eventKey = FJ::Str(v);
            else if (k == "tool_code" && st) toolCode = FJ::Str(v);
            else if (k == "stage" && st) stage = FJ::Str(v);
            else if (k == "destroyed_mask_hex" && st) maskHex = FJ::Str(v);
            else if (k == "hp_overrides" && !st && !v.empty() && v.front() == '{') hpJson = S(v);
            else if (k == "building_id" && !st) { if (!FJ::StrictInt64(v, bid) || bid <= 0) bad = true; }
            else if (k == "map_id" && !st) { if (!FJ::StrictInt64(v, mapId)) bad = true; }
            else if (k == "expected_rev" && !st) { if (!FJ::StrictInt64(v, expRev) || expRev < 0) bad = true; }
            else if (k == "intact_pct" && !st) { if (!FJ::StrictInt64(v, intactPct) || intactPct < 0 || intactPct > 100) bad = true; }
            else if (k == "damage" && !st) { if (!FJ::StrictInt64(v, dmg) || dmg < 0) bad = true; }
            else if (k == "hit_x_mm" && !st) FJ::StrictInt64(v, hx);
            else if (k == "hit_y_mm" && !st) FJ::StrictInt64(v, hy);
            else if (k == "hit_z_mm" && !st) FJ::StrictInt64(v, hz);
            else if (k == "reverts_event_id" && !st) FJ::StrictInt64(v, revEvt);
        }) || bad || bid <= 0 || !KeyOk(eventKey, 120)) return Err(fd, 400, "bad_demolish_body");
        if (op != "hit" && op != "collapse" && op != "revert" && op != "reset") return Err(fd, 400, "bad_op");
        if (op == "reset") { maskHex.clear(); hpJson = "{}"; stage = "intact"; intactPct = 100; }
        const uint64_t tick = clock.NowTick();
        int64_t curRev = 0, newRev = 1;
        {
            std::lock_guard<std::mutex> g(meta->Mutex());
            if (!meta->BeginTx()) return Err(fd, 500, "tx_begin_err");
            PGresult* cur = meta->Query("SELECT rev, encode(destroyed_mask,'hex'), hp_overrides::text, stage, intact_pct FROM building_damage_snapshots WHERE building_id=$1 FOR UPDATE", {std::to_string(bid)});
            if (cur && PQntuples(cur) > 0) {
                curRev = std::atoll(PQgetvalue(cur, 0, 0));
                if (expRev > 0 && curRev != expRev) {
                    S conflict = "{\"error\":\"rev_conflict\",\"current_rev\":" + std::to_string(curRev) +
                                 ",\"destroyed_mask_hex\":\"" + PQgetvalue(cur,0,1) + "\",\"hp_overrides\":" + PQgetvalue(cur,0,2) +
                                 ",\"stage\":\"" + Esc(PQgetvalue(cur,0,3)) + "\",\"intact_pct\":" + PQgetvalue(cur,0,4) + "}";
                    PQclear(cur); meta->EndTx(0);
                    return HttpReply(fd, 409, kJ, conflict);
                }
                PQclear(cur);
            } else if (cur) { PQclear(cur); }
            newRev = curRev + 1;
            S byteaParam = "\\x" + maskHex;
            bool ok = meta->ExecOk(
                "INSERT INTO building_damage_snapshots(building_id,map_id,rev,destroyed_mask,hp_overrides,stage,intact_pct,updated_at) "
                "VALUES($1,$2,$3,$4::bytea,$5::jsonb,$6,$7,NOW()) "
                "ON CONFLICT(building_id) DO UPDATE SET rev=EXCLUDED.rev,destroyed_mask=EXCLUDED.destroyed_mask,"
                "hp_overrides=EXCLUDED.hp_overrides,stage=EXCLUDED.stage,intact_pct=EXCLUDED.intact_pct,updated_at=NOW()",
                {std::to_string(bid), std::to_string(mapId), std::to_string(newRev), byteaParam, hpJson, stage, std::to_string(intactPct)});
            if (meta->EndTx(ok ? 1 : 0) != (ok ? 1 : 0) || !ok) return Err(fd, 500, "demolish_save_err");
        }
        {
            std::lock_guard<std::mutex> g(audit->Mutex());
            S evType = (op == "hit") ? "destroy" : op;
            if (PGresult* er = audit->Query(
                "INSERT INTO model_events(event_key,event_type,tick,actor_uid,building_id,model_code,tool_code,hit_x_mm,hit_y_mm,hit_z_mm,pre_rev,post_rev,reverts_event_id,source_zone_key,damage) "
                "VALUES($1,$2,$3,$4,$5,'bld_demo_waterfront_2f',$6,$7,$8,$9,$10,$11,$12,'demo_demolition',$13) ON CONFLICT(event_key) DO NOTHING",
                {eventKey, evType, std::to_string(tick), std::to_string(me.uid), std::to_string(bid), toolCode,
                 std::to_string(hx), std::to_string(hy), std::to_string(hz), std::to_string(curRev), std::to_string(newRev), std::to_string(revEvt), std::to_string(dmg)})) PQclear(er);
            if (PGresult* lr = audit->Query(
                "INSERT INTO model_ledger(ledger_key,account_id,instance_id,model_code,delta,balance_after,reason,event_ref,tick,building_id) "
                "VALUES($1,$2,$3,'bld_demo_waterfront_2f',$4,$5,$6,$7,$8,$3) ON CONFLICT(ledger_key) DO NOTHING",
                {"ldg_" + eventKey, std::to_string(me.uid), std::to_string(bid), std::to_string(op == "reset" || op == "revert" ? dmg : -dmg),
                 std::to_string(intactPct), toolCode, eventKey, std::to_string(tick)})) PQclear(lr);
        }
        HttpReply(fd, 200, kJ, "{\"ok\":true,\"building_id\":" + std::to_string(bid) + ",\"rev\":" + std::to_string(newRev) +
                  ",\"tick\":" + std::to_string(tick) + ",\"stage\":\"" + Esc(stage) + "\",\"intact_pct\":" + std::to_string(intactPct) + "}");
    }, rl);

    // 9. GET/POST/DELETE /api/scene/placements — 场景模型选型与摆放持久化（刷新不丢，驱动 /game 与 /map 渲染）
    http.Route("GET", "/api/scene/placements", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S qRegion = QStr(r.query, "region"), qModel = QStr(r.query, "model_code");
        std::vector<S> params; S where = "WHERE deleted_at IS NULL";
        if (!qRegion.empty()) { params.push_back(qRegion); where += " AND region_id IN (SELECT id FROM world_regions WHERE (region_code=$" + std::to_string(params.size()) + " OR id::text=$" + std::to_string(params.size()) + ") AND deleted_at IS NULL)"; }
        if (!qModel.empty()) { params.push_back(qModel); where += " AND model_code=$" + std::to_string(params.size()); }
        std::lock_guard<std::mutex> g(s->Mutex());
        S regMap = "{";
        if (PGresult* rr = s->Query("SELECT id,region_code,country_code,subdivision_code,region_name,display_name FROM world_regions WHERE deleted_at IS NULL", {})) {
            for (int i = 0; i < PQntuples(rr); ++i) {
                if (i) regMap += ",";
                regMap += "\"" + S(PQgetvalue(rr,i,0)) + "\":{\"code\":\"" + Esc(PQgetvalue(rr,i,1)) + "\",\"country\":\"" + Esc(PQgetvalue(rr,i,2)) + "\",\"province\":\"" + Esc(PQgetvalue(rr,i,3)) + "\",\"name\":\"" + Esc(PQgetvalue(rr,i,4)) + "\",\"display\":\"" + Esc(PQgetvalue(rr,i,5)) + "\"}";
            }
            PQclear(rr);
        }
        regMap += "}";
        S arr = "[";
        if (PGresult* res = s->Query(("SELECT id,placement_key,map_id,region_id,model_table,model_code,style_variant,season_override,pos_x_mm,pos_y_mm,pos_z_mm,yaw_mdeg,scale_permille,params_json::text,rev FROM scene_model_placements " + where + " ORDER BY id ASC LIMIT 500").c_str(), params)) {
            for (int i = 0; i < PQntuples(res); ++i) {
                if (i) arr += ",";
                auto G = [&](int c){ return S(PQgetvalue(res,i,c)); };
                arr += "{\"id\":" + G(0) + ",\"placement_key\":\"" + Esc(G(1)) + "\",\"map_id\":" + G(2) + ",\"region_id\":" + G(3) +
                       ",\"model_table\":\"" + Esc(G(4)) + "\",\"model_code\":\"" + Esc(G(5)) + "\",\"style_variant\":\"" + Esc(G(6)) +
                       "\",\"season_override\":\"" + Esc(G(7)) + "\",\"pos_x_mm\":" + G(8) + ",\"pos_y_mm\":" + G(9) + ",\"pos_z_mm\":" + G(10) +
                       ",\"yaw_mdeg\":" + G(11) + ",\"scale_permille\":" + G(12) + ",\"params\":" + G(13) + ",\"rev\":" + G(14) + "}";
            }
            PQclear(res);
        }
        arr += "]";
        HttpReply(fd, 200, kJ, "{\"regions\":" + regMap + ",\"placements\":" + arr + "}");
    }, rp);

    http.Route("POST", "/api/scene/placements", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        AccountRecord me; int64_t uid = 0;
        if (auth::Authenticate(db, r, me) == 0) uid = me.uid;
        S pkey, mtable = "vehicle_object_models", mcode, styleVar = "camp_lush", seasonOv, rcode, paramsJson = "{}";
        int64_t mid = 0, rid = 0, px = 0, py = 0, pz = 0, yaw = 0, sc = 1000;
        bool bad = false;
        if (!FJ::Parse(r.body, [&](SV k, SV v, bool st) {
            if (k == "placement_key" && st) pkey = FJ::Str(v);
            else if (k == "model_table" && st) mtable = FJ::Str(v);
            else if (k == "model_code" && st) mcode = FJ::Str(v);
            else if (k == "style_variant" && st) styleVar = FJ::Str(v);
            else if (k == "season_override" && st) seasonOv = FJ::Str(v);
            else if (k == "region_code" && st) rcode = FJ::Str(v);
            else if (k == "params" && !st && !v.empty() && v.front() == '{') paramsJson = S(v);
            else if (k == "map_id" && !st) FJ::StrictInt64(v, mid);
            else if (k == "region_id" && !st) FJ::StrictInt64(v, rid);
            else if (k == "pos_x_mm" && !st) FJ::StrictInt64(v, px);
            else if (k == "pos_y_mm" && !st) FJ::StrictInt64(v, py);
            else if (k == "pos_z_mm" && !st) FJ::StrictInt64(v, pz);
            else if (k == "yaw_mdeg" && !st) FJ::StrictInt64(v, yaw);
            else if (k == "scale_permille" && !st) FJ::StrictInt64(v, sc);
        }) || bad || !KeyOk(mcode, 64)) return Err(fd, 400, "bad_placement_body");
        if (pkey.empty()) pkey = "plc_" + mcode + "_" + std::to_string((long long)std::time(nullptr));
        if (yaw < 0 || yaw >= 360000) yaw = 0;
        if (sc < 50 || sc > 20000) sc = 1000;
        std::lock_guard<std::mutex> g(s->Mutex());
        if (rid == 0) {
            PGresult* rr = !rcode.empty()
                ? s->Query("SELECT id FROM world_regions WHERE region_code=$1 AND deleted_at IS NULL", {rcode})
                : s->Query("SELECT id FROM world_regions WHERE map_id=$1 AND deleted_at IS NULL AND $2 BETWEEN min_x_mm AND max_x_mm AND $3 BETWEEN min_z_mm AND max_z_mm ORDER BY priority DESC LIMIT 1", {std::to_string(mid), std::to_string(px), std::to_string(pz)});
            if (rr) { if (PQntuples(rr) > 0) rid = std::atoll(PQgetvalue(rr, 0, 0)); PQclear(rr); }
        }
        S outId = "0", outRev = "1";
        PGresult* res = s->Query(
            "INSERT INTO scene_model_placements(placement_key,map_id,region_id,model_table,model_code,style_variant,season_override,pos_x_mm,pos_y_mm,pos_z_mm,yaw_mdeg,scale_permille,params_json,updated_by_uid) "
            "VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13::jsonb,$14) "
            "ON CONFLICT(placement_key) DO UPDATE SET region_id=EXCLUDED.region_id,model_code=EXCLUDED.model_code,style_variant=EXCLUDED.style_variant,"
            "season_override=EXCLUDED.season_override,pos_x_mm=EXCLUDED.pos_x_mm,pos_y_mm=EXCLUDED.pos_y_mm,pos_z_mm=EXCLUDED.pos_z_mm,"
            "yaw_mdeg=EXCLUDED.yaw_mdeg,scale_permille=EXCLUDED.scale_permille,params_json=EXCLUDED.params_json,updated_by_uid=EXCLUDED.updated_by_uid,"
            "rev=scene_model_placements.rev+1,deleted_at=NULL,updated_at=NOW() RETURNING id,rev",
            {pkey, std::to_string(mid), std::to_string(rid), mtable, mcode, styleVar, seasonOv,
             std::to_string(px), std::to_string(py), std::to_string(pz), std::to_string(yaw), std::to_string(sc), paramsJson, std::to_string(uid)});
        if (!res || PQntuples(res) == 0) { if (res) PQclear(res); return Err(fd, 500, "placement_save_err"); }
        outId = PQgetvalue(res, 0, 0); outRev = PQgetvalue(res, 0, 1); PQclear(res);
        HttpReply(fd, 200, kJ, "{\"ok\":true,\"id\":" + outId + ",\"placement_key\":\"" + Esc(pkey) + "\",\"region_id\":" + std::to_string(rid) +
                  ",\"model_code\":\"" + Esc(mcode) + "\",\"style_variant\":\"" + Esc(styleVar) + "\",\"rev\":" + outRev + "}");
    }, rl);

    http.Route("DELETE", "/api/scene/placements", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db_down");
        auto* s = db.Router().Route(DbRole::Meta);
        if (!s) return Err(fd, 503, "db_down");
        S pkey = QStr(r.query, "placement_key");
        if (pkey.empty()) return Err(fd, 400, "missing_placement_key");
        std::lock_guard<std::mutex> g(s->Mutex());
        PGresult* res = s->Query("UPDATE scene_model_placements SET deleted_at=NOW() WHERE placement_key=$1 AND deleted_at IS NULL RETURNING id", {pkey});
        int n = res ? PQntuples(res) : 0; if (res) PQclear(res);
        HttpReply(fd, 200, kJ, "{\"ok\":true,\"deleted\":" + std::to_string(n) + "}");
    }, rl);
}
