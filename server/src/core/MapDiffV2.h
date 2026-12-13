// core/MapDiffV2.h — 512m Parcel / 4 面地图 / DiffBlob v2 (DIF2) + 70% 自动物化（Batch 3B）
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/ChunkBlob.h"
#include "core/ChunkKey.h"
#include "core/ChunkStore.h"
#include "core/Crc32c.h"
#include "core/Philox4x32.h"

namespace xyzt::core {

constexpr int32_t kParcelChunksPerSide = 8;
constexpr int64_t kParcelSizeMm = kChunkSizeMm * kParcelChunksPerSide;
constexpr uint8_t kMapFaceCount = 4U, kDiffBlobVersion2 = 2U;
constexpr uint32_t kDiffBlobHeaderSize = 20U, kDiffOpRecordSize = 24U;
constexpr uint32_t kMaterializeThresholdPct = 70U, kDefaultProceduralBaseCount = 16U;

enum class DiffOpType : uint8_t { Put = 1, Delete = 2 };

struct DiffOp {
  uint8_t op_type = 1, scale_state = 0;
  uint16_t yaw_u16 = 0;
  uint32_t template_id = 0;
  uint64_t morton48 = 0, delta_t = 0;
};

struct ParcelInfo {
  uint32_t map_id = 0, biome_id = 0, seed_lo = 0;
  uint8_t face_id = 0;
  int32_t px = 0, pz = 0, chunk_x_min = 0, chunk_z_min = 0;
};

inline bool IsValidFaceId(uint8_t f) noexcept { return f < kMapFaceCount; }
inline bool MakeMapChunkKey(uint8_t f, int32_t cx, int32_t cy, int32_t cz, uint64_t& k) noexcept {
  return IsValidFaceId(f) && MakeChunkKey(0U, f, cx, cy, cz, k);
}
inline ParcelInfo BuildParcelInfo(uint64_t seed, uint32_t mid, uint8_t fid, int32_t px, int32_t pz) noexcept {
  auto h = ChunkSeedHash(seed, mid, fid, px, 0, pz, 0x50415243U);
  return {mid, h[0] % 16U, h[1], fid, px, pz, px * kParcelChunksPerSide, pz * kParcelChunksPerSide};
}

inline std::vector<ChunkObjectRecord> GenerateProceduralChunk(
    uint64_t seed, uint32_t mid, uint8_t fid, int32_t cx, int32_t cy, int32_t cz,
    uint32_t n = kDefaultProceduralBaseCount) {
  std::vector<ChunkObjectRecord> out;
  out.reserve(n);
  for (uint32_t i = 0; i < n; ++i) {
    auto h = ChunkSeedHash(seed, mid, fid, cx, cy, cz, i + 1U);
    out.push_back({EncodeMorton48(static_cast<uint16_t>(h[0] % kChunkSizeMm),
                                  static_cast<uint16_t>(h[1] % kChunkSizeMm),
                                  static_cast<uint16_t>(h[2] % kChunkSizeMm)),
                   1U + (h[3] % 64U), static_cast<uint16_t>(h[3] >> 16U),
                   static_cast<uint8_t>(h[0] >> 24U), 0ULL});
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.morton48 < b.morton48; });
  out.erase(std::unique(out.begin(), out.end(),
                        [](const auto& a, const auto& b) { return a.morton48 == b.morton48; }), out.end());
  return out;
}

inline bool IsDiffBlobV2(const uint8_t* d, size_t n) noexcept {
  return d && n >= kDiffBlobHeaderSize && std::memcmp(d, "DIF2", 4) == 0;
}
template <class T> inline void PutLe(uint8_t* p, T v) noexcept { std::memcpy(p, &v, sizeof(T)); }
template <class T> inline T GetLe(const uint8_t* p) noexcept { T v; std::memcpy(&v, p, sizeof(T)); return v; }
inline uint32_t DiffBlobCrc(const uint8_t* d, size_t n) noexcept {
  uint32_t c = Crc32c(d, 16U);
  return n > kDiffBlobHeaderSize ? Crc32cUpdate(c, d + kDiffBlobHeaderSize, n - kDiffBlobHeaderSize) : c;
}

