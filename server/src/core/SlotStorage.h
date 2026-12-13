// core/SlotStorage.h — 统一一位置一模型存储 + Chunk 批准压缩 + SLT3 列式 Zstd 差异包
#pragma once

#include <zstd.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "core/ChunkKey.h"
#include "core/Crc32c.h"
#include "core/MapDiffV2.h"
#include "core/Philox4x32.h"

namespace xyzt::core {

constexpr uint8_t kSlotBlobVersion3 = 3U;
constexpr uint8_t kSlotFormulaVersion1 = 1U;
constexpr uint32_t kSlotBlobHeaderSize = 20U;
constexpr uint32_t kMaxSlotBlobRawBytes = 4U * 1024U * 1024U;
constexpr int64_t kSlotCellSizeMm = 4000;  // 4m 小格：64m Chunk = 16x16 格
constexpr int8_t kMinFloorIdx = -8;        // B8..B1 地下 8 层
constexpr int8_t kMaxFloorIdx = 23;        // F0..F23 地面及地上 24 层

constexpr uint8_t kSlotFlagEnterable = 0x01U;
constexpr uint8_t kSlotFlagAnchor = 0x02U;
constexpr uint8_t kSlotFlagOccupyRef = 0x04U;
constexpr uint8_t kSlotFlagTombstone = 0x08U;
constexpr uint8_t kSlotFlagGroundSnap = 0x10U;

enum class SlotLayer : uint8_t { Building = 0, Prop = 1, Foliage = 2, Street = 3 };
enum class SeedMode : uint8_t { Fixed = 0, Random = 1, TimeEpoch = 2 };
enum class SlotMutateOp : uint8_t { Put = 1, Replace = 2, Delete = 3, Move = 4 };

// 16-bit local_slot: [15:13] layer(3b) | [12:8] floor+8(5b) | [7:4] gx(4b) | [3:0] gz(4b)
inline bool PackLocalSlot(uint8_t layer, int8_t floor_idx, uint8_t gx, uint8_t gz, uint16_t& out) noexcept {
  if (layer > 7U || floor_idx < kMinFloorIdx || floor_idx > kMaxFloorIdx || gx > 15U || gz > 15U) return false;
  const uint16_t uf = static_cast<uint16_t>(floor_idx - kMinFloorIdx);
  out = static_cast<uint16_t>((static_cast<uint16_t>(layer) << 13U) | (uf << 8U) |
                              (static_cast<uint16_t>(gx) << 4U) | static_cast<uint16_t>(gz));
  return true;
}

inline void UnpackLocalSlot(uint16_t slot, uint8_t& layer, int8_t& floor_idx, uint8_t& gx, uint8_t& gz) noexcept {
  layer = static_cast<uint8_t>((slot >> 13U) & 0x07U);
  floor_idx = static_cast<int8_t>(((slot >> 8U) & 0x1FU) + kMinFloorIdx);
  gx = static_cast<uint8_t>((slot >> 4U) & 0x0FU);
  gz = static_cast<uint8_t>(slot & 0x0FU);
}

inline int64_t FloorDivMm(int64_t v, int64_t d) noexcept {
  int64_t q = v / d, r = v % d;
  return r < 0 ? q - 1 : q;
}

inline bool WorldMmToSlot(uint8_t face_id, uint8_t layer, int64_t x_mm, int64_t y_mm, int64_t z_mm,
                          uint64_t& chunk_key, uint16_t& local_slot) noexcept {
  const int64_t cx = detail::FloorDiv64000(x_mm), cz = detail::FloorDiv64000(z_mm);
  const int64_t fl = FloorDivMm(y_mm, kSlotCellSizeMm);
  if (cx < kMinChunkCoord || cx > kMaxChunkCoord || cz < kMinChunkCoord || cz > kMaxChunkCoord ||
      fl < kMinFloorIdx || fl > kMaxFloorIdx)
    return false;
  const uint8_t gx = static_cast<uint8_t>((x_mm - cx * kChunkSizeMm) / kSlotCellSizeMm);
  const uint8_t gz = static_cast<uint8_t>((z_mm - cz * kChunkSizeMm) / kSlotCellSizeMm);
  return MakeMapChunkKey(face_id, static_cast<int32_t>(cx), 0, static_cast<int32_t>(cz), chunk_key) &&
         PackLocalSlot(layer, static_cast<int8_t>(fl), gx, gz, local_slot);
}

inline void SlotToWorldMm(uint64_t chunk_key, uint16_t local_slot,
                          int64_t& x_mm, int64_t& y_mm, int64_t& z_mm) noexcept {
  const ChunkKeyParts p = UnpackChunkKey(chunk_key);
  uint8_t layer = 0, gx = 0, gz = 0;
  int8_t fl = 0;
  UnpackLocalSlot(local_slot, layer, fl, gx, gz);
  x_mm = static_cast<int64_t>(p.cx) * kChunkSizeMm + static_cast<int64_t>(gx) * kSlotCellSizeMm;
  y_mm = static_cast<int64_t>(fl) * kSlotCellSizeMm;
  z_mm = static_cast<int64_t>(p.cz) * kChunkSizeMm + static_cast<int64_t>(gz) * kSlotCellSizeMm;
}

// 紧凑位置记录：逻辑净宽 9 B（贴地/省 rev 为 7 B）
struct SlotRecord {
  uint16_t local_slot = 0;
  uint16_t template_id = 0;  // >0 有效模型；0 仅用于墓碑或占用引用
  uint8_t yaw_u8 = 0;
  uint8_t scale_u8 = 100;
  uint8_t flags_u8 = 0;
  uint16_t rev_u16 = 1;
};

struct StoredSlot {
  SlotRecord rec;
  int64_t owner_uid = 0;
  uint64_t anchor_chunk_key = 0;
  uint16_t anchor_local_slot = 0;
  uint8_t span_x = 1, span_z = 1, span_y = 1;
  uint64_t rev = 1;
  uint64_t updated_tick = 0;
};

inline void WriteVarU32(std::vector<uint8_t>& out, uint32_t v) {
  while (v >= 0x80U) { out.push_back(static_cast<uint8_t>((v & 0x7FU) | 0x80U)); v >>= 7U; }
  out.push_back(static_cast<uint8_t>(v));
}

inline bool ReadVarU32(const uint8_t* d, size_t n, size_t& pos, uint32_t& out) noexcept {
  uint32_t v = 0, sh = 0;
  while (pos < n && sh <= 28U) {
    uint8_t b = d[pos++];
    v |= static_cast<uint32_t>(b & 0x7FU) << sh;
    if ((b & 0x80U) == 0U) { out = v; return true; }
    sh += 7U;
  }
  return false;
}

// 编码 SLT3：列式 SoA（local_slot 差分变长 + template_id + yaw + scale + flags + rev）+ Zstd 压缩 + CRC32C
inline bool EncodeSlotBlobV3(const std::vector<SlotRecord>& in_rows, uint8_t seed_mode,
                             std::vector<uint8_t>& out, bool use_zstd = true) {
  std::vector<SlotRecord> rows = in_rows;
  std::sort(rows.begin(), rows.end(), [](const SlotRecord& a, const SlotRecord& b) {
    return a.local_slot < b.local_slot;
  });
  std::vector<uint8_t> raw;
  raw.reserve(rows.size() * 9U);
  uint32_t prev = 0;
  for (const auto& r : rows) {
    WriteVarU32(raw, static_cast<uint32_t>(r.local_slot) - prev);
    prev = r.local_slot;
  }
  const size_t n = rows.size();
  const size_t base = raw.size();
  raw.resize(base + n * 7U);
  uint8_t* p_tid = raw.data() + base;
  uint8_t* p_yaw = p_tid + n * 2U;
  uint8_t* p_sc = p_yaw + n;
  uint8_t* p_fl = p_sc + n;
  uint8_t* p_rev = p_fl + n;
  for (size_t i = 0; i < n; ++i) {
    PutLe<uint16_t>(p_tid + i * 2U, rows[i].template_id);
    p_yaw[i] = rows[i].yaw_u8;
    p_sc[i] = rows[i].scale_u8;
    p_fl[i] = rows[i].flags_u8;
    PutLe<uint16_t>(p_rev + i * 2U, rows[i].rev_u16);
  }

  std::vector<uint8_t> payload;
  uint8_t hdr_flags = 0;
  if (use_zstd && !raw.empty()) {
    size_t bound = ZSTD_compressBound(raw.size());
    payload.resize(bound);
    size_t csz = ZSTD_compress(payload.data(), bound, raw.data(), raw.size(), 3);
    if (!ZSTD_isError(csz) && csz < raw.size()) {
      payload.resize(csz);
      hdr_flags = 1U;
    } else {
      payload = raw;
    }
  } else {
    payload = raw;
  }

  out.assign(kSlotBlobHeaderSize + payload.size(), 0);
  std::memcpy(out.data(), "SLT3", 4);
  out[4] = kSlotBlobVersion3;
  out[5] = kSlotFormulaVersion1;
  out[6] = seed_mode;
  out[7] = hdr_flags;
  PutLe<uint32_t>(out.data() + 8, static_cast<uint32_t>(n));
  PutLe<uint32_t>(out.data() + 12, static_cast<uint32_t>(raw.size()));
  if (!payload.empty()) std::memcpy(out.data() + kSlotBlobHeaderSize, payload.data(), payload.size());
  uint32_t crc = Crc32c(out.data(), 16U);
  if (!payload.empty()) crc = Crc32cUpdate(crc, payload.data(), payload.size());
  PutLe<uint32_t>(out.data() + 16, crc);
  return true;
}

inline bool DecodeSlotBlobV3(const uint8_t* d, size_t n, std::vector<SlotRecord>& out,
                             uint8_t* out_seed_mode = nullptr, std::string* err = nullptr) {
  if (!d || n < kSlotBlobHeaderSize || std::memcmp(d, "SLT3", 4) != 0 || d[4] != kSlotBlobVersion3) {
    if (err) *err = "bad SLT3 header";
    return false;
  }
  const uint8_t hdr_flags = d[7];
  const uint32_t cnt = GetLe<uint32_t>(d + 8);
  const uint32_t raw_sz = GetLe<uint32_t>(d + 12);
  const uint32_t expect_crc = GetLe<uint32_t>(d + 16);
  if (raw_sz > kMaxSlotBlobRawBytes || cnt > 65536U) { if (err) *err = "SLT3 bounds"; return false; }
  uint32_t crc = Crc32c(d, 16U);
  if (n > kSlotBlobHeaderSize) crc = Crc32cUpdate(crc, d + kSlotBlobHeaderSize, n - kSlotBlobHeaderSize);
  if (crc != expect_crc) { if (err) *err = "SLT3 crc mismatch"; return false; }
  if (out_seed_mode) *out_seed_mode = d[6];

  std::vector<uint8_t> raw;
  const uint8_t* src = d + kSlotBlobHeaderSize;
  const size_t src_sz = n - kSlotBlobHeaderSize;
  if (hdr_flags & 1U) {
    raw.resize(raw_sz);
    size_t dsz = ZSTD_decompress(raw.data(), raw_sz, src, src_sz);
    if (ZSTD_isError(dsz) || dsz != raw_sz) { if (err) *err = "SLT3 zstd corrupt"; return false; }
  } else {
    if (src_sz != raw_sz) { if (err) *err = "SLT3 size mismatch"; return false; }
    raw.assign(src, src + src_sz);
  }

  out.clear();
  out.resize(cnt);
  size_t pos = 0;
  uint32_t acc = 0;
  for (uint32_t i = 0; i < cnt; ++i) {
    uint32_t delta = 0;
    if (!ReadVarU32(raw.data(), raw.size(), pos, delta)) { if (err) *err = "SLT3 varint"; return false; }
    acc += delta;
    if (acc > 65535U) { if (err) *err = "SLT3 slot overflow"; return false; }
    out[i].local_slot = static_cast<uint16_t>(acc);
  }
  if (pos + static_cast<size_t>(cnt) * 7U != raw.size()) { if (err) *err = "SLT3 column tail"; return false; }
  const uint8_t* p_tid = raw.data() + pos;
  const uint8_t* p_yaw = p_tid + static_cast<size_t>(cnt) * 2U;
  const uint8_t* p_sc = p_yaw + cnt;
  const uint8_t* p_fl = p_sc + cnt;
  const uint8_t* p_rev = p_fl + cnt;
  for (uint32_t i = 0; i < cnt; ++i) {
    out[i].template_id = GetLe<uint16_t>(p_tid + static_cast<size_t>(i) * 2U);
    out[i].yaw_u8 = p_yaw[i];
    out[i].scale_u8 = p_sc[i];
    out[i].flags_u8 = p_fl[i];
    out[i].rev_u16 = GetLe<uint16_t>(p_rev + static_cast<size_t>(i) * 2U);
  }
  return true;
}

// 确定性三模式种子生成（Fixed / Random / TimeEpoch），生成互不重叠的 4m 建筑槽位
inline std::vector<SlotRecord> GenerateProceduralSlots(
    uint64_t world_seed, uint32_t map_id, uint8_t face_id, int32_t cx, int32_t cy, int32_t cz,
    SeedMode mode = SeedMode::Fixed, uint64_t time_epoch = 0, uint32_t count = 8U) {
  uint64_t eff_seed = world_seed;
  if (mode == SeedMode::Random) eff_seed ^= (static_cast<uint64_t>(map_id) * 0x9E3779B97F4A7C15ULL);
  else if (mode == SeedMode::TimeEpoch) eff_seed ^= (time_epoch * 0xBF58476D1CE4E5B9ULL);
  std::vector<SlotRecord> out;
  out.reserve(count);
  uint32_t used[8] = {};  // 256-bit occupancy for 16x16 cells
  for (uint32_t i = 0; i < count; ++i) {
    auto h = ChunkSeedHash(eff_seed, map_id, face_id, cx, cy, cz, 0x534C4F54U + i);
    uint8_t gx = static_cast<uint8_t>(h[0] & 0x0FU);
    uint8_t gz = static_cast<uint8_t>((h[0] >> 4U) & 0x0FU);
    uint8_t cell = static_cast<uint8_t>((gx << 4U) | gz);
    if (used[cell >> 5U] & (1U << (cell & 31U))) continue;
    used[cell >> 5U] |= (1U << (cell & 31U));
    uint16_t ls = 0;
    PackLocalSlot(static_cast<uint8_t>(SlotLayer::Building), 0, gx, gz, ls);
    out.push_back({ls, static_cast<uint16_t>(1U + (h[1] % 64U)), static_cast<uint8_t>(h[2] & 0xFFU),
                   static_cast<uint8_t>(85U + (h[2] >> 8U) % 31U),
                   static_cast<uint8_t>(kSlotFlagAnchor | kSlotFlagGroundSnap), 1U});
  }
  std::sort(out.begin(), out.end(), [](const SlotRecord& a, const SlotRecord& b) {
    return a.local_slot < b.local_slot;
  });
  return out;
}

struct ChunkApprovalRect {
  uint32_t map_id = 1;
  uint8_t face_id = 0;
  int64_t owner_uid = 0;
  int32_t cx0 = 0, cz0 = 0, width = 1, depth = 1;
};

struct SlotMutateReq {
  uint32_t map_id = 1;
  uint8_t face_id = 0;
  int64_t actor_uid = 0;
  bool is_admin = false;
  SlotMutateOp op = SlotMutateOp::Put;
  std::string op_id;
  uint64_t expected_rev = 0;  // 0 = 不校 CAS；>0 须匹配当前 rev
  int32_t cx = 0, cz = 0;
  uint8_t layer = 0, gx = 0, gz = 0;
  int8_t floor_idx = 0;
  uint16_t template_id = 0;
  uint8_t yaw_u8 = 0, scale_u8 = 100, flags_u8 = kSlotFlagGroundSnap;
  uint8_t span_x = 1, span_z = 1, span_y = 1;
  // Move 目标位
  int32_t dst_cx = 0, dst_cz = 0;
  uint8_t dst_gx = 0, dst_gz = 0;
  int8_t dst_floor_idx = 0;
  uint64_t tick = 0;
  SeedMode seed_mode = SeedMode::Fixed;
  uint64_t time_epoch = 0;
};

struct SlotMutateRes {
  int http_status = 200;
  std::string code = "ok";
  uint64_t chunk_key = 0;
  uint16_t local_slot = 0;
  uint64_t rev = 0;
  uint16_t current_template_id = 0;
  bool idempotent_replay = false;
  // 审查修：完整落库清单（全部占格/墓碑）+ 待删锚点组，防只存锚点、Move 不落库
  std::vector<std::pair<uint64_t, StoredSlot>> written;
  uint64_t deleted_anchor_ck = 0;
  uint16_t deleted_anchor_ls = 0;
  bool has_deleted_anchor = false;
};

// 线程安全一位置一模型权威索引 + Chunk 批准区间表（未批准/未改动零存储）
class SlotWorldIndex {
 public:
  explicit SlotWorldIndex(uint64_t world_seed = 0x58595A5446445331ULL) : seed_(world_seed) {}

