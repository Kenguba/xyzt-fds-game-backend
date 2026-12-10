#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace xyzt {
namespace core {

// ChunkKey 64-bit layout (v1.1 ratified):
//   [63:60]  4 bit : layer_depth   (0 = top-level world, 1..15 = nested)
//   [59:48] 12 bit : parent_prefix (0 = top-level world, 1..4095 = parent-assigned prefix)
//   [47:0]  48 bit : chunk_morton48 (3D Morton of 16+16+16 bit unsigned-offset chunk coords)
// Note: map_id is NOT packed in ChunkKey; worlds are isolated by directory data/chunks/world_<map_id>/.

constexpr uint8_t kMaxLayerDepth = 15U;
constexpr uint16_t kMaxParentPrefix = 4095U;
constexpr int32_t kMinChunkCoord = -32768;
constexpr int32_t kMaxChunkCoord = 32767;
constexpr int32_t kChunkCoordBias = 32768;
constexpr int64_t kChunkSizeMm = 64000;  // 64m chunk in millimeters [0, 63999]
constexpr uint64_t kMorton48Mask = (1ULL << 48U) - 1ULL;

namespace detail {

// Spread lower 16 bits of v into every 3rd bit (bit i -> bit 3*i) within 48 bits.
inline uint64_t Part1By2_16(uint16_t v) noexcept {
    uint64_t x = static_cast<uint64_t>(v);
    x = (x | (x << 32U)) & 0x001F00000000FFFFULL;
    x = (x | (x << 16U)) & 0x001F0000FF0000FFULL;
    x = (x | (x << 8U)) & 0x100F00F00F00F00FULL;
    x = (x | (x << 4U)) & 0x10C30C30C30C30C3ULL;
    x = (x | (x << 2U)) & 0x1249249249249249ULL;
    return x;
}

// Compact every 3rd bit (bit 3*i -> bit i) from a 48-bit value into 16 bits.
inline uint16_t Compact1By2_16(uint64_t x) noexcept {
    x &= 0x1249249249249249ULL;
    x = (x ^ (x >> 2U)) & 0x10C30C30C30C30C3ULL;
    x = (x ^ (x >> 4U)) & 0x100F00F00F00F00FULL;
    x = (x ^ (x >> 8U)) & 0x001F0000FF0000FFULL;
    x = (x ^ (x >> 16U)) & 0x001F00000000FFFFULL;
    x = (x ^ (x >> 32U)) & 0x000000000000FFFFULL;
    return static_cast<uint16_t>(x);
}

inline int64_t FloorDiv64000(int64_t v) noexcept {
    int64_t q = v / kChunkSizeMm;
    int64_t r = v % kChunkSizeMm;
    if (r < 0) {
        --q;
    }
    return q;
}

}  // namespace detail

inline uint64_t EncodeMorton48(uint16_t x, uint16_t y, uint16_t z) noexcept {
    return detail::Part1By2_16(x) |
           (detail::Part1By2_16(y) << 1U) |
           (detail::Part1By2_16(z) << 2U);
}

inline void DecodeMorton48(uint64_t morton48, uint16_t& x, uint16_t& y, uint16_t& z) noexcept {
    morton48 &= kMorton48Mask;
    x = detail::Compact1By2_16(morton48);
    y = detail::Compact1By2_16(morton48 >> 1U);
    z = detail::Compact1By2_16(morton48 >> 2U);
}

struct ChunkKeyParts {
    uint8_t layer_depth = 0;
    uint16_t parent_prefix = 0;
    int32_t cx = 0;
    int32_t cy = 0;
    int32_t cz = 0;
};

inline bool MakeChunkKey(uint8_t layer_depth,
                         uint16_t parent_prefix,
                         int32_t cx,
                         int32_t cy,
                         int32_t cz,
                         uint64_t& out_key) noexcept {
    if (layer_depth > kMaxLayerDepth || parent_prefix > kMaxParentPrefix) {
        return false;
    }
    if (cx < kMinChunkCoord || cx > kMaxChunkCoord ||
        cy < kMinChunkCoord || cy > kMaxChunkCoord ||
        cz < kMinChunkCoord || cz > kMaxChunkCoord) {
        return false;
    }
    const uint16_t ux = static_cast<uint16_t>(cx + kChunkCoordBias);
    const uint16_t uy = static_cast<uint16_t>(cy + kChunkCoordBias);
    const uint16_t uz = static_cast<uint16_t>(cz + kChunkCoordBias);
    const uint64_t morton = EncodeMorton48(ux, uy, uz);
    out_key = (static_cast<uint64_t>(layer_depth) << 60U) |
              (static_cast<uint64_t>(parent_prefix) << 48U) |
              morton;
    return true;
}

inline ChunkKeyParts UnpackChunkKey(uint64_t key) noexcept {
    ChunkKeyParts p;
    p.layer_depth = static_cast<uint8_t>((key >> 60U) & 0x0FULL);
    p.parent_prefix = static_cast<uint16_t>((key >> 48U) & 0x0FFFULL);
    uint16_t ux = 0;
    uint16_t uy = 0;
    uint16_t uz = 0;
    DecodeMorton48(key, ux, uy, uz);
    p.cx = static_cast<int32_t>(ux) - kChunkCoordBias;
    p.cy = static_cast<int32_t>(uy) - kChunkCoordBias;
    p.cz = static_cast<int32_t>(uz) - kChunkCoordBias;
    return p;
}

// Convert millimeter world coordinates to (ChunkKey, local_morton48 in [0..63999]^3).
inline bool WorldMmToChunkAndLocal(uint8_t layer_depth,
                                   uint16_t parent_prefix,
                                   int64_t x_mm,
                                   int64_t y_mm,
                                   int64_t z_mm,
                                   uint64_t& out_chunk_key,
                                   uint64_t& out_local_morton48) noexcept {
    const int64_t cx64 = detail::FloorDiv64000(x_mm);
    const int64_t cy64 = detail::FloorDiv64000(y_mm);
    const int64_t cz64 = detail::FloorDiv64000(z_mm);
    if (cx64 < kMinChunkCoord || cx64 > kMaxChunkCoord ||
        cy64 < kMinChunkCoord || cy64 > kMaxChunkCoord ||
        cz64 < kMinChunkCoord || cz64 > kMaxChunkCoord) {
        return false;
    }
    const auto lx = static_cast<uint16_t>(x_mm - cx64 * kChunkSizeMm);
    const auto ly = static_cast<uint16_t>(y_mm - cy64 * kChunkSizeMm);
    const auto lz = static_cast<uint16_t>(z_mm - cz64 * kChunkSizeMm);
    if (!MakeChunkKey(layer_depth, parent_prefix,
                      static_cast<int32_t>(cx64),
                      static_cast<int32_t>(cy64),
                      static_cast<int32_t>(cz64),
                      out_chunk_key)) {
        return false;
    }
    out_local_morton48 = EncodeMorton48(lx, ly, lz);
    return true;
}

// Reconstruct millimeter world coordinates from (ChunkKey, local_morton48).
inline void ChunkAndLocalToWorldMm(uint64_t chunk_key,
                                   uint64_t local_morton48,
                                   int64_t& x_mm,
                                   int64_t& y_mm,
                                   int64_t& z_mm) noexcept {
    const ChunkKeyParts p = UnpackChunkKey(chunk_key);
    uint16_t lx = 0;
    uint16_t ly = 0;
    uint16_t lz = 0;
    DecodeMorton48(local_morton48, lx, ly, lz);
    x_mm = static_cast<int64_t>(p.cx) * kChunkSizeMm + static_cast<int64_t>(lx);
    y_mm = static_cast<int64_t>(p.cy) * kChunkSizeMm + static_cast<int64_t>(ly);
    z_mm = static_cast<int64_t>(p.cz) * kChunkSizeMm + static_cast<int64_t>(lz);
}

// Enumerate up to 27 valid 3D neighbor ChunkKeys (including center) within the same layer/prefix.
inline size_t CollectNeighbors27(uint64_t center_key, std::array<uint64_t, 27>& out_keys) noexcept {
    const ChunkKeyParts c = UnpackChunkKey(center_key);
    size_t count = 0;
    for (int32_t dz = -1; dz <= 1; ++dz) {
        for (int32_t dy = -1; dy <= 1; ++dy) {
            for (int32_t dx = -1; dx <= 1; ++dx) {
                uint64_t nk = 0;
                if (MakeChunkKey(c.layer_depth, c.parent_prefix,
                                 c.cx + dx, c.cy + dy, c.cz + dz, nk)) {
                    out_keys[count++] = nk;
                }
            }
        }
    }
    return count;
}

}  // namespace core
}  // namespace xyzt
