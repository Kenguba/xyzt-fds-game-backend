// modules/map/MapModule.cpp — 地图 Parcel / DiffBlob v2 / 块通信 HTTP 路由（Batch 3B）
#include "modules/map/MapModule.h"

#include <charconv>
#include <cinttypes>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "core/ChunkComm.h"
#include "core/MapDiffV2.h"
#include "db/Database.h"
#include "modules/AuthHelper.h"
#include "net/HttpServer.h"
#include "util/Clock.h"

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

struct MapState {
  std::mutex mu;
  std::unordered_map<uint32_t, std::unique_ptr<ChunkStore>> stores;
  ChunkCommRouter comm;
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
}  // namespace

void RegisterMapModule(HttpServer& http, Database& db, ServerClock& clock) {
  auto st = std::make_shared<MapState>();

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
}
