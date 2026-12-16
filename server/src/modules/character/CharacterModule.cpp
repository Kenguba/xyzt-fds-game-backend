#include "modules/character/CharacterModule.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "db/Database.h"
#include "modules/AuthHelper.h"
#include "net/HttpServer.h"
#include "util/Json.h"

namespace {
using SV = std::string_view;
using S = std::string;
using FJ = FlatJson;
constexpr const char* kJ = "application/json; charset=utf-8";
void E(int fd, int c, const char* m) { HttpReply(fd, c, kJ, S("{\"error\":\"") + m + "\"}"); }
S Num(double v) {
    if (!std::isfinite(v)) return "0";
    char b[48];
    std::snprintf(b, sizeof(b), "%.4f", v);
    return b;
}
S Esc(const S& s) {
    S o;
    o.reserve(s.size() + 4);
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c >= 0x20) o += (char)c;
    }
    return o;
}
bool CodeOk(SV s) {
    if (s.empty() || s.size() > 32) return false;
    for (char c : s) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}
S ModelJson(const CharacterModelRecord& m) {
    return "{\"code\":\"" + Esc(m.code) + "\",\"name\":\"" + Esc(m.name) +
           "\",\"model_asset\":\"" + Esc(m.modelAsset) + "\",\"script_id\":\"" + Esc(m.scriptId) +
           "\",\"script_ver\":\"" + Esc(m.scriptVer) +
           "\",\"textures\":" + (m.texturesJson.empty() ? "[]" : m.texturesJson) +
           ",\"animations\":" + (m.animationsJson.empty() ? "[]" : m.animationsJson) +
           ",\"animation_mounts\":" + (m.animationMountsJson.empty() ? "[]" : m.animationMountsJson) +
           ",\"unified_model_key\":\"" + Esc(m.unifiedModelKey) +
           "\",\"height_m\":" + Num(m.heightM) + ",\"scale\":" + Num(m.scale) +
           ",\"base_hp\":" + std::to_string(m.baseHp) + ",\"move_speed\":" + Num(m.moveSpeed) +
           ",\"run_speed\":" + Num(m.runSpeed) + ",\"fly_speed\":" + Num(m.flySpeed) +
           ",\"jump_speed\":" + Num(m.jumpSpeed) + ",\"sort_order\":" + std::to_string(m.sortOrder) + "}";
}
S PlayerJson(const PlayerCharacterRecord& p) {
    return "{\"account_id\":" + std::to_string(p.accountId) +
           ",\"character_code\":\"" + Esc(p.characterCode) +
           "\",\"pos_x\":" + Num(p.posX) + ",\"pos_y\":" + Num(p.posY) + ",\"pos_z\":" + Num(p.posZ) +
           ",\"heading\":" + Num(p.heading) + ",\"hp\":" + std::to_string(p.hp) +
           ",\"max_hp\":" + std::to_string(p.maxHp) + ",\"level\":" + std::to_string(p.level) +
           ",\"exp\":" + std::to_string(p.exp) +
           ",\"appearance\":" + (p.appearanceJson.empty() ? "{}" : p.appearanceJson) +
           ",\"last_seen_at\":\"" + Esc(p.lastSeenAt) + "\"}";
}
}  // namespace

void RegisterCharacterModule(HttpServer& http, Database& db) {
    auto rl = Policy::RateLimit, rp = Policy::ReadPull;

    http.Route("GET", "/api/characters", false, [&db](int fd, const Request&) {
        if (!db.Connected()) return E(fd, 503, "db_down");
        std::vector<CharacterModelRecord> rows;
        if (!db.ListCharacterModels(rows)) return E(fd, 500, "db_err");
        S a = "[";
        for (size_t i = 0; i < rows.size(); ++i) {
            if (i) a += ',';
            a += ModelJson(rows[i]);
        }
        a += ']';
        HttpReplyEx(fd, 200, kJ, "{\"characters\":" + a + "}", "Cache-Control: public, max-age=60\r\n");
    }, rp);

    http.Route("GET", "/api/player/character", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return E(fd, 503, "db_down");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me); rc != 0) return E(fd, rc, "unauthorized");
        PlayerCharacterRecord pc;
        if (!db.GetOrInitPlayerCharacter(me.uid, pc)) return E(fd, 500, "db_err");
        HttpReply(fd, 200, kJ, PlayerJson(pc));
    }, rp);

    http.Route("PUT", "/api/player/character", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return E(fd, 503, "db_down");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me); rc != 0) return E(fd, rc, "unauthorized");
        PlayerCharacterRecord pc;
        if (!db.GetOrInitPlayerCharacter(me.uid, pc)) return E(fd, 500, "db_err");
        bool bad = false;
        if (!FJ::Parse(r.body, [&](SV k, SV v, bool st) {
            if (k == "character_code" && st) {
                S c = FJ::Str(v);
                if (!CodeOk(c)) bad = true;
                else pc.characterCode = c;
            } else if (k == "pos_x" && !st) { pc.posX = std::strtod(S(v).c_str(), nullptr); }
            else if (k == "pos_y" && !st) { pc.posY = std::strtod(S(v).c_str(), nullptr); }
            else if (k == "pos_z" && !st) { pc.posZ = std::strtod(S(v).c_str(), nullptr); }
            else if (k == "heading" && !st) { pc.heading = std::strtod(S(v).c_str(), nullptr); }
            else if (k == "hp" && !st) {
                int64_t h = 0;
                if (!FJ::StrictInt64(v, h) || h < 0 || h > 100000) bad = true;
                else pc.hp = (int)h;
            } else if (k == "level" && !st) {
                int64_t lv = 0;
                if (!FJ::StrictInt64(v, lv) || lv < 1 || lv > 999) bad = true;
                else pc.level = (int)lv;
            } else if (k == "exp" && !st) {
                int64_t ex = 0;
                if (!FJ::StrictInt64(v, ex) || ex < 0) bad = true;
                else pc.exp = ex;
            } else if (k == "appearance" && !st) {
                if (v.size() > 2048 || v.empty() || v.front() != '{') bad = true;
                else pc.appearanceJson = S(v);
            }
        }) || bad || !std::isfinite(pc.posX) || !std::isfinite(pc.posY) ||
            !std::isfinite(pc.posZ) || !std::isfinite(pc.heading)) {
            return E(fd, 400, "bad_body");
        }
        int rc = db.UpsertPlayerCharacter(me.uid, pc);
        if (rc == 0) return E(fd, 400, "unknown_character");
        if (rc < 0) return E(fd, 500, "db_err");
        HttpReply(fd, 200, kJ, PlayerJson(pc));
    }, rl);
}
