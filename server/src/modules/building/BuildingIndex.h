// modules/building/BuildingIndex.h — 建筑内存空间索引（HOME/OVERLAP 登记、16/64 Chunk 与 256 栋硬顶）
//
// 口径（Batch 3A 定版）：
//   - 建筑主表只存 buildings（DbRole::Meta），Chunk 登记与世界 AABB 在内存 BuildingIndex 现算不落库；
//   - 跨 Chunk 建筑不切碎本体：基点所在 Chunk 为 HOME，其余覆盖 Chunk 挂 OVERLAP 引用防裁剪；
//   - 硬顶：普通建筑 <= 16 个 2D Chunk 柱、地标（group_id > 0）<= 64 个 2D Chunk 柱、单建筑 <= 256 构件、单 Chunk <= 256 栋。
#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/ChunkKey.h"
#include "core/CollisionV1.h"
#include "core/CubeTree.h"

namespace xyzt {
namespace building {

constexpr int32_t kMaxNormalChunks2D = 16;
constexpr int32_t kMaxLandmarkChunks2D = 64;
constexpr size_t kMaxBuildingsPerChunk = 256;

struct BuildingEntry {
    int64_t id = 0;
    int32_t map_id = 0;
    uint16_t face_id = 0;       // 0..3，防跨面 overlap 串面
    int64_t owner_uid = 0;
    int64_t group_id = 0;       // > 0 表示地标分段（64 Chunk 上限），0 表示普通建筑（16 Chunk 上限）
    int32_t template_id = 0;    // 0 = 自定义 parts_blob，> 0 = 复用 model_templates
    core::TransformMm tf;
    int64_t rev = 1;
    core::AabbMm world_aabb;
    core::CubeTree tree;
    uint64_t home_chunk = 0;
    std::vector<uint64_t> covered_chunks;  // 升序去重 ChunkKey
    std::string model_code;
    int32_t region_id = 0;
};

struct ChunkBuildingRef {
    int64_t building_id = 0;
    bool is_home = false;  // true = HOME，false = OVERLAP 引用
};

struct MapChunkId {
    int32_t map_id = 0;
    uint64_t chunk_key = 0;
    bool operator==(const MapChunkId& o) const noexcept {
        return map_id == o.map_id && chunk_key == o.chunk_key;
    }
};

struct MapChunkIdHash {
    size_t operator()(const MapChunkId& k) const noexcept {
        return std::hash<uint64_t>{}(k.chunk_key ^ (static_cast<uint64_t>(static_cast<uint32_t>(k.map_id)) * 0x9E3779B97F4A7C15ULL));
    }
};

// 计算世界 AABB 覆盖的全部 3D ChunkKey（升序去重）及 2D (cx, cz) 柱面覆盖数
inline bool ComputeFootprintChunks(const core::AabbMm& box,
                                   int32_t& out_2d_cols,
                                   std::vector<uint64_t>& out_chunks,
                                   uint16_t face_id = 0) {
    out_chunks.clear();
    out_2d_cols = 0;
    const int64_t cx0 = core::detail::FloorDiv64000(box.min_x);
    const int64_t cx1 = core::detail::FloorDiv64000(box.max_x);
    const int64_t cy0 = core::detail::FloorDiv64000(box.min_y);
    const int64_t cy1 = core::detail::FloorDiv64000(box.max_y);
    const int64_t cz0 = core::detail::FloorDiv64000(box.min_z);
    const int64_t cz1 = core::detail::FloorDiv64000(box.max_z);

    if (cx0 < core::kMinChunkCoord || cx1 > core::kMaxChunkCoord ||
        cy0 < core::kMinChunkCoord || cy1 > core::kMaxChunkCoord ||
        cz0 < core::kMinChunkCoord || cz1 > core::kMaxChunkCoord) {
        return false;
    }
    const int64_t nx = cx1 - cx0 + 1;
    const int64_t ny = cy1 - cy0 + 1;
    const int64_t nz = cz1 - cz0 + 1;
    if (nx <= 0 || ny <= 0 || nz <= 0 || nx * nz > 1024 || ny > 64) {
        out_2d_cols = static_cast<int32_t>(std::min<int64_t>(nx * nz, 1000000));
        return false;
    }
    out_2d_cols = static_cast<int32_t>(nx * nz);
    out_chunks.reserve(static_cast<size_t>(nx * ny * nz));
    for (int64_t x = cx0; x <= cx1; ++x) {
        for (int64_t y = cy0; y <= cy1; ++y) {
            for (int64_t z = cz0; z <= cz1; ++z) {
                uint64_t ck = 0;
                if (!core::MakeChunkKey(0, face_id, static_cast<int32_t>(x),
                                        static_cast<int32_t>(y), static_cast<int32_t>(z), ck)) {
                    return false;
                }
                out_chunks.push_back(ck);
            }
        }
    }
    std::sort(out_chunks.begin(), out_chunks.end());
    out_chunks.erase(std::unique(out_chunks.begin(), out_chunks.end()), out_chunks.end());
    return true;
}

class BuildingIndex {
public:
    // 校验 16/64 Chunk 上限与单 Chunk 256 栋上限并原子登记（HOME + OVERLAP）
    bool Upsert(BuildingEntry entry, std::string& err) {
        if (entry.tree.nodes.empty()) { err = "empty_cube_tree"; return false; }
        entry.world_aabb = core::ComputeTreeWorldAabb(entry.tf, entry.tree);

        int32_t cols2d = 0;
        if (!ComputeFootprintChunks(entry.world_aabb, cols2d, entry.covered_chunks, entry.face_id)) {
            err = "building_footprint_out_of_bounds";
            return false;
        }
        const int32_t limit2d = (entry.group_id > 0) ? kMaxLandmarkChunks2D : kMaxNormalChunks2D;
        if (cols2d > limit2d) {
            err = (entry.group_id > 0) ? "landmark_chunk_limit_exceeded" : "building_chunk_limit_exceeded";
            return false;
        }

        uint64_t homeCk = 0, dummyLocal = 0;
        if (!core::WorldMmToChunkAndLocal(0, entry.face_id, entry.tf.anchor_x_mm, entry.tf.anchor_y_mm,
                                          entry.tf.anchor_z_mm, homeCk, dummyLocal)) {
            err = "anchor_out_of_bounds";
            return false;
        }
        entry.home_chunk = homeCk;
        if (!std::binary_search(entry.covered_chunks.begin(), entry.covered_chunks.end(), homeCk)) {
            entry.covered_chunks.push_back(homeCk);
            std::sort(entry.covered_chunks.begin(), entry.covered_chunks.end());
        }

        std::lock_guard<std::mutex> lk(mu_);
        // 预先检查所有目标 Chunk 是否超出 256 栋上限（若已存在则先排除自身计数）
        for (uint64_t ck : entry.covered_chunks) {
            auto it = chunkRefs_.find({entry.map_id, ck});
            if (it == chunkRefs_.end()) continue;
            bool already = std::any_of(it->second.begin(), it->second.end(),
                                       [&](const ChunkBuildingRef& r) { return r.building_id == entry.id; });
            if (!already && it->second.size() >= kMaxBuildingsPerChunk) {
                err = "chunk_building_limit_exceeded";
                return false;
            }
        }

        // 若更新已有建筑，先清理旧 Chunk 引用
        auto oldIt = entries_.find(entry.id);
        if (oldIt != entries_.end()) RemoveChunkRefsLocked(oldIt->second);

        for (uint64_t ck : entry.covered_chunks) {
            auto& vec = chunkRefs_[{entry.map_id, ck}];
            vec.push_back({entry.id, ck == entry.home_chunk});
            std::sort(vec.begin(), vec.end(),
                      [](const ChunkBuildingRef& a, const ChunkBuildingRef& b) {
                          return a.building_id < b.building_id;
                      });
        }
        entries_[entry.id] = std::move(entry);
        return true;
    }

