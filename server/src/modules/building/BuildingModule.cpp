// modules/building/BuildingModule.cpp — 建筑 CRUD、正方体包落库（DbRole::Meta）与一期碰撞查询
//
// 口径（Batch 3A 定版）：
//   - 归属 DbRole::Meta，零跨库硬外键、零 JOIN accounts；
//   - template_id=0 自定义建筑直接编码进 buildings.parts_blob，启动/写入时现场建 Cube-BVH；
//   - template_id>0 复用资产查 model_templates.cube_tree_blob；
//   - ShapeType 3..5 明确返回 400 unsupported_shape_v1；普通 16 Chunk / 地标 64 Chunk / 构件 256 / 单 Chunk 256 栋硬顶拦截。
#include "modules/building/BuildingModule.h"

#include <libpq-fe.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/ChunkKey.h"
#include "core/CollisionV1.h"
#include "core/CubeTree.h"
#include "db/Database.h"
#include "modules/AuthHelper.h"
#include "modules/building/BuildingIndex.h"
#include "net/HttpServer.h"
#include "util/Clock.h"
#include "util/Crypto.h"
#include "util/Json.h"

namespace {

using xyzt::building::BuildingEntry;
using xyzt::building::BuildingIndex;
using xyzt::core::AabbMm;
using xyzt::core::CubeTree;
using xyzt::core::PartSpec;

void Reply(int fd, int code, const std::string& body) {
    HttpReply(fd, code, "application/json; charset=utf-8", body);
}
void Err(int fd, int code, const std::string& msg) {
    Reply(fd, code, "{\"error\":\"" + FlatJson::Escape(msg) + "\"}");
}

long long ColLL(PGresult* r, int row, int col) {
    return PQgetisnull(r, row, col) ? 0 : std::atoll(PQgetvalue(r, row, col));
}

// 将字节数组编码为 PostgreSQL bytea hex 格式（\x...）
std::string ToPgByteaHex(const std::vector<uint8_t>& buf) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(2 + buf.size() * 2);
    out += "\\x";
    for (uint8_t b : buf) {
        out.push_back(kHex[(b >> 4) & 0xFu]);
        out.push_back(kHex[b & 0xFu]);
    }
    return out;
}

