// core/TerrainV1.h — 整数地形高度(formula_ver=1)+水态判定(零浮点，前端BigInt同值)
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace xyzt::core {
constexpr uint16_t kTerrainFormulaVer = 1;
constexpr int64_t kMinWaterDepthMm = 2000;  // 水深硬下限
constexpr int64_t kWaterSwimThresholdMm = 900;  // 没入>=900游泳，>=2000潜水
constexpr int64_t kWaterDiveThresholdMm = 2000;

// 水域连续排River..Lake靠区间判定，勿插入新类型
enum class TerrainZoneType : uint8_t {
  Land = 0, Hill = 1, Terrace = 2, Lowland = 3,
  River = 4, Sea = 5, Harbor = 6, Pool = 7, Lake = 8, Breakwater = 9
};
enum class WaterState : uint8_t { Dry = 0, Wading = 1, Swimming = 2, Diving = 3 };

inline bool IsWaterZone(TerrainZoneType t) noexcept {
  return t >= TerrainZoneType::River && t <= TerrainZoneType::Lake;
}

struct TerrainZone {
  int64_t id = 0;
  int32_t map_id = 0;
  uint16_t formula_ver = kTerrainFormulaVer;
  TerrainZoneType zone_type = TerrainZoneType::Land;
  int64_t min_x_mm = 0, max_x_mm = 0, min_z_mm = 0, max_z_mm = 0;
  int64_t base_y_mm = 0, peak_y_mm = 0;
  int32_t blend_mm = 0;
  bool has_water = false;
  int64_t water_surface_mm = 0, water_bed_mm = 0;
  int16_t priority = 0;
};

struct WaterEval {
  WaterState state = WaterState::Dry;
  bool in_water_zone = false;
  int64_t water_surface_mm = 0, water_bed_mm = 0, clamped_y_mm = 0, submerge_mm = 0;
};

inline int64_t EvalZoneY(const TerrainZone& z, int64_t x_mm, int64_t z_mm) noexcept {
  const int64_t d = std::min(std::min(x_mm - z.min_x_mm, z.max_x_mm - x_mm),
                             std::min(z_mm - z.min_z_mm, z.max_z_mm - z_mm));
  if (d <= 0) return z.base_y_mm;
  const int64_t b = z.blend_mm;
  if (b <= 0 || d >= b) return z.peak_y_mm;
  // Hermite核S(t)=3t^2-2t^3,t=d/b
  const __int128 d128 = d, b128 = b;
  const __int128 num = (3 * b128 - 2 * d128) * d128 * d128;
  return z.base_y_mm + static_cast<int64_t>(
      (static_cast<__int128>(z.peak_y_mm - z.base_y_mm) * num) / (b128 * b128 * b128));
}

// 命中区priority最高胜(同级id小胜)；water时只看水深达标水域
inline const TerrainZone* PickZone(const std::vector<TerrainZone>& zones,
                                   int64_t x_mm, int64_t z_mm, bool water) noexcept {
  const TerrainZone* best = nullptr;
  for (const auto& z : zones) {
    if (water && (!IsWaterZone(z.zone_type) || !z.has_water ||
                  z.water_surface_mm - z.water_bed_mm < kMinWaterDepthMm)) continue;
    if (x_mm < z.min_x_mm || x_mm > z.max_x_mm || z_mm < z.min_z_mm || z_mm > z.max_z_mm) continue;
    if (!best || z.priority > best->priority || (z.priority == best->priority && z.id < best->id))
      best = &z;
  }
  return best;
}

inline int64_t TerrainY(const std::vector<TerrainZone>& zones, int64_t x_mm, int64_t z_mm) noexcept {
  const TerrainZone* b = PickZone(zones, x_mm, z_mm, false);
  return b ? EvalZoneY(*b, x_mm, z_mm) : 0;
}

inline WaterEval EvaluateWaterState(const std::vector<TerrainZone>& zones,
                                    int64_t x_mm, int64_t y_mm, int64_t z_mm) noexcept {
  WaterEval out;
  out.clamped_y_mm = y_mm;
  const TerrainZone* b = PickZone(zones, x_mm, z_mm, true);
  if (!b) return out;
  out.in_water_zone = true;
  out.water_surface_mm = b->water_surface_mm;
  out.water_bed_mm = b->water_bed_mm;
  out.clamped_y_mm = std::max(y_mm, b->water_bed_mm);
  if (out.clamped_y_mm >= b->water_surface_mm) return out;
  out.submerge_mm = b->water_surface_mm - out.clamped_y_mm;
  out.state = out.submerge_mm >= kWaterDiveThresholdMm ? WaterState::Diving
            : out.submerge_mm >= kWaterSwimThresholdMm ? WaterState::Swimming : WaterState::Wading;
  return out;
}
}  // namespace xyzt::core