    bool Remove(int64_t buildingId) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = entries_.find(buildingId);
        if (it == entries_.end()) return false;
        RemoveChunkRefsLocked(it->second);
        entries_.erase(it);
        return true;
    }

    std::vector<std::pair<BuildingEntry, bool>> QueryChunk(int32_t mapId, uint64_t chunkKey) const {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<std::pair<BuildingEntry, bool>> out;
        auto it = chunkRefs_.find({mapId, chunkKey});
        if (it == chunkRefs_.end()) return out;
        out.reserve(it->second.size());
        for (const auto& ref : it->second) {
            auto eit = entries_.find(ref.building_id);
            if (eit != entries_.end()) out.emplace_back(eit->second, ref.is_home);
        }
        return out;
    }

    // 一次拉全部（地图页/整图加载）：按 id 升序，上限截断并标明；不带 CubeTree 省拷贝
    std::vector<BuildingEntry> QueryAll(int32_t mapId, size_t limit, bool& truncated) const {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<int64_t> ids;
        for (auto& kv : entries_) if (kv.second.map_id == mapId) ids.push_back(kv.first);
        std::sort(ids.begin(), ids.end());
        truncated = ids.size() > limit;
        if (truncated) ids.resize(limit);
        std::vector<BuildingEntry> out;
        out.reserve(ids.size());
        for (int64_t id : ids) {
            const auto& s = entries_.at(id);  // 跳过 tree 免深拷贝
            out.push_back({s.id, s.map_id, s.face_id, s.owner_uid, s.group_id, s.template_id,
                           s.tf, s.rev, s.world_aabb, {}, s.home_chunk, s.covered_chunks, s.model_code});
        }
        return out;
    }