inline bool EncodeDiffBlobV2(uint32_t base_cnt, const std::vector<DiffOp>& ops, std::vector<uint8_t>& out) {
  out.assign(kDiffBlobHeaderSize + ops.size() * kDiffOpRecordSize, 0);
  std::memcpy(out.data(), "DIF2", 4); out[4] = kDiffBlobVersion2;
  PutLe<uint32_t>(out.data() + 8, base_cnt);
  PutLe<uint32_t>(out.data() + 12, static_cast<uint32_t>(ops.size()));
  for (size_t i = 0; i < ops.size(); ++i) {
    uint8_t* p = out.data() + kDiffBlobHeaderSize + i * kDiffOpRecordSize;
    p[0] = ops[i].op_type; p[1] = ops[i].scale_state;
    PutLe<uint16_t>(p + 2, ops[i].yaw_u16); PutLe<uint32_t>(p + 4, ops[i].template_id);
    PutLe<uint64_t>(p + 8, ops[i].morton48 & kMorton48Mask); PutLe<uint64_t>(p + 16, ops[i].delta_t);
  }
  PutLe<uint32_t>(out.data() + 16, DiffBlobCrc(out.data(), out.size()));
  return true;
}

inline bool DecodeDiffBlobV2(const uint8_t* d, size_t n, uint32_t& base_cnt,
                             std::vector<DiffOp>& ops, std::string* err = nullptr) {
  if (!IsDiffBlobV2(d, n) || d[4] != kDiffBlobVersion2) { if (err) *err = "bad DIF2"; return false; }
  base_cnt = GetLe<uint32_t>(d + 8);
  const uint32_t cnt = GetLe<uint32_t>(d + 12);
  if (n != kDiffBlobHeaderSize + static_cast<size_t>(cnt) * kDiffOpRecordSize ||
      DiffBlobCrc(d, n) != GetLe<uint32_t>(d + 16)) { if (err) *err = "DIF2 corrupt"; return false; }
  ops.clear(); ops.reserve(cnt);
  for (uint32_t i = 0; i < cnt; ++i) {
    const uint8_t* p = d + kDiffBlobHeaderSize + static_cast<size_t>(i) * kDiffOpRecordSize;
    ops.push_back({p[0], p[1], GetLe<uint16_t>(p + 2), GetLe<uint32_t>(p + 4),
                   GetLe<uint64_t>(p + 8) & kMorton48Mask, GetLe<uint64_t>(p + 16)});
  }
  return true;
}

inline bool ShouldMaterialize(size_t diff_cnt, uint32_t base_cnt) noexcept {
  return base_cnt == 0U ? (diff_cnt > 0U)
                        : (static_cast<uint64_t>(diff_cnt) * 100ULL >=
                           static_cast<uint64_t>(base_cnt) * kMaterializeThresholdPct);
}

inline std::vector<ChunkObjectRecord> ApplyDiffOps(
    const std::vector<ChunkObjectRecord>& base, const std::vector<DiffOp>& ops) {
  std::unordered_map<uint64_t, ChunkObjectRecord> m;
  m.reserve(base.size() + ops.size());
  for (const auto& r : base) m[r.morton48 & kMorton48Mask] = r;
  for (const auto& op : ops) {
    const uint64_t k = op.morton48 & kMorton48Mask;
    if (op.op_type == static_cast<uint8_t>(DiffOpType::Delete)) m.erase(k);
    else m[k] = {k, op.template_id, op.yaw_u16, op.scale_state, op.delta_t};
  }
  std::vector<ChunkObjectRecord> out; out.reserve(m.size());
  for (auto& kv : m) out.push_back(kv.second);
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.morton48 < b.morton48; });
  return out;
}