  int ApproveRect(uint32_t map_id, uint8_t face_id, int64_t owner_uid, int32_t cx0, int32_t cz0,
                  int32_t width, int32_t depth, const std::string& op_id, int32_t max_quota,
                  std::string& err, bool& replayed) {
    replayed = false;
    if (!IsValidFaceId(face_id) || width <= 0 || depth <= 0 || width > 256 || depth > 256) {
      err = "invalid_chunk_rect"; return 400;
    }
    if (cx0 < kMinChunkCoord || cz0 < kMinChunkCoord ||
        cx0 + width - 1 > kMaxChunkCoord || cz0 + depth - 1 > kMaxChunkCoord) {
      err = "chunk_out_of_bounds"; return 400;
    }
    const int64_t area = static_cast<int64_t>(width) * static_cast<int64_t>(depth);
    std::lock_guard<std::mutex> lk(mu_);
    if (!op_id.empty()) {
      std::string dk = std::to_string(map_id) + ":" + std::to_string(owner_uid) + ":appr:" + op_id;
      if (op_dedup_.count(dk)) { replayed = true; err = "ok"; return 200; }
    }
    int32_t used = used_quota_[owner_uid];
    if (max_quota > 0 && used + area > max_quota) { err = "chunk_quota_exceeded"; return 403; }
    for (const auto& r : approvals_) {
      if (r.map_id != map_id || r.face_id != face_id) continue;
      bool ox = (cx0 < r.cx0 + r.width) && (cx0 + width > r.cx0);
      bool oz = (cz0 < r.cz0 + r.depth) && (cz0 + depth > r.cz0);
      if (ox && oz) { err = "chunk_already_approved"; return 409; }
    }
    approvals_.push_back({map_id, face_id, owner_uid, cx0, cz0, width, depth});
    used_quota_[owner_uid] = used + static_cast<int32_t>(area);
    if (!op_id.empty()) op_dedup_[std::to_string(map_id) + ":" + std::to_string(owner_uid) + ":appr:" + op_id] = 1;
    err = "ok";
    return 200;
  }