    // 视口/空间分块范围分页查询（按 id 升序，供大世界按视口增量拉取）
    std::vector<BuildingEntry> QueryViewport(int32_t mapId, int64_t minXMm, int64_t maxXMm,
                                             int64_t minZMm, int64_t maxZMm,
                                             size_t offset, size_t limit,
                                             size_t& total, bool& truncated) const {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<int64_t> ids;
        for (const auto& kv : entries_) {
            const auto& b = kv.second;
            if (b.map_id != mapId) continue;
            if (b.world_aabb.max_x < minXMm || b.world_aabb.min_x > maxXMm) continue;
            if (b.world_aabb.max_z < minZMm || b.world_aabb.min_z > maxZMm) continue;
            ids.push_back(kv.first);
        }
        std::sort(ids.begin(), ids.end());
        total = ids.size();
        std::vector<BuildingEntry> out;
        if (offset >= ids.size() || limit == 0) { truncated = false; return out; }
        size_t end = std::min(ids.size(), offset + limit);
        truncated = end < ids.size();
        out.reserve(end - offset);
        for (size_t i = offset; i < end; ++i) {
            const auto& s = entries_.at(ids[i]);
            out.push_back({s.id, s.map_id, s.face_id, s.owner_uid, s.group_id, s.template_id,
                           s.tf, s.rev, s.world_aabb, {}, s.home_chunk, s.covered_chunks, s.model_code});
        }
        return out;
    }

    // 确定性动态体碰撞/扫掠查询：按覆盖 Chunk 收集去重并按 building_id 升序逐栋检测，返回最早命中
    core::ContactResult SweepDynamicBox(uint64_t tick, int32_t mapId,
                                        uint64_t dynId, uint8_t dynLayer, uint32_t dynMask,
                                        const core::Vec3Mm& start, const core::Vec3Mm& end,
                                        const core::Vec3Mm& dynHalf,
                                        uint16_t faceId = 0) const {
        core::ContactResult best;
        best.tick = tick;
        best.entity_a = dynId;

        const core::AabbMm swept{
            std::min(start.x, end.x) - dynHalf.x - core::kAabbSafetyPadMm,
            std::min(start.y, end.y) - dynHalf.y - core::kAabbSafetyPadMm,
            std::min(start.z, end.z) - dynHalf.z - core::kAabbSafetyPadMm,
            std::max(start.x, end.x) + dynHalf.x + core::kAabbSafetyPadMm,
            std::max(start.y, end.y) + dynHalf.y + core::kAabbSafetyPadMm,
            std::max(start.z, end.z) + dynHalf.z + core::kAabbSafetyPadMm,
        };
        int32_t cols2d = 0;
        std::vector<uint64_t> chunks;
        if (!ComputeFootprintChunks(swept, cols2d, chunks, faceId)) return best;

        std::lock_guard<std::mutex> lk(mu_);
        std::vector<int64_t> candIds;
        for (uint64_t ck : chunks) {
            auto it = chunkRefs_.find({mapId, ck});
            if (it == chunkRefs_.end()) continue;
            for (const auto& ref : it->second) candIds.push_back(ref.building_id);
        }
        std::sort(candIds.begin(), candIds.end());
        candIds.erase(std::unique(candIds.begin(), candIds.end()), candIds.end());

        for (int64_t bid : candIds) {
            auto it = entries_.find(bid);
            if (it == entries_.end()) continue;
            if (!swept.Overlaps(it->second.world_aabb)) continue;
            auto r = core::SweepDynamicBoxAgainstTree(
                tick, dynId, dynLayer, dynMask, start, end, dynHalf,
                static_cast<uint64_t>(bid), it->second.tf, it->second.tree);
            if (r.hit && (!best.hit || r.toi_q30 < best.toi_q30 ||
                          (r.toi_q30 == best.toi_q30 && r.entity_b < best.entity_b))) {
                best = r;
            }
        }
        return best;
    }

    size_t Size() const {
        std::lock_guard<std::mutex> lk(mu_);
        return entries_.size();
    }

private:
    void RemoveChunkRefsLocked(const BuildingEntry& e) {
        for (uint64_t ck : e.covered_chunks) {
            auto cit = chunkRefs_.find({e.map_id, ck});
            if (cit == chunkRefs_.end()) continue;
            auto& vec = cit->second;
            vec.erase(std::remove_if(vec.begin(), vec.end(),
                                     [&](const ChunkBuildingRef& r) { return r.building_id == e.id; }),
                      vec.end());
            if (vec.empty()) chunkRefs_.erase(cit);
        }
    }

    mutable std::mutex mu_;
    std::unordered_map<int64_t, BuildingEntry> entries_;
    std::unordered_map<MapChunkId, std::vector<ChunkBuildingRef>, MapChunkIdHash> chunkRefs_;
};

}  // namespace building
}  // namespace xyzt
