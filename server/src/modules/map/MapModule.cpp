// modules/map/MapModule.cpp — 地图 Parcel / DiffBlob v2 / 块通信 / 统一一位置一模型存储与 AOI 路由
#include "modules/map/MapModule.h"

#include <charconv>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <libpq-fe.h>

#include "core/ChunkComm.h"
#include "core/MapDiffV2.h"
#include "core/SlotStorage.h"
#include "db/Database.h"
#include "modules/AuthHelper.h"
#include "net/HttpServer.h"
#include "util/Clock.h"
#include "util/Crypto.h"
#include "util/Json.h"

namespace {
using namespace xyzt::core;
constexpr uint64_t kSeed = 0x58595A5446445331ULL;
constexpr int64_t kLim = 2097152000LL;
constexpr const char* kJsonCT = "application/json; charset=utf-8";

void Err(int fd, int s, const char* c) { HttpReply(fd, s, kJsonCT, std::string("{\"error\":\"") + c + "\"}"); }

bool StrictI64(std::string_view sv, int64_t lo, int64_t hi, int64_t& out) {
  int64_t v = 0;
  auto [p, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), v);
  if (sv.empty() || ec != std::errc{} || p != sv.data() + sv.size() || v < lo || v > hi) return false;
  out = v; return true;
}

bool QInt(const std::string& q, const char* k, int64_t lo, int64_t hi, int64_t def, int64_t& out) {
  const std::string pat = std::string(k) + "=";
  size_t p = 0;
  while (p < q.size()) {
    size_t e = q.find('&', p);
    if (e == std::string::npos) e = q.size();
    if (e - p >= pat.size() && q.compare(p, pat.size(), pat) == 0)
      return StrictI64({q.data() + p + pat.size(), e - p - pat.size()}, lo, hi, out);
    p = e + 1;
  }
  out = def; return true;
}

bool JInt(const std::string& b, const char* k, int64_t lo, int64_t hi, int64_t def, bool req, int64_t& out) {
  const std::string pat = std::string("\"") + k + "\"";
  size_t p = b.find(pat);
  if (p == std::string::npos) { if (req) return false; out = def; return true; }
  if ((p = b.find(':', p + pat.size())) == std::string::npos) return false;
  for (++p; p < b.size() && (b[p] == ' ' || b[p] == '\t'); ++p) {}
  size_t e = p + (p < b.size() && b[p] == '-' ? 1 : 0);
  while (e < b.size() && b[e] >= '0' && b[e] <= '9') ++e;
  if (e == p || (e < b.size() && (b[e] == '.' || b[e] == 'e' || b[e] == 'E'))) return false;
  return StrictI64({b.data() + p, e - p}, lo, hi, out);
}

std::string JStr(const std::string& b, const char* k) {
  std::string out;
  FlatJson::Parse(b, [&](std::string_view key, std::string_view val, bool isStr) {
    if (isStr && key == k) out = FlatJson::Str(val);
  });
  return out;
}

bool EtagMatch(std::string_view inm, std::string_view etag) noexcept {
  if (inm.size() >= 2 && inm.front() == '"' && inm.back() == '"') inm = inm.substr(1, inm.size() - 2);
  return !etag.empty() && inm == etag;
}

struct MapState {
  std::mutex mu;
  std::unordered_map<uint32_t, std::unique_ptr<ChunkStore>> stores;
  ChunkCommRouter comm;
  SlotWorldIndex slots{kSeed};
  std::mutex slotMu;  // 审查修：内存变更+落库+回滚串行化
  bool slotsLoaded = false;
  ChunkStore* Store(uint32_t mid, uint64_t tick, std::string* err) {
    if (auto it = stores.find(mid); it != stores.end()) return it->second.get();
    if (stores.size() >= 64) { if (err) *err = "too many maps"; return nullptr; }
    const std::string dir = "data/chunks/" + std::to_string(mid);  // 每 map 独立目录，防 MANIFEST map_id 冲突
    std::error_code ec; std::filesystem::create_directories(dir, ec);
    auto s = std::make_unique<ChunkStore>();
    if (!s->Open(dir, mid, tick, err)) return nullptr;
    ChunkStore* p = s.get(); stores.emplace(mid, std::move(s)); return p;
  }
};
// 审查修：以 DB 为准装载批准/槽位/去重（启动与落库失败回滚共用）；失败返回 false 保持 fail-closed
bool LoadSlotsFromDb(MapState& st, Database& db) {
  auto* meta = db.Router().Route(DbRole::Meta);
  if (!meta) return false;
  std::vector<ChunkApprovalRect> appr;
  std::vector<std::tuple<uint32_t, uint64_t, StoredSlot>> slots;
  std::unordered_map<std::string, uint64_t> dedup;
  {
    std::lock_guard<std::mutex> g(meta->Mutex());
    PGresult* r = meta->Query(
        "SELECT map_id,face_id,owner_uid,cx0,cz0,width,depth,COALESCE(op_id,'') FROM chunk_approvals", {});
    if (!r) return false;
    for (int i = 0; i < PQntuples(r); ++i) {
      ChunkApprovalRect a;
      a.map_id = std::stoul(PQgetvalue(r, i, 0)); a.face_id = std::stoi(PQgetvalue(r, i, 1));
      a.owner_uid = std::stoll(PQgetvalue(r, i, 2)); a.cx0 = std::stoi(PQgetvalue(r, i, 3));
      a.cz0 = std::stoi(PQgetvalue(r, i, 4)); a.width = std::stoi(PQgetvalue(r, i, 5));
      a.depth = std::stoi(PQgetvalue(r, i, 6));
      appr.push_back(a);
      if (PQgetvalue(r, i, 7)[0])
        dedup[std::to_string(a.map_id) + ":" + std::to_string(a.owner_uid) + ":appr:" + PQgetvalue(r, i, 7)] = 1;
    }
    PQclear(r);
    r = meta->Query(
        "SELECT map_id,chunk_key,local_slot,template_id,yaw_u8,scale_u8,flags_u8,owner_uid,"
        "anchor_chunk_key,anchor_local_slot,rev,updated_tick,span_x,span_z,span_y FROM world_slots", {});
    if (!r) return false;
    for (int i = 0; i < PQntuples(r); ++i) {
      StoredSlot stt;
      stt.rec.local_slot = std::stoi(PQgetvalue(r, i, 2));
      stt.rec.template_id = std::stoi(PQgetvalue(r, i, 3));
      stt.rec.yaw_u8 = std::stoi(PQgetvalue(r, i, 4));
      stt.rec.scale_u8 = std::stoi(PQgetvalue(r, i, 5));
      stt.rec.flags_u8 = std::stoi(PQgetvalue(r, i, 6));
      stt.owner_uid = std::stoll(PQgetvalue(r, i, 7));
      stt.anchor_chunk_key = std::stoull(PQgetvalue(r, i, 8));
      stt.anchor_local_slot = std::stoi(PQgetvalue(r, i, 9));
      stt.rev = std::stoull(PQgetvalue(r, i, 10));
      stt.updated_tick = std::stoull(PQgetvalue(r, i, 11));
      stt.span_x = std::stoi(PQgetvalue(r, i, 12));
      stt.span_z = std::stoi(PQgetvalue(r, i, 13));
      stt.span_y = std::stoi(PQgetvalue(r, i, 14));
      stt.rec.rev_u16 = (stt.rec.flags_u8 & kSlotFlagOccupyRef)
                            ? stt.anchor_local_slot
                            : static_cast<uint16_t>(stt.rev & 0xFFFFU);
      slots.emplace_back(std::stoul(PQgetvalue(r, i, 0)),
                         static_cast<uint64_t>(std::stoll(PQgetvalue(r, i, 1))), stt);
    }
    PQclear(r);
    r = meta->Query("SELECT map_id,uid,op_id,result_rev FROM slot_op_dedup", {});
    if (!r) return false;
    for (int i = 0; i < PQntuples(r); ++i)
      dedup[std::string(PQgetvalue(r, i, 0)) + ":" + PQgetvalue(r, i, 1) + ":" + PQgetvalue(r, i, 2)] =
          std::stoull(PQgetvalue(r, i, 3));
    PQclear(r);
  }
  st.slots.Restore(std::move(appr), std::move(slots), std::move(dedup));
  st.slotsLoaded = true;
  return true;
}
}  // namespace

