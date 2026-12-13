// core/Philox4x32.h — 确定性 Philox4x32-10 种子哈希（Batch 3B）
#pragma once
#include <array>
#include <cstdint>

namespace xyzt::core {

constexpr uint32_t kPhiloxMul0 = 0xD2511F53U;
constexpr uint32_t kPhiloxMul1 = 0xCD9E8D57U;
constexpr uint32_t kPhiloxWeyl0 = 0x9E3779B9U;
constexpr uint32_t kPhiloxWeyl1 = 0xBB67AE85U;

inline std::array<uint32_t, 4> Philox4x32Round(
    const std::array<uint32_t, 4>& c, const std::array<uint32_t, 2>& k) noexcept {
  const uint64_t p0 = static_cast<uint64_t>(kPhiloxMul0) * c[0];
  const uint64_t p1 = static_cast<uint64_t>(kPhiloxMul1) * c[2];
  return {static_cast<uint32_t>(p1 >> 32U) ^ c[1] ^ k[0], static_cast<uint32_t>(p1),
          static_cast<uint32_t>(p0 >> 32U) ^ c[3] ^ k[1], static_cast<uint32_t>(p0)};
}

// 黄金向量: ctr={0,0,0,0}, key={0,0} -> {0x6627e8d5,0xe169c58d,0xbc57ac4c,0x9b00dbd8}
inline std::array<uint32_t, 4> Philox4x32_10(
    std::array<uint32_t, 4> c, std::array<uint32_t, 2> k) noexcept {
  for (int r = 0; r < 10; ++r) {
    c = Philox4x32Round(c, k);
    if (r < 9) { k[0] += kPhiloxWeyl0; k[1] += kPhiloxWeyl1; }
  }
  return c;
}

inline std::array<uint32_t, 4> ChunkSeedHash(
    uint64_t seed, uint32_t map_id, uint8_t face_id,
    int32_t cx, int32_t cy, int32_t cz, uint32_t salt = 0U) noexcept {
  return Philox4x32_10(
      {(map_id << 2U) | (face_id & 3U), static_cast<uint32_t>(cx),
       static_cast<uint32_t>(cy), static_cast<uint32_t>(cz) ^ salt},
      {static_cast<uint32_t>(seed), static_cast<uint32_t>(seed >> 32U)});
}

}  // namespace xyzt::core
