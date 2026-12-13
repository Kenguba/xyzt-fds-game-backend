// core/ChunkComm.h — 块内外通信与 4 相位 Tick 路由器（Batch 3B）
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <vector>

#include "core/ChunkKey.h"
#include "core/MapDiffV2.h"

namespace xyzt::core {

constexpr uint8_t kEnvFlagRedirected = 0x01U;
constexpr uint64_t kDedupWindowTicks = 64ULL, kPendingTtlTicks = 60ULL;  // 3s @ 20Hz
constexpr size_t kPendingMaxPerChunk = 256U;

enum class ChunkLoadState : uint8_t { Unloaded = 0, Loading = 1, CollisionReady = 2, Active = 3 };
enum class CommStatus : uint8_t {
  Ok = 0, DuplicateIgnored = 1, Redirected = 2, ClampedUnloaded = 3,
  RetryableChunkLoading = 4, InvalidArgs = 5
};

inline const char* CommStatusName(CommStatus s) noexcept {
  static constexpr const char* kN[] = {"OK", "DUPLICATE_IGNORED", "REDIRECTED",
                                       "CLAMPED_UNLOADED", "RETRYABLE_CHUNK_LOADING", "INVALID_ARGS"};
  return kN[static_cast<uint8_t>(s) <= 5 ? static_cast<uint8_t>(s) : 5];
}

struct ChunkEventEnvelope {
  uint32_t map_id = 1, entity_rev = 0;
  uint8_t face_id = 0, flags = 0;
  uint16_t reserved = 0;
  uint64_t op_id = 0, event_id = 0, entity_id = 0, target_chunk_key = 0, created_tick = 0;
  int64_t payload_i64 = 0;
};

struct EntityMotionState {
  uint64_t entity_id = 0, home_chunk_key = 0;
  uint32_t map_id = 1, entity_rev = 1;
  uint8_t face_id = 0;
  int64_t x_mm = 0, y_mm = 0, z_mm = 0, settled_sum = 0;
};

struct MoveResult {
  CommStatus status = CommStatus::Ok;
  uint64_t home_chunk_key = 0;
  uint32_t entity_rev = 0;
  int64_t x_mm = 0, y_mm = 0, z_mm = 0;
};

struct ChunkCommStats {
  uint64_t last_tick = 0, settled_count = 0, dedup_dropped = 0, redirected_count = 0;
  uint64_t clamped_count = 0, retryable_overflow = 0, retryable_expired = 0;
  size_t pending_count = 0;
};

class ChunkCommRouter {
 public:
  void SetChunkState(uint64_t k, ChunkLoadState s) { states_[k] = s; }
  ChunkLoadState GetChunkState(uint64_t k) const noexcept {
    auto it = states_.find(k);
    return it == states_.end() ? ChunkLoadState::Unloaded : it->second;
  }
  bool IsCollisionReady(uint64_t k) const noexcept {
    return static_cast<uint8_t>(GetChunkState(k)) >= static_cast<uint8_t>(ChunkLoadState::CollisionReady);
  }
  const EntityMotionState* GetEntity(uint64_t eid) const noexcept {
    auto it = entities_.find(eid);
    return it == entities_.end() ? nullptr : &it->second;
  }

  bool RegisterEntity(uint64_t eid, uint32_t mid, uint8_t fid, int64_t x, int64_t y, int64_t z) {
    uint64_t key = 0, lm = 0;
    if (!IsValidFaceId(fid) || !WorldMmToChunkAndLocal(0U, fid, x, y, z, key, lm)) return false;
    entities_[eid] = {eid, key, mid, 1U, fid, x, y, z, 0};
    states_.try_emplace(key, ChunkLoadState::CollisionReady);
    return true;
  }

  MoveResult MoveEntity(uint64_t eid, int64_t nx, int64_t ny, int64_t nz) {
    auto it = entities_.find(eid);
    if (it == entities_.end()) return {CommStatus::InvalidArgs, 0, 0, 0, 0, 0};
    auto& st = it->second;
    uint64_t dst = 0, lm = 0;
    if (!WorldMmToChunkAndLocal(0U, st.face_id, nx, ny, nz, dst, lm))
      return {CommStatus::InvalidArgs, st.home_chunk_key, st.entity_rev, st.x_mm, st.y_mm, st.z_mm};
    CommStatus cs = CommStatus::Ok;
    if (dst != st.home_chunk_key && !IsCollisionReady(dst)) {
      const auto cur = UnpackChunkKey(st.home_chunk_key);
      auto cl = [](int64_t v, int32_t c) {
        const int64_t lo = static_cast<int64_t>(c) * kChunkSizeMm;
        return std::clamp(v, lo, lo + kChunkSizeMm - 1);
      };
      st.x_mm = cl(nx, cur.cx); st.y_mm = cl(ny, cur.cy); st.z_mm = cl(nz, cur.cz);
      ++stats_.clamped_count; cs = CommStatus::ClampedUnloaded;
    } else {
      st.x_mm = nx; st.y_mm = ny; st.z_mm = nz;
      if (dst != st.home_chunk_key) { st.home_chunk_key = dst; ++st.entity_rev; }
    }
    return {cs, st.home_chunk_key, st.entity_rev, st.x_mm, st.y_mm, st.z_mm};
  }