void RegisterMapModule(HttpServer& http, Database& db, ServerClock& clock) {
  auto st = std::make_shared<MapState>();
  if (db.Connected()) LoadSlotsFromDb(*st, db);  // 失败则 slotsLoaded=false，写接口 fail-closed 并重试装载

  http.Route("GET", "/api/map/parcel", false, [st](int fd, const Request& r) {
    int64_t mid = 1, fid = 0, px = 0, pz = 0;
    if (!QInt(r.query, "map_id", 1, 1000000, 1, mid) || !QInt(r.query, "face_id", 0, 3, 0, fid) ||
        !QInt(r.query, "px", -4096, 4095, 0, px) || !QInt(r.query, "pz", -4096, 4095, 0, pz))
      return Err(fd, 400, "invalid_parcel_params");
    auto p = BuildParcelInfo(kSeed, static_cast<uint32_t>(mid), static_cast<uint8_t>(fid),
                             static_cast<int32_t>(px), static_cast<int32_t>(pz));
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "{\"map_id\":%u,\"face_id\":%u,\"px\":%d,\"pz\":%d,\"parcel_size_mm\":%" PRId64
                  ",\"chunk_x_min\":%d,\"chunk_z_min\":%d,\"chunks_per_side\":8,\"biome_id\":%u,\"seed_lo\":%u}",
                  p.map_id, p.face_id, p.px, p.pz, kParcelSizeMm, p.chunk_x_min, p.chunk_z_min, p.biome_id, p.seed_lo);
    HttpReply(fd, 200, kJsonCT, buf);
  }, Policy::RateLimit);

  // 只读拉取共用：按列名拼JSON行，kind/zone_type加引号，params原样，其余直出
  auto pull = [&http, &db](const char* path, const char* sql, const char* key, bool formula) {
    http.Route("GET", path, false, [&db, sql, key, formula](int fd, const Request& r) {
      int64_t mid = 0;
      if (!QInt(r.query, "map_id", -1000000, 1000000, 0, mid)) return Err(fd, 400, "invalid_map_id");
      auto* meta = db.Connected() ? db.Router().Route(DbRole::Meta) : nullptr;
      if (!meta) return Err(fd, 503, "meta_off");
      std::string out;
      {
        std::unique_lock<std::mutex> g(meta->Mutex());
        PGresult* res = meta->Query(sql, {std::to_string(mid)});
        if (!res) { g.unlock(); return Err(fd, 500, "db_err"); }
        out = "{\"map_id\":" + std::to_string(mid) + (formula ? ",\"formula_ver\":1" : "") +
              ",\"count\":" + std::to_string(PQntuples(res)) + ",\"" + key + "\":[";
        for (int i = 0; i < PQntuples(res); ++i) {
          if (i) out += ',';
          out += '{';
          for (int j = 0; j < PQnfields(res); ++j) {
            const std::string name = PQfname(res, j);
            if (j) out += ',';
            out += "\"" + name + "\":";
            if (name == "kind" || name == "zone_type" || name == "zone_key" || name == "script_id" || name == "script_ver" || name == "entry_url" || name == "css_url" || name == "entry_export" || name == "sha256" || name == "surface_mode") out += "\"" + FlatJson::Escape(PQgetvalue(res, i, j)) + "\"";
            else out += PQgetvalue(res, i, j);
          }
          out += '}';
        }
        PQclear(res);
      }
      const std::string body = out + "]}";
      const std::string etag = crypto::Sha256Hex(body);
      const std::string ex = "ETag: \"" + etag + "\"\r\nCache-Control: public, max-age=10\r\n";
      if (EtagMatch(r.Header("if-none-match"), etag)) return HttpReplyEx(fd, 304, kJsonCT, "", ex);
      HttpReplyEx(fd, 200, kJsonCT, body, ex);
    }, Policy::ReadPull);
  };
  // GET /api/roads 路网拉取（兼容追加高架y1/y2/deck_h/pier_spacing）
  pull("/api/roads",
       "SELECT id,kind,x1_mm,z1_mm,x2_mm,z2_mm,width_mm,yaw_mdeg,y1_mm,y2_mm,deck_h_mm,pier_spacing_mm "
       "FROM road_segments WHERE map_id=$1 AND deleted_at IS NULL ORDER BY id LIMIT 1000", "roads", false);
  // GET /api/terrain 地形/水域/RGB草地参数区拉取（上限200，带ETag/304）
  pull("/api/terrain",
       "SELECT id,formula_ver,zone_type,min_x_mm,max_x_mm,min_z_mm,max_z_mm,base_y_mm,peak_y_mm,blend_mm,"
       "COALESCE(water_surface_mm::text,'null') AS water_surface_mm,"
       "COALESCE(water_bed_mm::text,'null') AS water_bed_mm,priority,surface_mode,recipe_ver,layout_seed,"
       "surface_flags,COALESCE(splat_asset_id::text,'null') AS splat_asset_id,region_id,params::text AS params "
       "FROM terrain_zones WHERE map_id=$1 AND deleted_at IS NULL ORDER BY priority DESC,id LIMIT 200",
       "zones", true);

  // GET /api/regions — 世界地图层级区域注册表（支持 ?country=&province=&prefix=&parent_id=）
  http.Route("GET", "/api/regions", false, [&db](int fd, const Request& r) {
    int64_t mid = 0;
    if (!QInt(r.query, "map_id", -1000000, 1000000, 0, mid)) return Err(fd, 400, "invalid_map_id");
    auto qstr = [&](const char* k) -> std::string {
      std::string p = std::string(k) + "=";
      for (size_t i = 0, e = 0; i < r.query.size(); i = e + 1) {
        e = r.query.find('&', i); if (e == std::string::npos) e = r.query.size();
        if (e - i >= p.size() && r.query.compare(i, p.size(), p) == 0) return r.query.substr(i + p.size(), e - i - p.size());
      }
      return {};
    };
    auto* meta = db.Connected() ? db.Router().Route(DbRole::Meta) : nullptr;
    if (!meta) return Err(fd, 503, "meta_off");
    std::vector<std::string> params{std::to_string(mid)};
    std::string where = "WHERE map_id=$1 AND deleted_at IS NULL";
    if (auto c = qstr("country"); !c.empty()) { params.push_back(c); where += " AND country_code=$" + std::to_string(params.size()); }
    if (auto p = qstr("province"); !p.empty()) { params.push_back(p); where += " AND subdivision_code=$" + std::to_string(params.size()); }
    if (auto px = qstr("prefix"); !px.empty()) { params.push_back(px); where += " AND prefix=$" + std::to_string(params.size()); }
    if (auto pid = qstr("parent_id"); !pid.empty()) { params.push_back(pid); where += " AND parent_region_id=$" + std::to_string(params.size()); }
    std::string anchor = "null", arr = "[";
    {
      std::lock_guard<std::mutex> g(meta->Mutex());
      if (PGresult* ar = meta->Query("SELECT anchor_name,country_code,subdivision_code,origin_lat_udeg,origin_lng_udeg,meters_per_unit,north_sign FROM world_geo_anchors WHERE map_id=$1", {std::to_string(mid)})) {
        if (PQntuples(ar) > 0) {
          anchor = "{\"anchor_name\":\"" + FlatJson::Escape(PQgetvalue(ar,0,0)) + "\",\"country_code\":\"" + FlatJson::Escape(PQgetvalue(ar,0,1)) +
                   "\",\"subdivision_code\":\"" + FlatJson::Escape(PQgetvalue(ar,0,2)) + "\",\"origin_lat_udeg\":" + PQgetvalue(ar,0,3) +
                   ",\"origin_lng_udeg\":" + PQgetvalue(ar,0,4) + ",\"meters_per_unit\":" + PQgetvalue(ar,0,5) + ",\"north_sign\":" + PQgetvalue(ar,0,6) + "}";
        }
        PQclear(ar);
      }
      const std::string sql = "SELECT id,region_code,COALESCE(parent_region_id::text,'null'),country_code,subdivision_code,prefix,region_name,display_name,shape,"
        "center_x_mm,center_z_mm,width_mm,depth_mm,radius_mm,peak_y_mm,min_x_mm,max_x_mm,min_z_mm,max_z_mm,"
        "center_lat_udeg,center_lng_udeg,geometry_version,priority,params::text,"
        "(SELECT COUNT(*) FROM buildings b WHERE b.region_id=world_regions.id AND b.deleted_at IS NULL) AS bld_cnt,"
        "(SELECT COUNT(*) FROM scene_model_placements p WHERE p.region_id=world_regions.id AND p.deleted_at IS NULL) AS plc_cnt "
        "FROM world_regions " + where + " ORDER BY priority DESC, id ASC LIMIT 200";
      if (PGresult* res = meta->Query(sql.c_str(), params)) {
        for (int i = 0; i < PQntuples(res); ++i) {
          if (i) arr += ',';
          auto G = [&](int c){ return std::string(PQgetvalue(res, i, c)); };
          arr += "{\"id\":" + G(0) + ",\"region_code\":\"" + FlatJson::Escape(G(1)) + "\",\"parent_region_id\":" + G(2) +
                 ",\"country_code\":\"" + FlatJson::Escape(G(3)) + "\",\"subdivision_code\":\"" + FlatJson::Escape(G(4)) +
                 "\",\"prefix\":\"" + FlatJson::Escape(G(5)) + "\",\"region_name\":\"" + FlatJson::Escape(G(6)) +
                 "\",\"display_name\":\"" + FlatJson::Escape(G(7)) + "\",\"shape\":\"" + FlatJson::Escape(G(8)) +
                 "\",\"center_x_mm\":" + G(9) + ",\"center_z_mm\":" + G(10) + ",\"width_mm\":" + G(11) + ",\"depth_mm\":" + G(12) +
                 ",\"radius_mm\":" + G(13) + ",\"peak_y_mm\":" + G(14) + ",\"min_x_mm\":" + G(15) + ",\"max_x_mm\":" + G(16) +
                 ",\"min_z_mm\":" + G(17) + ",\"max_z_mm\":" + G(18) + ",\"center_lat_udeg\":" + G(19) + ",\"center_lng_udeg\":" + G(20) +
                 ",\"geometry_version\":" + G(21) + ",\"priority\":" + G(22) + ",\"params\":" + G(23) +
                 ",\"building_count\":" + G(24) + ",\"placement_count\":" + G(25) + "}";
        }
        PQclear(res);
      }
    }
    arr += "]";
    const std::string body = "{\"map_id\":" + std::to_string(mid) + ",\"geo_anchor\":" + anchor + ",\"regions\":" + arr + "}";
    const std::string etag = crypto::Sha256Hex(body);
    const std::string ex = "ETag: \"" + etag + "\"\r\nCache-Control: public, max-age=15\r\n";
    if (EtagMatch(r.Header("if-none-match"), etag)) return HttpReplyEx(fd, 304, kJsonCT, "", ex);
    HttpReplyEx(fd, 200, kJsonCT, body, ex);
  }, Policy::ReadPull);

  // GET /api/regions/lookup?map_id=0&x_mm=...&z_mm=... 或 ?lat=...&lng=... 坐标/经纬度双向解析
  http.Route("GET", "/api/regions/lookup", false, [&db](int fd, const Request& r) {
    int64_t mid = 0, xm = 0, zm = 0;
    if (!QInt(r.query, "map_id", -1000000, 1000000, 0, mid)) return Err(fd, 400, "invalid_map_id");
    auto qd = [&](const char* k, double& out) -> bool {
      std::string p = std::string(k) + "=";
      size_t pos = r.query.find(p); if (pos == std::string::npos) return false;
      pos += p.size(); size_t e = r.query.find('&', pos);
      std::string tok = r.query.substr(pos, e == std::string::npos ? e : e - pos);
      if (tok.empty()) return false;
      char* ep = nullptr; double v = std::strtod(tok.c_str(), &ep);
      if (!ep || *ep != '\0' || !std::isfinite(v)) return false;
      out = v; return true;
    };
    auto* meta = db.Connected() ? db.Router().Route(DbRole::Meta) : nullptr;
    if (!meta) return Err(fd, 503, "meta_off");
    double origLat = 35.454954, origLng = 139.631386, mpu = 1.0;
    int northSign = -1;
    std::string regionJson = "null";
    double lat = 0, lng = 0;
    bool hasLatLng = qd("lat", lat) && qd("lng", lng);
    bool hasMm = (r.query.find("x_mm=") != std::string::npos && r.query.find("z_mm=") != std::string::npos &&
                  QInt(r.query, "x_mm", -kLim, kLim, 0, xm) && QInt(r.query, "z_mm", -kLim, kLim, 0, zm));
    if (!hasLatLng && !hasMm) return Err(fd, 400, "need_coords_or_latlng");
    {
      std::lock_guard<std::mutex> g(meta->Mutex());
      if (PGresult* ar = meta->Query("SELECT origin_lat_udeg,origin_lng_udeg,meters_per_unit,north_sign FROM world_geo_anchors WHERE map_id=$1", {std::to_string(mid)})) {
        if (PQntuples(ar) > 0) {
          origLat = std::atof(PQgetvalue(ar,0,0)) / 1e6; origLng = std::atof(PQgetvalue(ar,0,1)) / 1e6;
          mpu = std::atof(PQgetvalue(ar,0,2)); northSign = std::atoi(PQgetvalue(ar,0,3));
        }
        PQclear(ar);
      }
      const double mPerLat = 111320.0, mPerLng = 111320.0 * std::cos(origLat * 3.141592653589793 / 180.0);
      if (hasLatLng) {
        xm = static_cast<int64_t>(std::llround(((lng - origLng) * mPerLng / mpu) * 1000.0));
        zm = static_cast<int64_t>(std::llround((northSign * (lat - origLat) * mPerLat / mpu) * 1000.0));
      } else {
        lat = origLat + (northSign * (xm ? 1.0 : 1.0) * (zm / 1000.0) * mpu) / mPerLat;
        lng = origLng + ((xm / 1000.0) * mpu) / mPerLng;
      }
      if (PGresult* res = meta->Query(
          "SELECT id,region_code,country_code,subdivision_code,prefix,region_name,display_name,priority FROM world_regions "
          "WHERE map_id=$1 AND deleted_at IS NULL AND prefix<>'SKY' AND ("
          "(shape='rect' AND $2::bigint BETWEEN min_x_mm AND max_x_mm AND $3::bigint BETWEEN min_z_mm AND max_z_mm) OR "
          "(shape='circle' AND (($2::double precision-center_x_mm)*($2::double precision-center_x_mm)+($3::double precision-center_z_mm)*($3::double precision-center_z_mm))<=(radius_mm::double precision*radius_mm::double precision))) "
          "ORDER BY priority DESC, id ASC LIMIT 1",
          {std::to_string(mid), std::to_string(xm), std::to_string(zm)})) {
        if (PQntuples(res) > 0) {
          regionJson = "{\"id\":" + std::string(PQgetvalue(res,0,0)) + ",\"region_code\":\"" + FlatJson::Escape(PQgetvalue(res,0,1)) +
                       "\",\"country_code\":\"" + FlatJson::Escape(PQgetvalue(res,0,2)) + "\",\"subdivision_code\":\"" + FlatJson::Escape(PQgetvalue(res,0,3)) +
                       "\",\"prefix\":\"" + FlatJson::Escape(PQgetvalue(res,0,4)) + "\",\"region_name\":\"" + FlatJson::Escape(PQgetvalue(res,0,5)) +
                       "\",\"display_name\":\"" + FlatJson::Escape(PQgetvalue(res,0,6)) + "\",\"priority\":" + PQgetvalue(res,0,7) + "}";
        }
        PQclear(res);
      }
    }
    char buf[192];
    std::snprintf(buf, sizeof(buf), "{\"map_id\":%" PRId64 ",\"x_mm\":%" PRId64 ",\"z_mm\":%" PRId64 ",\"lat\":%.6f,\"lng\":%.6f,\"region\":", mid, xm, zm, lat, lng);
    HttpReply(fd, 200, kJsonCT, std::string(buf) + regionJson + "}");
  }, Policy::ReadPull);
  // GET /api/script-zones 天空/程序化脚本区域映射拉取（上限200，只下发脚本映射不下发模型）
  pull("/api/script-zones",
       "SELECT id,zone_key,zone_type,min_x_mm,max_x_mm,min_y_mm,max_y_mm,min_z_mm,max_z_mm,"
       "center_x_mm,center_y_mm,center_z_mm,altitude_layer,script_id,script_ver,entry_url,css_url,"
       "entry_export,sha256,load_dist_mm,unload_dist_mm,load_min_y_mm,unload_min_y_mm,priority,params::text AS params "
       "FROM script_zones WHERE map_id=$1 AND deleted_at IS NULL ORDER BY priority DESC,id LIMIT 200",
       "zones", false);

  http.Route("GET", "/api/map/chunk", false, [st, &clock](int fd, const Request& r) {
    int64_t mid = 1, fid = 0, cx = 0, cy = 0, cz = 0;
    if (!QInt(r.query, "map_id", 1, 1000000, 1, mid) || !QInt(r.query, "face_id", 0, 3, 0, fid) ||
        !QInt(r.query, "cx", kMinChunkCoord, kMaxChunkCoord, 0, cx) ||
        !QInt(r.query, "cy", kMinChunkCoord, kMaxChunkCoord, 0, cy) ||
        !QInt(r.query, "cz", kMinChunkCoord, kMaxChunkCoord, 0, cz))
      return Err(fd, 400, "invalid_chunk_params");
    std::lock_guard<std::mutex> lk(st->mu);
    std::string err; auto* store = st->Store(static_cast<uint32_t>(mid), clock.NowTick(), &err);
    if (!store) return Err(fd, 500, "chunk_store_open_failed");
    std::vector<ChunkObjectRecord> objs; uint64_t bt = 0, key = 0; bool mat = false;
    if (!LoadChunkObjects(*store, kSeed, static_cast<uint32_t>(mid), static_cast<uint8_t>(fid),
                          static_cast<int32_t>(cx), static_cast<int32_t>(cy), static_cast<int32_t>(cz),
                          objs, bt, mat, &err))
      return Err(fd, 500, "chunk_load_failed");
    MakeMapChunkKey(static_cast<uint8_t>(fid), static_cast<int32_t>(cx), static_cast<int32_t>(cy),
                    static_cast<int32_t>(cz), key);
    char buf[224];
    std::snprintf(buf, sizeof(buf),
                  "{\"chunk_key\":%" PRIu64 ",\"map_id\":%" PRId64 ",\"face_id\":%" PRId64
                  ",\"materialized\":%s,\"base_t\":%" PRIu64 ",\"object_count\":%zu}",
                  key, mid, fid, mat ? "true" : "false", bt, objs.size());
    HttpReply(fd, 200, kJsonCT, buf);
  }, Policy::RateLimit);

  http.Route("POST", "/api/map/chunk/diff", false, [st, &db, &clock](int fd, const Request& r) {
    AccountRecord me;
    if (int rc = auth::Authenticate(db, r, me); rc != 0) return Err(fd, rc, "unauthorized");
    int64_t mid = 1, fid = 0, cx = 0, cy = 0, cz = 0, op = 1, m48 = 0, tid = 1, yaw = 0, sc = 0;
    if (!JInt(r.body, "map_id", 1, 1000000, 1, false, mid) || !JInt(r.body, "face_id", 0, 3, 0, false, fid) ||
        !JInt(r.body, "cx", kMinChunkCoord, kMaxChunkCoord, 0, false, cx) ||
        !JInt(r.body, "cy", kMinChunkCoord, kMaxChunkCoord, 0, false, cy) ||
        !JInt(r.body, "cz", kMinChunkCoord, kMaxChunkCoord, 0, false, cz) ||
        !JInt(r.body, "op_type", 1, 2, 1, false, op) ||
        !JInt(r.body, "morton48", 0, static_cast<int64_t>(kMorton48Mask), 0, true, m48) ||
        !JInt(r.body, "template_id", 0, 4294967295LL, 1, false, tid) ||
        !JInt(r.body, "yaw_u16", 0, 65535, 0, false, yaw) || !JInt(r.body, "scale_state", 0, 255, 0, false, sc))
      return Err(fd, 400, "invalid_diff_payload");
    DiffOp dop{static_cast<uint8_t>(op), static_cast<uint8_t>(sc), static_cast<uint16_t>(yaw),
               static_cast<uint32_t>(tid), static_cast<uint64_t>(m48), 0ULL};
    std::lock_guard<std::mutex> lk(st->mu);
    std::string err; const uint64_t tick = clock.NowTick(); bool mat = false; uint64_t key = 0;
    auto* store = st->Store(static_cast<uint32_t>(mid), tick, &err);
    if (!store || !SaveChunkDiff(*store, kSeed, static_cast<uint32_t>(mid), static_cast<uint8_t>(fid),
                                 static_cast<int32_t>(cx), static_cast<int32_t>(cy), static_cast<int32_t>(cz),
                                 tick, {dop}, mat, &err))
      return Err(fd, 500, "chunk_diff_save_failed");
    MakeMapChunkKey(static_cast<uint8_t>(fid), static_cast<int32_t>(cx), static_cast<int32_t>(cy),
                    static_cast<int32_t>(cz), key);
    char buf[160];
    std::snprintf(buf, sizeof(buf), "{\"chunk_key\":%" PRIu64 ",\"materialized\":%s,\"tick\":%" PRIu64 "}",
                  key, mat ? "true" : "false", tick);
    HttpReply(fd, 200, kJsonCT, buf);
  }, Policy::RateLimit);

  http.Route("POST", "/api/map/comm/move", false, [st, &db, &clock](int fd, const Request& r) {
    AccountRecord me;
    if (int rc = auth::Authenticate(db, r, me); rc != 0) return Err(fd, rc, "unauthorized");
    int64_t mid = 1, fid = 0, x = 0, y = 0, z = 0;
    if (!JInt(r.body, "map_id", 1, 1000000, 1, false, mid) || !JInt(r.body, "face_id", 0, 3, 0, false, fid) ||
        !JInt(r.body, "x_mm", -kLim, kLim, 0, true, x) || !JInt(r.body, "y_mm", -kLim, kLim, 0, false, y) ||
        !JInt(r.body, "z_mm", -kLim, kLim, 0, true, z))
      return Err(fd, 400, "invalid_move_payload");
    const uint64_t eid = static_cast<uint64_t>(me.uid);
    std::lock_guard<std::mutex> lk(st->mu);
    if (!st->comm.GetEntity(eid))
      st->comm.RegisterEntity(eid, static_cast<uint32_t>(mid), static_cast<uint8_t>(fid), x, y, z);
    const MoveResult mr = st->comm.MoveEntity(eid, x, y, z);
    st->comm.StepTick(clock.NowTick());
    char buf[224];
    std::snprintf(buf, sizeof(buf),
                  "{\"status\":\"%s\",\"home_chunk_key\":%" PRIu64 ",\"entity_rev\":%u"
                  ",\"x_mm\":%" PRId64 ",\"y_mm\":%" PRId64 ",\"z_mm\":%" PRId64 "}",
                  CommStatusName(mr.status), mr.home_chunk_key, mr.entity_rev, mr.x_mm, mr.y_mm, mr.z_mm);
    HttpReply(fd, 200, kJsonCT, buf);
  }, Policy::RateLimit);

  // ── 统一最省存储与一位置一模型接口 ──────────────────────────────────────────
  http.Route("POST", "/api/chunks/approve", false, [st, &db](int fd, const Request& r) {
    if (!db.Connected()) return Err(fd, 503, "db_unavailable");
    AccountRecord me;
    if (int rc = auth::Authenticate(db, r, me); rc != 0) return Err(fd, rc, "unauthorized");
    int64_t mid = 1, fid = 0, cx0 = 0, cz0 = 0, w = 1, d = 1;
    if (!JInt(r.body, "map_id", 1, 1000000, 1, false, mid) || !JInt(r.body, "face_id", 0, 3, 0, false, fid) ||
        !JInt(r.body, "cx0", kMinChunkCoord, kMaxChunkCoord, 0, true, cx0) ||
        !JInt(r.body, "cz0", kMinChunkCoord, kMaxChunkCoord, 0, true, cz0) ||
        !JInt(r.body, "width", 1, 256, 1, false, w) || !JInt(r.body, "depth", 1, 256, 1, false, d))
      return Err(fd, 400, "invalid_approve_payload");
    const std::string opId = JStr(r.body, "op_id");
    if (opId.size() > 128) return Err(fd, 400, "op_id_too_long");
    std::lock_guard<std::mutex> slotLk(st->slotMu);
    if (!st->slotsLoaded && !LoadSlotsFromDb(*st, db)) return Err(fd, 503, "slots_not_loaded");
    const int32_t quota = me.isAdmin ? 0 : (me.isGuest ? 1 : 16);
    std::string err; bool replayed = false;
    int code = st->slots.ApproveRect(static_cast<uint32_t>(mid), static_cast<uint8_t>(fid), me.uid,
                                     static_cast<int32_t>(cx0), static_cast<int32_t>(cz0),
                                     static_cast<int32_t>(w), static_cast<int32_t>(d), opId, quota, err, replayed);
    if (code != 200) return Err(fd, code, err.c_str());
    if (!replayed) {
      bool ok = false;
      if (auto* meta = db.Router().Route(DbRole::Meta)) {
        std::lock_guard<std::mutex> g(meta->Mutex());
        if (meta->BeginTx()) {
          ok = meta->ExecOk(
              "INSERT INTO chunk_approvals(map_id,face_id,owner_uid,cx0,cz0,width,depth,op_id) "
              "VALUES($1,$2,$3,$4,$5,$6,$7,NULLIF($8,''))",
              {std::to_string(mid), std::to_string(fid), std::to_string(me.uid),
               std::to_string(cx0), std::to_string(cz0), std::to_string(w), std::to_string(d), opId}) &&
              meta->ExecOk(
              "INSERT INTO chunk_quotas(uid,max_chunks,used_chunks) VALUES($1,$2,$3) "
              "ON CONFLICT(uid) DO UPDATE SET used_chunks=chunk_quotas.used_chunks+$3, updated_at=now()",
              {std::to_string(me.uid), std::to_string(quota > 0 ? quota : 1000000), std::to_string(w * d)});
          if (meta->EndTx(ok ? 1 : 0) != (ok ? 1 : 0)) ok = false;
        }
      }
      if (!ok) { LoadSlotsFromDb(*st, db); return Err(fd, 503, "db_write_failed"); }
    }
    char buf[192];
    std::snprintf(buf, sizeof(buf),
                  "{\"ok\":true,\"map_id\":%" PRId64 ",\"cx0\":%" PRId64 ",\"cz0\":%" PRId64
                  ",\"width\":%" PRId64 ",\"depth\":%" PRId64 ",\"replayed\":%s}",
                  mid, cx0, cz0, w, d, replayed ? "true" : "false");
    HttpReply(fd, 200, kJsonCT, buf);
  }, Policy::RateLimit);

  http.Route("GET", "/api/chunks/aoi", false, [st, &db](int fd, const Request& r) {
    int64_t mid = 1, fid = 0, cx = 0, cz = 0, rad = 1, sm = 0;
    if (!QInt(r.query, "map_id", 1, 1000000, 1, mid) || !QInt(r.query, "face_id", 0, 3, 0, fid) ||
        !QInt(r.query, "cx", kMinChunkCoord, kMaxChunkCoord, 0, cx) ||
        !QInt(r.query, "cz", kMinChunkCoord, kMaxChunkCoord, 0, cz) ||
        !QInt(r.query, "radius", 1, 2, 1, rad) || !QInt(r.query, "seed_mode", 0, 2, 0, sm))
      return Err(fd, 400, "invalid_aoi_params");
    if (!st->slotsLoaded) {
      std::lock_guard<std::mutex> slotLk(st->slotMu);
      if (!st->slotsLoaded && db.Connected()) LoadSlotsFromDb(*st, db);
      if (!st->slotsLoaded) return Err(fd, 503, "slots_not_loaded");
    }
    std::string arr = "[";
    size_t n = 0;
    for (int32_t dz = -static_cast<int32_t>(rad); dz <= static_cast<int32_t>(rad); ++dz) {
      for (int32_t dx = -static_cast<int32_t>(rad); dx <= static_cast<int32_t>(rad); ++dx) {
        const int32_t qcx = static_cast<int32_t>(cx) + dx, qcz = static_cast<int32_t>(cz) + dz;
        uint64_t ck = 0;
        if (!MakeMapChunkKey(static_cast<uint8_t>(fid), qcx, 0, qcz, ck)) continue;
        auto diffs = st->slots.GetChunkDiffSlots(static_cast<uint32_t>(mid), ck);
        if (diffs.empty()) continue;  // 未改过/未批准块零存储，不下发冗余数据
        std::vector<uint8_t> blob;
        EncodeSlotBlobV3(diffs, static_cast<uint8_t>(sm), blob, true);
        if (n++) arr += ',';
        arr += "{\"chunk_key\":" + std::to_string(ck) + ",\"cx\":" + std::to_string(qcx) +
               ",\"cz\":" + std::to_string(qcz) + ",\"diff_count\":" + std::to_string(diffs.size()) +
               ",\"blob_sha256\":\"" + crypto::Sha256Hex({reinterpret_cast<const char*>(blob.data()), blob.size()}) +
               "\",\"blob_b64\":\"" + crypto::B64Encode(blob.data(), blob.size()) + "\"}";
      }
    }
    arr += "]";
    const std::string etag = crypto::Sha256Hex(arr);
    const std::string ex = "ETag: \"" + etag + "\"\r\nCache-Control: public, max-age=5\r\n";
    if (EtagMatch(r.Header("if-none-match"), etag)) return HttpReplyEx(fd, 304, kJsonCT, "", ex);
    const std::string body = "{\"format_ver\":3,\"formula_ver\":1,\"seed_mode\":" + std::to_string(sm) +
                             ",\"radius\":" + std::to_string(rad) + ",\"etag\":\"" + etag +
                             "\",\"chunks\":" + arr + "}";
    HttpReplyEx(fd, 200, kJsonCT, body, ex);
  }, Policy::RateLimit);

  http.Route("POST", "/api/slots/mutate", false, [st, &db, &clock](int fd, const Request& r) {
    if (!db.Connected()) return Err(fd, 503, "db_unavailable");
    AccountRecord me;
    if (int rc = auth::Authenticate(db, r, me); rc != 0) return Err(fd, rc, "unauthorized");
    const std::string opStr = JStr(r.body, "op");
    SlotMutateReq req;
    if (opStr == "put") req.op = SlotMutateOp::Put;
    else if (opStr == "replace") req.op = SlotMutateOp::Replace;
    else if (opStr == "delete") req.op = SlotMutateOp::Delete;
    else if (opStr == "move") req.op = SlotMutateOp::Move;
    else return Err(fd, 400, "invalid_op");

    int64_t mid = 1, fid = 0, cx = 0, cz = 0, lay = 0, fl = 0, gx = 0, gz = 0, tid = 0, yaw = 0, sc = 100, flg = kSlotFlagGroundSnap;
    int64_t sx = 1, sz = 1, sy = 1, erev = 0, dcx = 0, dcz = 0, dfl = 0, dgx = 0, dgz = 0;
    if (!JInt(r.body, "map_id", 1, 1000000, 1, false, mid) || !JInt(r.body, "face_id", 0, 3, 0, false, fid) ||
        !JInt(r.body, "cx", kMinChunkCoord, kMaxChunkCoord, 0, true, cx) ||
        !JInt(r.body, "cz", kMinChunkCoord, kMaxChunkCoord, 0, true, cz) ||
        !JInt(r.body, "layer", 0, 7, 0, false, lay) || !JInt(r.body, "floor", kMinFloorIdx, kMaxFloorIdx, 0, false, fl) ||
        !JInt(r.body, "gx", 0, 15, 0, true, gx) || !JInt(r.body, "gz", 0, 15, 0, true, gz) ||
        !JInt(r.body, "template_id", 0, 65535, 0, false, tid) || !JInt(r.body, "yaw_u8", 0, 255, 0, false, yaw) ||
        !JInt(r.body, "scale_u8", 1, 255, 100, false, sc) || !JInt(r.body, "flags_u8", 0, 255, kSlotFlagGroundSnap, false, flg) ||
        !JInt(r.body, "span_x", 1, 16, 1, false, sx) || !JInt(r.body, "span_z", 1, 16, 1, false, sz) ||
        !JInt(r.body, "span_y", 1, 8, 1, false, sy) || !JInt(r.body, "expected_rev", 0, 0x7FFFFFFFLL, 0, false, erev) ||
        !JInt(r.body, "dst_cx", kMinChunkCoord, kMaxChunkCoord, cx, false, dcx) ||
        !JInt(r.body, "dst_cz", kMinChunkCoord, kMaxChunkCoord, cz, false, dcz) ||
        !JInt(r.body, "dst_floor", kMinFloorIdx, kMaxFloorIdx, fl, false, dfl) ||
        !JInt(r.body, "dst_gx", 0, 15, gx, false, dgx) || !JInt(r.body, "dst_gz", 0, 15, gz, false, dgz))
      return Err(fd, 400, "invalid_slot_payload");

    req.map_id = static_cast<uint32_t>(mid); req.face_id = static_cast<uint8_t>(fid);
    req.actor_uid = me.uid; req.is_admin = (me.isAdmin != 0); req.op_id = JStr(r.body, "op_id");
    req.expected_rev = static_cast<uint64_t>(erev);
    req.cx = static_cast<int32_t>(cx); req.cz = static_cast<int32_t>(cz);
    req.layer = static_cast<uint8_t>(lay); req.floor_idx = static_cast<int8_t>(fl);
    req.gx = static_cast<uint8_t>(gx); req.gz = static_cast<uint8_t>(gz);
    req.template_id = static_cast<uint16_t>(tid); req.yaw_u8 = static_cast<uint8_t>(yaw);
    req.scale_u8 = static_cast<uint8_t>(sc); req.flags_u8 = static_cast<uint8_t>(flg);
    req.span_x = static_cast<uint8_t>(sx); req.span_z = static_cast<uint8_t>(sz); req.span_y = static_cast<uint8_t>(sy);
    req.dst_cx = static_cast<int32_t>(dcx); req.dst_cz = static_cast<int32_t>(dcz);
    req.dst_floor_idx = static_cast<int8_t>(dfl); req.dst_gx = static_cast<uint8_t>(dgx); req.dst_gz = static_cast<uint8_t>(dgz);
    req.tick = clock.NowTick();
    if (req.op_id.size() > 128) return Err(fd, 400, "op_id_too_long");
    std::lock_guard<std::mutex> slotLk(st->slotMu);
    if (!st->slotsLoaded && !LoadSlotsFromDb(*st, db)) return Err(fd, 503, "slots_not_loaded");
    const SlotMutateRes res = st->slots.Mutate(req);
    if (res.http_status != 200) {
      char ebuf[192];
      std::snprintf(ebuf, sizeof(ebuf),
                    "{\"error\":\"%s\",\"rev\":%" PRIu64 ",\"current_template_id\":%u}",
                    res.code.c_str(), res.rev, static_cast<unsigned>(res.current_template_id));
      return HttpReply(fd, res.http_status, kJsonCT, ebuf);
    }
    if (!res.idempotent_replay) {
      auto* meta = db.Router().Route(DbRole::Meta);
      bool ok = meta != nullptr;
      if (ok) {
        std::lock_guard<std::mutex> g(meta->Mutex());
        if (!meta->BeginTx()) ok = false;
        if (ok && res.has_deleted_anchor)
          ok = meta->ExecOk(
              "DELETE FROM world_slots WHERE map_id=$1 AND anchor_chunk_key=$2 AND anchor_local_slot=$3",
              {std::to_string(req.map_id), std::to_string(static_cast<int64_t>(res.deleted_anchor_ck)),
               std::to_string(res.deleted_anchor_ls)});
        for (const auto& [wck, wst] : res.written) {
          if (!ok) break;
          ok = meta->ExecOk(
              "INSERT INTO world_slots(map_id,chunk_key,local_slot,template_id,yaw_u8,scale_u8,flags_u8,"
              "owner_uid,anchor_chunk_key,anchor_local_slot,rev,updated_tick,span_x,span_z,span_y) "
              "VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13,$14,$15) "
              "ON CONFLICT(map_id,chunk_key,local_slot) DO UPDATE SET "
              "template_id=EXCLUDED.template_id,yaw_u8=EXCLUDED.yaw_u8,scale_u8=EXCLUDED.scale_u8,"
              "flags_u8=EXCLUDED.flags_u8,owner_uid=EXCLUDED.owner_uid,"
              "anchor_chunk_key=EXCLUDED.anchor_chunk_key,anchor_local_slot=EXCLUDED.anchor_local_slot,"
              "rev=EXCLUDED.rev,updated_tick=EXCLUDED.updated_tick,"
              "span_x=EXCLUDED.span_x,span_z=EXCLUDED.span_z,span_y=EXCLUDED.span_y",
              {std::to_string(req.map_id), std::to_string(static_cast<int64_t>(wck)),
               std::to_string(wst.rec.local_slot), std::to_string(wst.rec.template_id),
               std::to_string(wst.rec.yaw_u8), std::to_string(wst.rec.scale_u8),
               std::to_string(wst.rec.flags_u8), std::to_string(wst.owner_uid),
               std::to_string(static_cast<int64_t>(wst.anchor_chunk_key)),
               std::to_string(wst.anchor_local_slot), std::to_string(wst.rev),
               std::to_string(wst.updated_tick), std::to_string(wst.span_x),
               std::to_string(wst.span_z), std::to_string(wst.span_y)});
        }
        if (ok && !req.op_id.empty())
          ok = meta->ExecOk(
              "INSERT INTO slot_op_dedup(map_id,uid,op_id,result_rev) VALUES($1,$2,$3,$4)",
              {std::to_string(req.map_id), std::to_string(req.actor_uid), req.op_id,
               std::to_string(res.rev)});
        if (meta->EndTx(ok ? 1 : 0) != (ok ? 1 : 0)) ok = false;
      }
      if (!ok) {  // 审查修：落库失败以 DB 为准回滚内存，绝不假装已存；删原 SLT3 覆盖 ChunkStore 混写
        LoadSlotsFromDb(*st, db);
        return Err(fd, 503, "db_write_failed");
      }
    }
    char buf[192];
    std::snprintf(buf, sizeof(buf),
                  "{\"ok\":true,\"chunk_key\":%" PRIu64 ",\"local_slot\":%u,\"rev\":%" PRIu64
                  ",\"replayed\":%s}",
                  res.chunk_key, static_cast<unsigned>(res.local_slot), res.rev,
                  res.idempotent_replay ? "true" : "false");
    HttpReply(fd, 200, kJsonCT, buf);
  }, Policy::RateLimit);
}