  bool IsApproved(uint32_t map_id, uint8_t face_id, int32_t cx, int32_t cz, int64_t* owner_out = nullptr) const {
    std::lock_guard<std::mutex> lk(mu_);
    return IsApprovedLocked(map_id, face_id, cx, cz, owner_out);
  }

  size_t ApprovalRowCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    return approvals_.size();
  }

  size_t ModifiedChunkCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    return chunks_.size();
  }

  SlotMutateRes Mutate(const SlotMutateReq& req) {
    SlotMutateRes res;
    if (!IsValidFaceId(req.face_id) || req.layer > 3U || req.span_x == 0 || req.span_x > 16 ||
        req.span_z == 0 || req.span_z > 16 || req.span_y == 0 || req.span_y > 8) {
      res.http_status = 400; res.code = "invalid_slot_params"; return res;
    }
    uint64_t ck = 0; uint16_t ls = 0;
    if (!MakeMapChunkKey(req.face_id, req.cx, 0, req.cz, ck) ||
        !PackLocalSlot(req.layer, req.floor_idx, req.gx, req.gz, ls)) {
      res.http_status = 400; res.code = "invalid_slot_coord"; return res;
    }
    res.chunk_key = ck; res.local_slot = ls;

    std::lock_guard<std::mutex> lk(mu_);
    if (!req.op_id.empty()) {
      std::string dk = std::to_string(req.map_id) + ":" + std::to_string(req.actor_uid) + ":" + req.op_id;
      if (auto it = op_dedup_.find(dk); it != op_dedup_.end()) {
        res.http_status = 200; res.code = "ok"; res.rev = it->second; res.idempotent_replay = true;
        return res;
      }
    }

    auto checkOwner = [&](int32_t qcx, int32_t qcz) -> bool {
      if (req.is_admin) return true;
      int64_t own = 0;
      return IsApprovedLocked(req.map_id, req.face_id, qcx, qcz, &own) && own == req.actor_uid;
    };

    auto collectFootprint = [&](int32_t bcx, int32_t bcz, int8_t bfl, uint8_t bgx, uint8_t bgz,
                                uint8_t sx, uint8_t sz, uint8_t sy,
                                std::vector<std::pair<uint64_t, uint16_t>>& cells) -> bool {
      cells.clear();
      for (uint8_t dy = 0; dy < sy; ++dy) {
        int fl = static_cast<int>(bfl) + static_cast<int>(dy);
        if (fl < kMinFloorIdx || fl > kMaxFloorIdx) return false;
        for (uint8_t dx = 0; dx < sx; ++dx) {
          for (uint8_t dz = 0; dz < sz; ++dz) {
            int gx_tot = static_cast<int>(bgx) + static_cast<int>(dx);
            int gz_tot = static_cast<int>(bgz) + static_cast<int>(dz);
            int32_t tcx = bcx + (gx_tot / 16), tcz = bcz + (gz_tot / 16);
            uint8_t tgx = static_cast<uint8_t>(gx_tot % 16), tgz = static_cast<uint8_t>(gz_tot % 16);
            if (!checkOwner(tcx, tcz)) return false;
            uint64_t tck = 0; uint16_t tls = 0;
            if (!MakeMapChunkKey(req.face_id, tcx, 0, tcz, tck) ||
                !PackLocalSlot(req.layer, static_cast<int8_t>(fl), tgx, tgz, tls)) return false;
            cells.emplace_back(tck, tls);
          }
        }
      }
      return true;
    };

    auto findSlot = [&](uint64_t qck, uint16_t qls) -> StoredSlot* {
      auto cit = chunks_.find(MapKey(req.map_id, qck));
      if (cit == chunks_.end()) return nullptr;
      auto sit = cit->second.find(qls);
      return sit == cit->second.end() ? nullptr : &sit->second;
    };

    auto isProcedural = [&](int32_t qcx, int32_t qcz, uint16_t qls) -> bool {
      auto base = GenerateProceduralSlots(seed_, req.map_id, req.face_id, qcx, 0, qcz, req.seed_mode, req.time_epoch);
      return std::any_of(base.begin(), base.end(), [&](const SlotRecord& r) { return r.local_slot == qls; });
    };

    if (req.op == SlotMutateOp::Put) {
      if (req.template_id == 0) { res.http_status = 400; res.code = "template_id_required"; return res; }
      std::vector<std::pair<uint64_t, uint16_t>> cells;
      if (!collectFootprint(req.cx, req.cz, req.floor_idx, req.gx, req.gz,
                            req.span_x, req.span_z, req.span_y, cells)) {
        res.http_status = 403; res.code = "chunk_not_approved_or_oob"; return res;
      }
      for (const auto& [tck, tls] : cells) {
        auto* ex = findSlot(tck, tls);
        if (ex && !(ex->rec.flags_u8 & kSlotFlagTombstone)) {
          res.http_status = 409; res.code = "slot_occupied";
          res.rev = ex->rev; res.current_template_id = ex->rec.template_id;
          return res;
        }
      }
      uint64_t new_rev = 1;
      if (auto* ex = findSlot(ck, ls)) new_rev = ex->rev + 1;
      for (size_t i = 0; i < cells.size(); ++i) {
        const auto [tck, tls] = cells[i];
        StoredSlot st;
        st.rec.local_slot = tls;
        st.rec.template_id = (i == 0) ? req.template_id : 0U;
        st.rec.yaw_u8 = req.yaw_u8;
        st.rec.scale_u8 = req.scale_u8;
        st.rec.flags_u8 = static_cast<uint8_t>((req.flags_u8 & (kSlotFlagEnterable | kSlotFlagGroundSnap)) |
                                               (i == 0 ? kSlotFlagAnchor : kSlotFlagOccupyRef));
        st.rec.rev_u16 = (i == 0) ? static_cast<uint16_t>(new_rev & 0xFFFFU) : ls;
        st.owner_uid = req.actor_uid;
        st.anchor_chunk_key = ck;
        st.anchor_local_slot = ls;
        st.span_x = req.span_x; st.span_z = req.span_z; st.span_y = req.span_y;
        st.rev = new_rev; st.updated_tick = req.tick;
        chunks_[MapKey(req.map_id, tck)][tls] = st;
        res.written.emplace_back(tck, st);
      }
      res.rev = new_rev;
    } else if (req.op == SlotMutateOp::Replace) {
      if (req.template_id == 0) { res.http_status = 400; res.code = "template_id_required"; return res; }
      if (!checkOwner(req.cx, req.cz)) { res.http_status = 403; res.code = "chunk_not_approved"; return res; }
      auto* ex = findSlot(ck, ls);
      if (!ex || (ex->rec.flags_u8 & kSlotFlagTombstone) || (ex->rec.flags_u8 & kSlotFlagOccupyRef)) {
        res.http_status = 404; res.code = "slot_not_found"; return res;
      }
      if (req.expected_rev > 0 && ex->rev != req.expected_rev) {
        res.http_status = 409; res.code = "rev_mismatch";
        res.rev = ex->rev; res.current_template_id = ex->rec.template_id; return res;
      }
      ex->rec.template_id = req.template_id;
      ex->rec.yaw_u8 = req.yaw_u8;
      ex->rec.scale_u8 = req.scale_u8;
      ex->rev += 1;
      ex->rec.rev_u16 = static_cast<uint16_t>(ex->rev & 0xFFFFU);
      ex->updated_tick = req.tick;
      res.written.emplace_back(ck, *ex);
      res.rev = ex->rev;
    } else if (req.op == SlotMutateOp::Delete) {
      if (!checkOwner(req.cx, req.cz)) { res.http_status = 403; res.code = "chunk_not_approved"; return res; }
      auto* ex = findSlot(ck, ls);
      if (ex && (ex->rec.flags_u8 & kSlotFlagOccupyRef)) {
        res.http_status = 409; res.code = "must_delete_by_anchor"; return res;
      }
      if (ex && req.expected_rev > 0 && ex->rev != req.expected_rev) {
        res.http_status = 409; res.code = "rev_mismatch";
        res.rev = ex->rev; res.current_template_id = ex->rec.template_id; return res;
      }
      uint64_t next_rev = ex ? (ex->rev + 1) : 1;
      if (ex) {
        // 原子清理全部占格（含跨 Chunk 占用引用）
        std::vector<std::pair<uint64_t, uint16_t>> old_cells;
        if (!collectFootprint(req.cx, req.cz, req.floor_idx, req.gx, req.gz,
                              ex->span_x, ex->span_z, ex->span_y, old_cells)) {
          res.http_status = 403; res.code = "chunk_not_approved_or_oob"; return res;
        }
        res.has_deleted_anchor = true; res.deleted_anchor_ck = ck; res.deleted_anchor_ls = ls;
        for (const auto& [tck, tls] : old_cells) {
          auto cit = chunks_.find(MapKey(req.map_id, tck));
          if (cit != chunks_.end()) {
            cit->second.erase(tls);
            if (cit->second.empty()) chunks_.erase(cit);
          }
        }
      }
      if (isProcedural(req.cx, req.cz, ls)) {
        StoredSlot tomb;
        tomb.rec = {ls, 0U, 0U, 100U, kSlotFlagTombstone, static_cast<uint16_t>(next_rev & 0xFFFFU)};
        tomb.owner_uid = req.actor_uid; tomb.rev = next_rev; tomb.updated_tick = req.tick;
        tomb.anchor_chunk_key = ck; tomb.anchor_local_slot = ls;
        chunks_[MapKey(req.map_id, ck)][ls] = tomb;
        res.written.emplace_back(ck, tomb);
      }
      res.rev = next_rev;
    } else if (req.op == SlotMutateOp::Move) {
      if (!checkOwner(req.cx, req.cz)) { res.http_status = 403; res.code = "chunk_not_approved"; return res; }
      auto* ex = findSlot(ck, ls);
      if (!ex || (ex->rec.flags_u8 & kSlotFlagTombstone) || (ex->rec.flags_u8 & kSlotFlagOccupyRef)) {
        res.http_status = 404; res.code = "slot_not_found"; return res;
      }
      if (req.expected_rev > 0 && ex->rev != req.expected_rev) {
        res.http_status = 409; res.code = "rev_mismatch";
        res.rev = ex->rev; res.current_template_id = ex->rec.template_id; return res;
      }
      const StoredSlot saved = *ex;
      std::vector<std::pair<uint64_t, uint16_t>> old_cells, new_cells;
      if (!collectFootprint(req.cx, req.cz, req.floor_idx, req.gx, req.gz,
                            saved.span_x, saved.span_z, saved.span_y, old_cells)) {
        res.http_status = 403; res.code = "chunk_not_approved_or_oob"; return res;
      }
      if (!collectFootprint(req.dst_cx, req.dst_cz, req.dst_floor_idx, req.dst_gx, req.dst_gz,
                            saved.span_x, saved.span_z, saved.span_y, new_cells)) {
        res.http_status = 403; res.code = "dst_chunk_not_approved_or_oob"; return res;
      }
      // 校验目标全部格子均空闲（排除自身原占格）
      for (const auto& [tck, tls] : new_cells) {
        bool is_self = std::any_of(old_cells.begin(), old_cells.end(),
                                   [&](const auto& c) { return c.first == tck && c.second == tls; });
        if (is_self) continue;
        auto* occ = findSlot(tck, tls);
        if (occ && !(occ->rec.flags_u8 & kSlotFlagTombstone)) {
          res.http_status = 409; res.code = "slot_occupied";
          res.rev = occ->rev; res.current_template_id = occ->rec.template_id; return res;
        }
      }
      // 原子删旧 + 写新
      res.has_deleted_anchor = true; res.deleted_anchor_ck = ck; res.deleted_anchor_ls = ls;
      for (const auto& [tck, tls] : old_cells) {
        auto cit = chunks_.find(MapKey(req.map_id, tck));
        if (cit != chunks_.end()) {
          cit->second.erase(tls);
          if (cit->second.empty()) chunks_.erase(cit);
        }
      }
      if (isProcedural(req.cx, req.cz, ls)) {
        StoredSlot tomb;
        tomb.rec = {ls, 0U, 0U, 100U, kSlotFlagTombstone, static_cast<uint16_t>((saved.rev + 1) & 0xFFFFU)};
        tomb.owner_uid = req.actor_uid; tomb.rev = saved.rev + 1; tomb.updated_tick = req.tick;
        tomb.anchor_chunk_key = ck; tomb.anchor_local_slot = ls;
        chunks_[MapKey(req.map_id, ck)][ls] = tomb;
        res.written.emplace_back(ck, tomb);
      }
      const uint64_t new_ck = new_cells[0].first;
      const uint16_t new_ls = new_cells[0].second;
      const uint64_t new_rev = saved.rev + 1;
      for (size_t i = 0; i < new_cells.size(); ++i) {
        StoredSlot st = saved;
        st.rec.local_slot = new_cells[i].second;
        st.rec.template_id = (i == 0) ? saved.rec.template_id : 0U;
        st.rec.flags_u8 = static_cast<uint8_t>((saved.rec.flags_u8 & ~(kSlotFlagAnchor | kSlotFlagOccupyRef)) |
                                               (i == 0 ? kSlotFlagAnchor : kSlotFlagOccupyRef));
        st.rec.rev_u16 = (i == 0) ? static_cast<uint16_t>(new_rev & 0xFFFFU) : new_ls;
        st.anchor_chunk_key = new_ck; st.anchor_local_slot = new_ls;
        st.rev = new_rev; st.updated_tick = req.tick;
        chunks_[MapKey(req.map_id, new_cells[i].first)][new_cells[i].second] = st;
        res.written.emplace_back(new_cells[i].first, st);
      }
      res.chunk_key = new_ck; res.local_slot = new_ls; res.rev = new_rev;
    }

    if (!req.op_id.empty()) op_dedup_[std::to_string(req.map_id) + ":" + std::to_string(req.actor_uid) + ":" + req.op_id] = res.rev;
    res.http_status = 200; res.code = "ok";
    return res;
  }

  // 返回仅差异槽位（未改过的块返回空，零存储）
  std::vector<SlotRecord> GetChunkDiffSlots(uint32_t map_id, uint64_t chunk_key) const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<SlotRecord> out;
    auto cit = chunks_.find(MapKey(map_id, chunk_key));
    if (cit == chunks_.end()) return out;
    out.reserve(cit->second.size());
    for (const auto& kv : cit->second) out.push_back(kv.second.rec);
    std::sort(out.begin(), out.end(), [](const SlotRecord& a, const SlotRecord& b) {
      return a.local_slot < b.local_slot;
    });
    return out;
  }

  // 合并程序生成底图 + 差异/墓碑，输出最终一位置一模型视图
  std::vector<SlotRecord> BuildMergedChunkSlots(uint32_t map_id, uint8_t face_id, int32_t cx, int32_t cz,
                                                SeedMode mode = SeedMode::Fixed, uint64_t time_epoch = 0) const {
    uint64_t ck = 0;
    if (!MakeMapChunkKey(face_id, cx, 0, cz, ck)) return {};
    auto base = GenerateProceduralSlots(seed_, map_id, face_id, cx, 0, cz, mode, time_epoch);
    std::unordered_map<uint16_t, SlotRecord> m;
    for (const auto& r : base) m[r.local_slot] = r;
    {
      std::lock_guard<std::mutex> lk(mu_);
      if (auto cit = chunks_.find(MapKey(map_id, ck)); cit != chunks_.end()) {
        for (const auto& [ls, st] : cit->second) {
          if (st.rec.flags_u8 & kSlotFlagTombstone) m.erase(ls);
          else m[ls] = st.rec;
        }
      }
    }
    std::vector<SlotRecord> out;
    out.reserve(m.size());
    for (auto& kv : m) out.push_back(kv.second);
    std::sort(out.begin(), out.end(), [](const SlotRecord& a, const SlotRecord& b) {
      return a.local_slot < b.local_slot;
    });
    return out;
  }

  // 审查修：启动/回滚时以 DB 为准全量装载（批准/槽位/去重/额度），防重启失忆
  void Restore(std::vector<ChunkApprovalRect> approvals,
               std::vector<std::tuple<uint32_t, uint64_t, StoredSlot>> slots,
               std::unordered_map<std::string, uint64_t> dedup) {
    std::lock_guard<std::mutex> lk(mu_);
    approvals_ = std::move(approvals);
    chunks_.clear(); used_quota_.clear(); op_dedup_ = std::move(dedup);
    for (const auto& r : approvals_)
      used_quota_[r.owner_uid] += static_cast<int32_t>(r.width) * static_cast<int32_t>(r.depth);
    for (auto& [mid, ck, st] : slots) chunks_[MapKey(mid, ck)][st.rec.local_slot] = st;
  }

 private:
  static std::string MapKey(uint32_t map_id, uint64_t ck) {
    return std::to_string(map_id) + ":" + std::to_string(ck);
  }
  bool IsApprovedLocked(uint32_t map_id, uint8_t face_id, int32_t cx, int32_t cz, int64_t* owner_out) const {
    for (const auto& r : approvals_) {
      if (r.map_id == map_id && r.face_id == face_id &&
          cx >= r.cx0 && cx < r.cx0 + r.width && cz >= r.cz0 && cz < r.cz0 + r.depth) {
        if (owner_out) *owner_out = r.owner_uid;
        return true;
      }
    }
    return false;
  }

  uint64_t seed_;
  mutable std::mutex mu_;
  std::vector<ChunkApprovalRect> approvals_;
  std::unordered_map<int64_t, int32_t> used_quota_;
  std::unordered_map<std::string, std::unordered_map<uint16_t, StoredSlot>> chunks_;
  std::unordered_map<std::string, uint64_t> op_dedup_;
};

}  // namespace xyzt::core