inline bool LoadChunkObjects(ChunkStore& store, uint64_t seed, uint32_t mid, uint8_t fid,
                             int32_t cx, int32_t cy, int32_t cz, std::vector<ChunkObjectRecord>& objs,
                             uint64_t& base_t, bool& mat, std::string* err = nullptr,
                             uint32_t base_cnt = kDefaultProceduralBaseCount) {
  uint64_t key = 0; std::vector<uint8_t> raw;
  if (!MakeMapChunkKey(fid, cx, cy, cz, key)) { if (err) *err = "invalid chunk"; return false; }
  if (!store.GetChunk(key, raw, &base_t, err)) {
    if (store.Contains(key)) return false;  // 已索引却读失败=损坏/IO，禁止伪装成程序化底图
    base_t = 0; mat = false; objs = GenerateProceduralChunk(seed, mid, fid, cx, cy, cz, base_cnt); return true;
  }
  if (!IsDiffBlobV2(raw.data(), raw.size())) {
    mat = true; return DecodeChunkBlobV1(raw.data(), raw.size(), objs, nullptr, err);
  }
  uint32_t sb = base_cnt; std::vector<DiffOp> ops;
  if (!DecodeDiffBlobV2(raw.data(), raw.size(), sb, ops, err)) return false;
  objs = ApplyDiffOps(GenerateProceduralChunk(seed, mid, fid, cx, cy, cz, sb), ops);
  mat = false; return true;
}

inline bool SaveChunkDiff(ChunkStore& store, uint64_t seed, uint32_t mid, uint8_t fid,
                          int32_t cx, int32_t cy, int32_t cz, uint64_t tick,
                          const std::vector<DiffOp>& new_ops, bool& mat,
                          std::string* err = nullptr, uint32_t base_cnt = kDefaultProceduralBaseCount) {
  uint64_t key = 0, prev_t = 0; std::vector<uint8_t> raw, blob;
  if (!MakeMapChunkKey(fid, cx, cy, cz, key)) { if (err) *err = "invalid chunk"; return false; }
  const bool exists = store.Contains(key);
  if (exists && !store.GetChunk(key, raw, &prev_t, err)) return false;  // 损坏禁止覆盖丢数据
  if (exists && !IsDiffBlobV2(raw.data(), raw.size())) {
    std::vector<ChunkObjectRecord> cur;
    if (!DecodeChunkBlobV1(raw.data(), raw.size(), cur, nullptr, err) ||
        !EncodeChunkBlobV1(ApplyDiffOps(cur, new_ops), blob, err)) return false;
    mat = true; return store.PutChunk(key, tick, blob.data(), blob.size(), false, err);
  }
  std::unordered_map<uint64_t, DiffOp> m; uint32_t eb = base_cnt;
  if (exists) {
    std::vector<DiffOp> prev;
    if (!DecodeDiffBlobV2(raw.data(), raw.size(), eb, prev, err)) return false;
    for (const auto& op : prev) m[op.morton48 & kMorton48Mask] = op;
  }
  for (const auto& op : new_ops) m[op.morton48 & kMorton48Mask] = op;
  std::vector<DiffOp> merged; merged.reserve(m.size());
  for (auto& kv : m) merged.push_back(kv.second);
  std::sort(merged.begin(), merged.end(), [](const auto& a, const auto& b) { return a.morton48 < b.morton48; });
  mat = ShouldMaterialize(merged.size(), eb);
  if (mat) {
    if (!EncodeChunkBlobV1(ApplyDiffOps(GenerateProceduralChunk(seed, mid, fid, cx, cy, cz, eb), merged), blob, err))
      return false;
  } else EncodeDiffBlobV2(eb, merged, blob);
  return store.PutChunk(key, tick, blob.data(), blob.size(), false, err);
}

}  // namespace xyzt::core