  CommStatus SubmitEnvelope(ChunkEventEnvelope env, uint64_t t) {
    if (env.created_tick == 0) env.created_tick = t;
    if (IsDedup(env.op_id, env.event_id, t)) { ++stats_.dedup_dropped; return CommStatus::DuplicateIgnored; }
    const auto* ent = GetEntity(env.entity_id);
    uint64_t eff = (ent && env.target_chunk_key != ent->home_chunk_key && !(env.flags & kEnvFlagRedirected))
                       ? ent->home_chunk_key : env.target_chunk_key;
    if (!IsCollisionReady(eff)) {
      auto& q = pending_[eff];
      if (q.size() >= kPendingMaxPerChunk) { ++stats_.retryable_overflow; return CommStatus::RetryableChunkLoading; }
      q.push_back(env); UpdatePending(); return CommStatus::RetryableChunkLoading;
    }
    inbox_.push_back(env); return CommStatus::Ok;
  }

  void StepTick(uint64_t t) {
    for (auto& s : ring_) {
      size_t w = 0;
      for (const auto& x : s) {
        if (t >= x.second + kDedupWindowTicks) {
          if (auto it = dedup_.find(x.first); it != dedup_.end() && it->second == x.second) dedup_.erase(it);
        } else s[w++] = x;
      }
      s.resize(w);
    }
    for (auto it = pending_.begin(); it != pending_.end(); ) {
      auto& q = it->second;
      while (!q.empty() && t >= q.front().created_tick && (t - q.front().created_tick) >= kPendingTtlTicks) {
        q.pop_front(); ++stats_.retryable_expired;
      }
      it = q.empty() ? pending_.erase(it) : std::next(it);
    }
    for (auto it = pending_.begin(); it != pending_.end(); ) {
      if (IsCollisionReady(it->first)) {
        for (auto& e : it->second) inbox_.push_back(e);
        it = pending_.erase(it);
      } else ++it;
    }
    std::vector<ChunkEventEnvelope> batch; batch.swap(inbox_);
    for (auto& e : batch) {
      if (IsDedup(e.op_id, e.event_id, t)) { ++stats_.dedup_dropped; continue; }
      auto it = entities_.find(e.entity_id);
      if (it == entities_.end()) continue;
      auto& st = it->second;
      if (e.target_chunk_key != st.home_chunk_key) {
        if (e.flags & kEnvFlagRedirected) continue;
        e.target_chunk_key = st.home_chunk_key; e.flags |= kEnvFlagRedirected; ++stats_.redirected_count;
      }
      if (!IsCollisionReady(st.home_chunk_key)) {
        auto& q = pending_[st.home_chunk_key];
        if (q.size() < kPendingMaxPerChunk) q.push_back(e); else ++stats_.retryable_overflow;
        continue;
      }
      dedup_[{e.op_id, e.event_id}] = t;
      ring_[t % kDedupWindowTicks].push_back({{e.op_id, e.event_id}, t});
      st.settled_sum += e.payload_i64; ++stats_.settled_count;
    }
    stats_.last_tick = t; UpdatePending();
  }

  ChunkCommStats Stats() const noexcept { return stats_; }

 private:
  struct DKey { uint64_t op, ev; bool operator==(const DKey& o) const noexcept { return op == o.op && ev == o.ev; } };
  struct DHash { size_t operator()(const DKey& k) const noexcept { return static_cast<size_t>(k.op ^ (k.ev * 0x9E3779B97F4A7C15ULL)); } };
  bool IsDedup(uint64_t op, uint64_t ev, uint64_t t) const noexcept {
    auto it = dedup_.find({op, ev}); return it != dedup_.end() && t < it->second + kDedupWindowTicks;
  }
  void UpdatePending() noexcept {
    size_t n = 0; for (const auto& kv : pending_) n += kv.second.size(); stats_.pending_count = n;
  }

  std::unordered_map<uint64_t, ChunkLoadState> states_;
  std::unordered_map<uint64_t, EntityMotionState> entities_;
  std::unordered_map<uint64_t, std::deque<ChunkEventEnvelope>> pending_;
  std::vector<ChunkEventEnvelope> inbox_;
  std::unordered_map<DKey, uint64_t, DHash> dedup_;
  std::array<std::vector<std::pair<DKey, uint64_t>>, kDedupWindowTicks> ring_;
  ChunkCommStats stats_;
};

}  // namespace xyzt::core