bool FromPgByteaHex(const char* s, std::vector<uint8_t>& out) {
    out.clear();
    if (!s || s[0] == '\0') return true;
    size_t len = std::strlen(s);
    if (len < 2 || s[0] != '\\' || (s[1] != 'x' && s[1] != 'X') || ((len - 2) & 1u) != 0) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    out.reserve((len - 2) / 2);
    for (size_t i = 2; i < len; i += 2) {
        int hi = nib(s[i]), lo = nib(s[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

// 解析 JSON 对象数组 [{...},{...}] 到 PartSpec 列表（复用 FlatJson 逐对象解析）
bool ParsePartsArray(std::string_view arr, std::vector<PartSpec>& out) {
    out.clear();
    size_t i = 0;
    auto skipWs = [&] {
        while (i < arr.size() && (arr[i] == ' ' || arr[i] == '\t' || arr[i] == '\n' || arr[i] == '\r')) ++i;
    };
    skipWs();
    if (i >= arr.size() || arr[i] != '[') return false;
    ++i;
    skipWs();
    if (i < arr.size() && arr[i] == ']') return true;

    while (i < arr.size()) {
        skipWs();
        if (i >= arr.size() || arr[i] != '{') return false;
        size_t start = i;
        int depth = 0;
        bool inStr = false;
        while (i < arr.size()) {
            char c = arr[i++];
            if (inStr) {
                if (c == '\\' && i < arr.size()) ++i;
                else if (c == '"') inStr = false;
            } else {
                if (c == '"') inStr = true;
                else if (c == '{') ++depth;
                else if (c == '}') { if (--depth == 0) break; }
            }
        }
        if (depth != 0) return false;
        std::string_view obj = arr.substr(start, i - start);
        PartSpec p;
        int64_t tmp = 0;
        bool bad = false;
        bool ok = FlatJson::Parse(obj, [&](std::string_view k, std::string_view v, bool isStr) {
            if (isStr) { bad = true; return; }
            if (!FlatJson::StrictInt64(v, tmp)) { bad = true; return; }
            auto in = [&](int64_t lo, int64_t hi) { return tmp >= lo && tmp <= hi; };
            if (k == "cx_mm" && in(-2000000000LL, 2000000000LL)) p.cx_mm = static_cast<int32_t>(tmp);
            else if (k == "cy_mm" && in(-2000000000LL, 2000000000LL)) p.cy_mm = static_cast<int32_t>(tmp);
            else if (k == "cz_mm" && in(-2000000000LL, 2000000000LL)) p.cz_mm = static_cast<int32_t>(tmp);
            else if (k == "hx_mm" && in(0, 2000000000LL)) p.hx_mm = static_cast<uint32_t>(tmp);
            else if (k == "hy_mm" && in(0, 2000000000LL)) p.hy_mm = static_cast<uint32_t>(tmp);
            else if (k == "hz_mm" && in(0, 2000000000LL)) p.hz_mm = static_cast<uint32_t>(tmp);
            else if (k == "radius_mm" && in(0, 2000000000LL)) p.hx_mm = static_cast<uint32_t>(tmp);
            else if (k == "yaw_mdeg" && in(0, 359999)) p.yaw_mdeg = static_cast<int32_t>(tmp);
            else if (k == "shape_type" && in(0, 255)) p.shape_type = static_cast<uint8_t>(tmp);
            else if (k == "layer" && in(0, 31)) p.layer = static_cast<uint8_t>(tmp);
            else if (k == "flags" && in(0, 65535)) p.flags = static_cast<uint16_t>(tmp);
            else if (k == "mask" && in(0, 4294967295LL)) p.mask = static_cast<uint32_t>(tmp);
            else bad = true;
        });
        if (!ok || bad) return false;
        out.push_back(p);
        skipWs();
        if (i < arr.size() && arr[i] == ',') { ++i; continue; }
        if (i < arr.size() && arr[i] == ']') return true;
        return false;
    }
    return false;
}

std::string DefaultBuildingModelCode(int32_t tid) {
    if (tid >= 1058 && tid <= 1061) return "bld_residential_danchi";
    if (tid >= 1063 && tid <= 1067) return "bld_residential_house";
    if (tid >= 1071 && tid <= 1076) return "bld_residential_mansion";
    if (tid == 1090) return "bld_residential_tower";
    if (tid >= 1092 && tid <= 1094) return "bld_residential_apt";
    if (tid == 1011 || tid == 1051) return "bld_residential_suburb";
    if ((tid >= 1047 && tid <= 1050) || (tid >= 1084 && tid <= 1086)) return "bld_mixed_shophouse";
    if ((tid >= 1001 && tid <= 1008) || tid == 1010 || tid == 1055 || tid == 1056 || (tid >= 1068 && tid <= 1070)) return "bld_commercial_shop";
    if ((tid >= 1044 && tid <= 1046) || (tid >= 1087 && tid <= 1089)) return "bld_commercial_mall";
    if (tid == 1052 || tid == 1098) return "bld_commercial_bath";
    if ((tid >= 1039 && tid <= 1043) || (tid >= 1077 && tid <= 1079)) return "bld_office_tower";
    if (tid == 1009 || tid == 1091) return "bld_warehouse_port";
    if (tid == 2002) return "bld_warehouse_redbrick";
    if (tid == 2001) return "bld_landmark_tower";
    if (tid == 1053 || tid == 1054 || tid == 1057 || tid == 1062 || tid == 1080 || (tid >= 1095 && tid <= 1097)) return "bld_factory_facility";
    if (tid == 0 || tid == 1) return "bld_custom_placeholder";
    return "bld_urban_building";
}

std::string BuildingJson(const BuildingEntry& e, bool includeRole, bool isHome) {
    std::string s = "{\"id\":" + std::to_string(e.id) +
                    ",\"map_id\":" + std::to_string(e.map_id) +
                    ",\"owner_uid\":" + std::to_string(e.owner_uid) +
                    ",\"group_id\":" + std::to_string(e.group_id) +
                    ",\"template_id\":" + std::to_string(e.template_id) +
                    ",\"model_code\":\"" + FlatJson::Escape(e.model_code.empty() ? DefaultBuildingModelCode(e.template_id) : e.model_code) + "\"" +
                    ",\"region_id\":" + std::to_string(e.region_id) +
                    ",\"anchor_x_mm\":" + std::to_string(e.tf.anchor_x_mm) +
                    ",\"anchor_y_mm\":" + std::to_string(e.tf.anchor_y_mm) +
                    ",\"anchor_z_mm\":" + std::to_string(e.tf.anchor_z_mm) +
                    ",\"yaw_mdeg\":" + std::to_string(e.tf.yaw_mdeg) +
                    ",\"scale_permille\":" + std::to_string(e.tf.scale_permille) +
                    ",\"rev\":" + std::to_string(e.rev) +
                    ",\"home_chunk\":" + std::to_string(e.home_chunk) +
                    ",\"chunk_count\":" + std::to_string(e.covered_chunks.size()) +
                    ",\"aabb\":{\"min_x\":" + std::to_string(e.world_aabb.min_x) +
                    ",\"min_y\":" + std::to_string(e.world_aabb.min_y) +
                    ",\"min_z\":" + std::to_string(e.world_aabb.min_z) +
                    ",\"max_x\":" + std::to_string(e.world_aabb.max_x) +
                    ",\"max_y\":" + std::to_string(e.world_aabb.max_y) +
                    ",\"max_z\":" + std::to_string(e.world_aabb.max_z) + "}";
    if (includeRole) s += std::string(",\"ref_role\":") + (isHome ? "\"HOME\"" : "\"OVERLAP\"");
    s += "}";
    return s;
}

struct BuildingState {
    BuildingIndex index;
    std::mutex tplMu;
    std::unordered_map<int32_t, CubeTree> templates;
    std::atomic<int64_t> nextId{1};

    void LoadFromMeta(Database& db) {
        if (!db.Connected()) return;
        auto* meta = db.Router().Route(DbRole::Meta);
        if (!meta) return;
        std::lock_guard<std::mutex> g(meta->Mutex());

        // 1. 加载共享模板（仅 template_id > 0）
        if (PGresult* tr = meta->Query("SELECT template_id, cube_tree_blob FROM model_templates", {})) {
            std::lock_guard<std::mutex> tl(tplMu);
            for (int i = 0; i < PQntuples(tr); ++i) {
                int32_t tid = static_cast<int32_t>(ColLL(tr, i, 0));
                std::vector<uint8_t> raw;
                CubeTree ct;
                if (FromPgByteaHex(PQgetvalue(tr, i, 1), raw) &&
                    xyzt::core::DecodeCubeTreeBlob(raw.data(), raw.size(), ct)) {
                    templates[tid] = std::move(ct);
                }
            }
            PQclear(tr);
        }

        // 2. 加载活跃建筑并在内存现场构建 BuildingIndex（HOME/OVERLAP 引用不落库）
        if (PGresult* br = meta->Query(
                "SELECT id,map_id,owner_uid,group_id,template_id,anchor_x_mm,anchor_y_mm,anchor_z_mm,"
                "yaw_mdeg,scale_permille,rev,parts_blob,COALESCE(model_code,''),COALESCE(region_id,0) FROM buildings WHERE deleted_at IS NULL", {})) {
            int64_t maxId = 0;
            for (int i = 0; i < PQntuples(br); ++i) {
                BuildingEntry e;
                e.id = ColLL(br, i, 0);
                e.map_id = static_cast<int32_t>(ColLL(br, i, 1));
                e.owner_uid = ColLL(br, i, 2);
                e.group_id = ColLL(br, i, 3);
                e.template_id = static_cast<int32_t>(ColLL(br, i, 4));
                e.tf.anchor_x_mm = ColLL(br, i, 5);
                e.tf.anchor_y_mm = ColLL(br, i, 6);
                e.tf.anchor_z_mm = ColLL(br, i, 7);
                e.tf.yaw_mdeg = static_cast<int32_t>(ColLL(br, i, 8));
                e.tf.scale_permille = static_cast<int32_t>(ColLL(br, i, 9));
                e.rev = ColLL(br, i, 10);
                e.model_code = PQgetvalue(br, i, 12);
                e.region_id = static_cast<int32_t>(ColLL(br, i, 13));
                if (e.model_code.empty()) e.model_code = DefaultBuildingModelCode(e.template_id);
                if (e.id > maxId) maxId = e.id;

                bool built = false;
                if (e.template_id > 0) {
                    std::lock_guard<std::mutex> tl(tplMu);
                    auto it = templates.find(e.template_id);
                    if (it != templates.end()) { e.tree = it->second; built = true; }
                } else {
                    std::vector<uint8_t> raw;
                    std::vector<PartSpec> parts;
                    std::string err;
                    if (FromPgByteaHex(PQgetvalue(br, i, 11), raw) &&
                        xyzt::core::DecodePartsBlob(raw.data(), raw.size(), parts) &&
                        xyzt::core::BuildCubeTree(parts, e.tree, err)) {
                        built = true;
                    }
                }
                std::string uerr;
                if (built) index.Upsert(std::move(e), uerr);
            }
            PQclear(br);
            if (PGresult* mr = meta->Query("SELECT COALESCE(MAX(id),0) FROM buildings", {})) {
                if (PQntuples(mr) > 0) maxId = std::max<int64_t>(maxId, ColLL(mr, 0, 0));
                PQclear(mr);
            }
            nextId.store(maxId + 1);
        }
    }
};

}  // namespace

void RegisterBuildingModule(HttpServer& http, Database& db, ServerClock& clock) {
    auto state = std::make_shared<BuildingState>();
    state->LoadFromMeta(db);

    // POST /api/buildings — 放置建筑（DbRole::Meta 持久化 + BuildingIndex 实时登记）
    http.Route("POST", "/api/buildings", false, [&db, &clock, state](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");

        BuildingEntry e;
        e.owner_uid = me.uid;
        std::string partsRaw;
        bool hasParts = false, badField = false;
        if (!FlatJson::Parse(r.body, [&](std::string_view k, std::string_view v, bool isStr) {
                if (k == "owner_uid" || k == "uid" || k == "account") { badField = true; return; }
                if (k == "parts") {
                    if (isStr) badField = true;
                    else { partsRaw = std::string(v); hasParts = true; }
                    return;
                }
                if (isStr) {
                    if (k == "model_code") e.model_code = FlatJson::Str(v);
                    return;
                }
                int64_t val = 0;
                if (!FlatJson::StrictInt64(v, val)) { badField = true; return; }
                auto in = [&](int64_t lo, int64_t hi) { return val >= lo && val <= hi; };
                if (k == "map_id" && in(-2147483648LL, 2147483647LL)) e.map_id = static_cast<int32_t>(val);
                else if (k == "group_id" && in(0, 9007199254740991LL)) e.group_id = val;
                else if (k == "template_id" && in(0, 2147483647LL)) e.template_id = static_cast<int32_t>(val);
                else if (k == "anchor_x_mm" && in(-2097152000LL, 2097152000LL)) e.tf.anchor_x_mm = val;
                else if (k == "anchor_y_mm" && in(-2097152000LL, 2097152000LL)) e.tf.anchor_y_mm = val;
                else if (k == "anchor_z_mm" && in(-2097152000LL, 2097152000LL)) e.tf.anchor_z_mm = val;
                else if (k == "yaw_mdeg" && in(0, 359999)) e.tf.yaw_mdeg = static_cast<int32_t>(val);
                else if (k == "scale_permille" && in(100, 10000)) e.tf.scale_permille = static_cast<int32_t>(val);
                else badField = true;
            }))
            return Err(fd, 400, "invalid json");
        if (badField) return Err(fd, 400, "invalid building field");
        if (e.group_id > 0 && !me.isAdmin) return Err(fd, 403, "landmark requires admin");
        if (e.tf.yaw_mdeg < 0 || e.tf.yaw_mdeg >= 360000 ||
            e.tf.scale_permille < 100 || e.tf.scale_permille > 10000)
            return Err(fd, 400, "invalid yaw_mdeg or scale_permille");

        std::vector<uint8_t> partsBlob;
        if (e.template_id > 0) {
            std::lock_guard<std::mutex> tl(state->tplMu);
            auto it = state->templates.find(e.template_id);
            if (it == state->templates.end()) return Err(fd, 404, "template not found");
            e.tree = it->second;
        } else {
            std::vector<PartSpec> parts;
            if (!hasParts || !ParsePartsArray(partsRaw, parts))
                return Err(fd, 400, "invalid parts array");
            std::string berr;
            if (!xyzt::core::BuildCubeTree(parts, e.tree, berr))
                return Err(fd, 400, berr);
            partsBlob = xyzt::core::EncodePartsBlob(parts);
        }

        // 水域禁放 map0：世界 AABB 与海/河/泳池/景观湖重叠拒放
        e.world_aabb = xyzt::core::ComputeTreeWorldAabb(e.tf, e.tree);
        if (e.map_id == 0) {
            static constexpr int64_t kW[][4]={{176000,-254000,476000,86000},{133000,-370000,155000,370000},{-209000,-90500,-183000,-77500},{-105000,84000,-79000,104000}};
            for (auto& w:kW) if (e.world_aabb.min_x<w[2]&&e.world_aabb.max_x>w[0]&&e.world_aabb.min_z<w[3]&&e.world_aabb.max_z>w[1])
                return Err(fd,400,"water_placement_forbidden");
        }
        e.id = state->nextId.fetch_add(1);
        e.rev = 1;
        if (e.model_code.empty()) e.model_code = DefaultBuildingModelCode(e.template_id);
        BuildingEntry copyForResp = e;
        std::string uerr;
        if (!state->index.Upsert(std::move(e), uerr)) return Err(fd, 400, uerr);
        int32_t cols2d = 0;
        xyzt::building::ComputeFootprintChunks(copyForResp.world_aabb, cols2d, copyForResp.covered_chunks);
        uint64_t dummyLocal = 0;
        xyzt::core::WorldMmToChunkAndLocal(0, 0, copyForResp.tf.anchor_x_mm, copyForResp.tf.anchor_y_mm,
                                           copyForResp.tf.anchor_z_mm, copyForResp.home_chunk, dummyLocal);

        auto* meta = db.Router().Route(DbRole::Meta);
        if (!meta) { state->index.Remove(copyForResp.id); return Err(fd, 503, "meta db unavailable"); }
        const uint64_t tick = clock.NowTick();
        {
            std::lock_guard<std::mutex> g(meta->Mutex());
            PGresult* res = meta->Query(
                "INSERT INTO buildings(id,map_id,owner_uid,group_id,template_id,"
                "anchor_x_mm,anchor_y_mm,anchor_z_mm,yaw_mdeg,scale_permille,rev,"
                "aabb_min_x_mm,aabb_min_y_mm,aabb_min_z_mm,aabb_max_x_mm,aabb_max_y_mm,aabb_max_z_mm,"
                "parts_blob,updated_tick,model_code) "
                "VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13,$14,$15,$16,$17,$18::bytea,$19,$20)",
                {std::to_string(copyForResp.id), std::to_string(copyForResp.map_id),
                 std::to_string(copyForResp.owner_uid), std::to_string(copyForResp.group_id),
                 std::to_string(copyForResp.template_id),
                 std::to_string(copyForResp.tf.anchor_x_mm), std::to_string(copyForResp.tf.anchor_y_mm),
                 std::to_string(copyForResp.tf.anchor_z_mm), std::to_string(copyForResp.tf.yaw_mdeg),
                 std::to_string(copyForResp.tf.scale_permille), std::to_string(copyForResp.rev),
                 std::to_string(copyForResp.world_aabb.min_x), std::to_string(copyForResp.world_aabb.min_y),
                 std::to_string(copyForResp.world_aabb.min_z), std::to_string(copyForResp.world_aabb.max_x),
                 std::to_string(copyForResp.world_aabb.max_y), std::to_string(copyForResp.world_aabb.max_z),
                 ToPgByteaHex(partsBlob), std::to_string(tick), copyForResp.model_code});
            if (!res) {
                state->index.Remove(copyForResp.id);
                return Err(fd, 500, "meta db error");
            }
            PQclear(res);
        }
        Reply(fd, 200, BuildingJson(copyForResp, false, true));
    });

    // POST /api/buildings/templates — 管理员创建/更新模型模板，落库后立即热加载进内存
    http.Route("POST", "/api/buildings/templates", false, [&db, state](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        if (!me.isAdmin) return Err(fd, 403, "admin_required");
        int64_t tid = 0, ver = 1;
        std::string partsRaw;
        bool hasParts = false, badField = false;
        if (!FlatJson::Parse(r.body, [&](std::string_view k, std::string_view v, bool isStr) {
                if (k == "parts") {
                    if (isStr) badField = true;
                    else { partsRaw = std::string(v); hasParts = true; }
                    return;
                }
                if (isStr) { badField = true; return; }
                int64_t val = 0;
                if (!FlatJson::StrictInt64(v, val)) { badField = true; return; }
                if (k == "template_id" && val >= 1 && val <= 2147483647LL) tid = val;
                else if (k == "version" && val >= 1 && val <= 2147483647LL) ver = val;
                else badField = true;
            }) || badField || !tid || !hasParts)
            return Err(fd, 400, "invalid template field");
        std::vector<PartSpec> parts;
        if (!ParsePartsArray(partsRaw, parts) || parts.empty())
            return Err(fd, 400, "invalid parts array");
        CubeTree tree;
        std::string berr;
        if (!xyzt::core::BuildCubeTree(parts, tree, berr))
            return Err(fd, 400, berr);
        if (tree.nodes.empty() || tree.nodes[0].half_side_mm == 0)
            return Err(fd, 400, "invalid template tree");
        const int64_t rootSide = static_cast<int64_t>(tree.nodes[0].half_side_mm) * 2;
        std::vector<uint8_t> blob = xyzt::core::EncodeCubeTreeBlob(tree);
        uint8_t digest[32];
        crypto::Sha256 h;
        h.Update(blob.data(), blob.size());
        h.Final(digest);
        std::vector<uint8_t> hash(digest, digest + 32);
        auto* meta = db.Router().Route(DbRole::Meta);
        if (!meta) return Err(fd, 503, "meta db unavailable");
        {
            std::lock_guard<std::mutex> g(meta->Mutex());
            PGresult* res = meta->Query(
                "INSERT INTO model_templates(template_id,version,root_side_mm,cube_tree_blob,tree_hash,updated_at) "
                "VALUES($1,$2,$3,$4::bytea,$5::bytea,now()) "
                "ON CONFLICT(template_id) DO UPDATE SET version=EXCLUDED.version,"
                "root_side_mm=EXCLUDED.root_side_mm,cube_tree_blob=EXCLUDED.cube_tree_blob,"
                "tree_hash=EXCLUDED.tree_hash,updated_at=now() "
                "WHERE model_templates.version<=EXCLUDED.version RETURNING template_id",
                {std::to_string(tid), std::to_string(ver), std::to_string(rootSide),
                 ToPgByteaHex(blob), ToPgByteaHex(hash)});
            if (!res) return Err(fd, 500, "meta db error");
            int n = PQntuples(res);
            PQclear(res);
            if (n != 1) return Err(fd, 409, "version_rollback");
            std::lock_guard<std::mutex> tl(state->tplMu);  // 同锁防 DB/内存分裂
            state->templates[static_cast<int32_t>(tid)] = tree;
        }
        Reply(fd, 200, "{\"ok\":true,\"template_id\":" + std::to_string(tid) +
                       ",\"version\":" + std::to_string(ver) +
                       ",\"root_side_mm\":" + std::to_string(rootSide) + "}");
    }, Policy::RateLimit);

    // GET /api/buildings/damage?map_id=0&building_id=... — 建筑损毁稀疏快照拉取（带 ETag/304）
    http.Route("GET", "/api/buildings/damage", false, [&db](int fd, const Request& r) {
        auto* meta = db.Connected() ? db.Router().Route(DbRole::Meta) : nullptr;
        if (!meta) return Err(fd, 503, "meta db unavailable");
        std::string bidStr;
        if (size_t p = r.query.find("building_id="); p != std::string::npos) {
            p += 12; size_t e = r.query.find('&', p); bidStr = r.query.substr(p, e == std::string::npos ? e : e - p);
        }
        std::string arr = "[";
        {
            std::lock_guard<std::mutex> g(meta->Mutex());
            PGresult* res = bidStr.empty()
                ? meta->Query("SELECT building_id,map_id,rev,encode(destroyed_mask,'hex'),hp_overrides::text,stage,intact_pct FROM building_damage_snapshots ORDER BY building_id LIMIT 200", {})
                : meta->Query("SELECT building_id,map_id,rev,encode(destroyed_mask,'hex'),hp_overrides::text,stage,intact_pct FROM building_damage_snapshots WHERE building_id=$1", {bidStr});
            if (res) {
                for (int i = 0; i < PQntuples(res); ++i) {
                    if (i) arr += ',';
                    arr += "{\"building_id\":" + std::string(PQgetvalue(res,i,0)) + ",\"map_id\":" + PQgetvalue(res,i,1) +
                           ",\"rev\":" + PQgetvalue(res,i,2) + ",\"destroyed_mask_hex\":\"" + PQgetvalue(res,i,3) +
                           "\",\"hp_overrides\":" + PQgetvalue(res,i,4) + ",\"stage\":\"" + FlatJson::Escape(PQgetvalue(res,i,5)) +
                           "\",\"intact_pct\":" + PQgetvalue(res,i,6) + "}";
                }
                PQclear(res);
            }
        }
        arr += "]";
        const std::string body = "{\"snapshots\":" + arr + "}";
        const std::string etag = crypto::Sha256Hex(body);
        std::string inm = r.Header("if-none-match");
        if (inm.size() >= 2 && inm.front() == '"' && inm.back() == '"') inm = inm.substr(1, inm.size() - 2);
        const std::string ex = "ETag: \"" + etag + "\"\r\nCache-Control: public, max-age=5\r\n";
        if (!inm.empty() && inm == etag) return HttpReplyEx(fd, 304, "application/json; charset=utf-8", "", ex);
        HttpReplyEx(fd, 200, "application/json; charset=utf-8", body, ex);
    }, Policy::ReadPull);

    // GET /api/buildings?map_id=0&cx=0&cy=0&cz=0 — 查询单 Chunk / 视口 / 区域层级登记建筑（含紧凑 regions 查找表）
    http.Route("GET", "/api/buildings", false, [&db, state](int fd, const Request& r) {
        int32_t mapId = 0, cx = 0, cy = 0, cz = 0;
        auto parseQ = [&](std::string_view key, int32_t& dst) {
            std::string pat = std::string(key) + "=";
            size_t p = r.query.find(pat);
            if (p == std::string::npos) return;
            p += pat.size();
            size_t e = r.query.find('&', p);
            int64_t v = 0;
            if (FlatJson::StrictInt64(r.query.substr(p, e == std::string::npos ? e : e - p), v))
                dst = static_cast<int32_t>(v);
        };
        auto parseQ64 = [&](std::string_view key, int64_t& dst) -> bool {
            std::string pat = std::string(key) + "=";
            size_t p = r.query.find(pat);
            if (p == std::string::npos) return false;
            p += pat.size();
            size_t e = r.query.find('&', p);
            int64_t v = 0;
            if (FlatJson::StrictInt64(r.query.substr(p, e == std::string::npos ? e : e - p), v)) {
                dst = v;
                return true;
            }
            return false;
        };
        auto parseQD = [&](std::string_view key, double& dst) -> bool {
            std::string pat = std::string(key) + "=";
            size_t p = r.query.find(pat);
            if (p == std::string::npos) return false;
            p += pat.size();
            size_t e = r.query.find('&', p);
            std::string tok = r.query.substr(p, e == std::string::npos ? e : e - p);
            if (tok.empty()) return false;
            char* endp = nullptr;
            double v = std::strtod(tok.c_str(), &endp);
            if (!endp || *endp != '\0') return false;
            dst = v;
            return true;
        };
        parseQ("map_id", mapId); parseQ("cx", cx); parseQ("cy", cy); parseQ("cz", cz);
        int32_t all = 0; parseQ("all", all);
        int64_t limitQ = 10000, offsetQ = 0;
        bool hasLimit = parseQ64("limit", limitQ);
        parseQ64("offset", offsetQ);
        if (offsetQ < 0) offsetQ = 0;
        if (limitQ < 1) limitQ = 1;
        if (limitQ > 10000) limitQ = 10000;

        // 视口空间范围分块/分页拉取（支持米制 min_x/max_x/min_z/max_z 或毫米制 *_mm）
        double dMinX = 0, dMaxX = 0, dMinZ = 0, dMaxZ = 0;
        int64_t minXMm = 0, maxXMm = 0, minZMm = 0, maxZMm = 0;
        bool hasViewport = false;
        if (parseQ64("min_x_mm", minXMm) && parseQ64("max_x_mm", maxXMm) &&
            parseQ64("min_z_mm", minZMm) && parseQ64("max_z_mm", maxZMm)) {
            hasViewport = true;
        } else if (parseQD("min_x", dMinX) && parseQD("max_x", dMaxX) &&
                   parseQD("min_z", dMinZ) && parseQD("max_z", dMaxZ)) {
            minXMm = static_cast<int64_t>(dMinX * 1000.0);
            maxXMm = static_cast<int64_t>(dMaxX * 1000.0);
            minZMm = static_cast<int64_t>(dMinZ * 1000.0);
            maxZMm = static_cast<int64_t>(dMaxZ * 1000.0);
            hasViewport = true;
        }
        if (hasViewport) {
            if (minXMm > maxXMm) std::swap(minXMm, maxXMm);
            if (minZMm > maxZMm) std::swap(minZMm, maxZMm);
            size_t lim = hasLimit ? static_cast<size_t>(limitQ) : 200u;
            size_t total = 0;
            bool truncated = false;
            auto list = state->index.QueryViewport(mapId, minXMm, maxXMm, minZMm, maxZMm,
                                                   static_cast<size_t>(offsetQ), lim, total, truncated);
            std::string out = "{\"map_id\":" + std::to_string(mapId) +
                              ",\"total\":" + std::to_string(total) +
                              ",\"offset\":" + std::to_string(offsetQ) +
                              ",\"limit\":" + std::to_string(lim) +
                              ",\"count\":" + std::to_string(list.size()) +
                              ",\"truncated\":" + (truncated ? "true" : "false") +
                              ",\"buildings\":[";
            out.reserve(list.size() * 380 + 96);
            for (size_t i = 0; i < list.size(); ++i) {
                if (i > 0) out += ',';
                out += BuildingJson(list[i], true, true);
            }
            out += "]}";
            return Reply(fd, 200, out);
        }
        auto parseQS = [&](std::string_view key) -> std::string {
            std::string pat = std::string(key) + "=";
            size_t p = r.query.find(pat); if (p == std::string::npos) return {};
            p += pat.size(); size_t e = r.query.find('&', p);
            return r.query.substr(p, e == std::string::npos ? e : e - p);
        };
        std::string qCountry = parseQS("country"), qProv = parseQS("province"), qRegion = parseQS("region");
        double qRad = 0, qCx = 0, qCz = 0;
        bool hasRadius = parseQD("cx", qCx) && parseQD("cz", qCz) && parseQD("r", qRad) && qRad > 0;
        bool hasRegionFilter = !qCountry.empty() || !qProv.empty() || !qRegion.empty();
        if (all == 1 || hasRegionFilter || hasRadius) {
            bool truncated = false;
            auto full = state->index.QueryAll(mapId, 10000, truncated);
            std::unordered_map<int32_t, std::string> regionLut;
            std::vector<int32_t> allowedRegions;
            if (auto* meta = db.Connected() ? db.Router().Route(DbRole::Meta) : nullptr) {
                std::lock_guard<std::mutex> g(meta->Mutex());
                if (PGresult* rr = meta->Query("SELECT id,region_code,country_code,subdivision_code,region_name,display_name FROM world_regions WHERE map_id=$1 AND deleted_at IS NULL", {std::to_string(mapId)})) {
                    for (int i = 0; i < PQntuples(rr); ++i) {
                        int32_t rid = static_cast<int32_t>(ColLL(rr, i, 0));
                        std::string rc = PQgetvalue(rr, i, 1), cc = PQgetvalue(rr, i, 2), sc = PQgetvalue(rr, i, 3), rn = PQgetvalue(rr, i, 4), dn = PQgetvalue(rr, i, 5);
                        regionLut[rid] = "{\"code\":\"" + FlatJson::Escape(rc) + "\",\"country\":\"" + FlatJson::Escape(cc) + "\",\"province\":\"" + FlatJson::Escape(sc) + "\",\"name\":\"" + FlatJson::Escape(rn) + "\",\"display\":\"" + FlatJson::Escape(dn) + "\"}";
                        bool ok = true;
                        if (!qCountry.empty() && cc != qCountry) ok = false;
                        if (!qProv.empty() && sc != qProv) ok = false;
                        if (!qRegion.empty() && rc != qRegion && std::to_string(rid) != qRegion) ok = false;
                        if (ok) allowedRegions.push_back(rid);
                    }
                    PQclear(rr);
                }
            }
            if (hasRegionFilter || hasRadius) {
                std::vector<BuildingEntry> filtered;
                const double r2 = (qRad * 1000.0) * (qRad * 1000.0);
                for (auto& b : full) {
                    if (hasRegionFilter && std::find(allowedRegions.begin(), allowedRegions.end(), b.region_id) == allowedRegions.end()) continue;
                    if (hasRadius) {
                        double dx = b.tf.anchor_x_mm - qCx * 1000.0, dz = b.tf.anchor_z_mm - qCz * 1000.0;
                        if (dx * dx + dz * dz > r2) continue;
                    }
                    filtered.push_back(std::move(b));
                }
                full = std::move(filtered);
            }
            std::string regMap = "{"; bool firstR = true;
            for (auto& kv : regionLut) { if (!firstR) regMap += ','; firstR = false; regMap += "\"" + std::to_string(kv.first) + "\":" + kv.second; }
            regMap += "}";
            size_t total = full.size();
            size_t off = std::min(static_cast<size_t>(offsetQ), total);
            size_t lim = hasLimit ? static_cast<size_t>(limitQ) : total;
            size_t end = std::min(total, off + lim);
            bool pageTrunc = truncated || (end < total);
            std::string out = "{\"map_id\":" + std::to_string(mapId) +
                              ",\"total\":" + std::to_string(total) +
                              ",\"offset\":" + std::to_string(off) +
                              ",\"limit\":" + std::to_string(lim) +
                              ",\"count\":" + std::to_string(end - off) +
                              ",\"truncated\":" + (pageTrunc ? "true" : "false") +
                              ",\"regions\":" + regMap +
                              ",\"buildings\":[";
            out.reserve((end - off) * 380 + 96);
            for (size_t i = off; i < end; ++i) {
                if (i > off) out += ',';
                out += BuildingJson(full[i], true, true);
            }
            out += "]}";
            return Reply(fd, 200, out);
        }
        uint64_t ck = 0;
        if (!xyzt::core::MakeChunkKey(0, 0, cx, cy, cz, ck)) return Err(fd, 400, "invalid chunk coords");
        auto list = state->index.QueryChunk(mapId, ck);
        std::string out = "{\"map_id\":" + std::to_string(mapId) +
                          ",\"chunk_key\":" + std::to_string(ck) + ",\"buildings\":[";
        for (size_t i = 0; i < list.size(); ++i) {
            if (i > 0) out += ',';
            out += BuildingJson(list[i].first, true, list[i].second);
        }
        out += "]}";
        Reply(fd, 200, out);
    }, Policy::ReadPull);

    // DELETE /api/buildings/<id> — 逻辑删除建筑（owner 校验）
    http.Route("DELETE", "/api/buildings/", true, [&db, state](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = auth::Authenticate(db, r, me))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        int64_t bid = 0;
        if (!FlatJson::StrictInt64(r.path.substr(std::string("/api/buildings/").size()), bid) || bid <= 0)
            return Err(fd, 404, "building not found");
        auto* meta = db.Router().Route(DbRole::Meta);
        if (!meta) return Err(fd, 503, "meta db unavailable");
        std::lock_guard<std::mutex> g(meta->Mutex());
        PGresult* res = meta->Query(
            "UPDATE buildings SET deleted_at=now() WHERE id=$1 AND owner_uid=$2 AND deleted_at IS NULL RETURNING id",
            {std::to_string(bid), std::to_string(me.uid)});
        if (!res) return Err(fd, 500, "meta db error");
        int n = PQntuples(res);
        PQclear(res);
        if (n != 1) return Err(fd, 404, "building not found");
        state->index.Remove(bid);
        Reply(fd, 200, "{\"ok\":true,\"deleted_id\":" + std::to_string(bid) + "}");
    });

    // POST /api/buildings/collide — 一期碰撞权威查询（Box/OBB SAT 15 轴 + Swept-AABB 薄墙兜底）
    http.Route("POST", "/api/buildings/collide", false, [&clock, state](int fd, const Request& r) {
        int32_t mapId = 0;
        xyzt::core::Vec3Mm start{0, 0, 0}, end{0, 0, 0}, half{300, 900, 300};
        uint8_t layer = 0;
        uint32_t mask = 0xFFFFFFFFu;
        bool bad = false;
        bool ok = FlatJson::Parse(r.body, [&](std::string_view k, std::string_view v, bool isStr) {
            if (isStr) { bad = true; return; }
            int64_t val = 0;
            if (!FlatJson::StrictInt64(v, val) || val < -2097152000LL || val > 4294967295LL) { bad = true; return; }
            if (k == "map_id" && val >= -2147483648LL && val <= 2147483647LL) mapId = static_cast<int32_t>(val);
            else if (k == "start_x_mm") start.x = val;
            else if (k == "start_y_mm") start.y = val;
            else if (k == "start_z_mm") start.z = val;
            else if (k == "end_x_mm") end.x = val;
            else if (k == "end_y_mm") end.y = val;
            else if (k == "end_z_mm") end.z = val;
            else if (k == "hx_mm") half.x = val;
            else if (k == "hy_mm") half.y = val;
            else if (k == "hz_mm") half.z = val;
            else if (k == "layer" && val >= 0 && val <= 31) layer = static_cast<uint8_t>(val);
            else if (k == "mask" && val >= 0) mask = static_cast<uint32_t>(val);
            else bad = true;
        });
        if (!ok || bad || half.x <= 0 || half.y <= 0 || half.z <= 0 ||
            half.x > 640000 || half.y > 640000 || half.z > 640000)
            return Err(fd, 400, "invalid collide request");
        auto cr = state->index.SweepDynamicBox(clock.NowTick(), mapId, 0, layer, mask, start, end, half);
        Reply(fd, 200, std::string("{\"hit\":") + (cr.hit ? "true" : "false") +
                       ",\"tick\":" + std::to_string(cr.tick) +
                       ",\"formula_version\":" + std::to_string(cr.formula_version) +
                       ",\"building_id\":" + std::to_string(cr.entity_b) +
                       ",\"node_id\":" + std::to_string(cr.node_id_b) +
                       ",\"toi_q30\":" + std::to_string(cr.toi_q30) + "}");
    }, Policy::RateLimit);
}
