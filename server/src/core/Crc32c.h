#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#if defined(__SSE4_2__) && (defined(__x86_64__) || defined(_M_X64))
#include <nmmintrin.h>
#define XYZT_HAS_SSE42_CRC32C 1
#else
#define XYZT_HAS_SSE42_CRC32C 0
#endif

namespace xyzt {
namespace core {

namespace detail {

constexpr uint32_t kCrc32cPolyReflected = 0x82F63B78U;

inline const std::array<uint32_t, 256>& GetCrc32cTable() noexcept {
    static const std::array<uint32_t, 256> kTable = []() {
        std::array<uint32_t, 256> tbl{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit) {
                if ((c & 1U) != 0U) {
                    c = (c >> 1U) ^ kCrc32cPolyReflected;
                } else {
                    c >>= 1U;
                }
            }
            tbl[i] = c;
        }
        return tbl;
    }();
    return kTable;
}

inline uint32_t Crc32cUpdateSw(uint32_t crc, const uint8_t* p, size_t len) noexcept {
    const auto& tbl = GetCrc32cTable();
    for (size_t i = 0; i < len; ++i) {
        crc = tbl[(crc ^ p[i]) & 0xFFU] ^ (crc >> 8U);
    }
    return crc;
}

}  // namespace detail

// Incremental CRC-32C (Castagnoli, poly 0x1EDC6F41 / reflected 0x82F63B78).
// Initialize with 0xFFFFFFFFU, call Crc32cUpdate(...) for each chunk, then Crc32cFinal(crc).
inline uint32_t Crc32cInit() noexcept {
    return 0xFFFFFFFFU;
}

inline uint32_t Crc32cUpdate(uint32_t crc, const void* data, size_t len) noexcept {
    if (data == nullptr || len == 0) {
        return crc;
    }
    const auto* p = static_cast<const uint8_t*>(data);

#if XYZT_HAS_SSE42_CRC32C
    size_t i = 0;
    while (i + 8 <= len) {
        uint64_t v = 0;
        __builtin_memcpy(&v, p + i, sizeof(v));
        crc = static_cast<uint32_t>(_mm_crc32_u64(static_cast<uint64_t>(crc), v));
        i += 8;
    }
    while (i < len) {
        crc = _mm_crc32_u8(crc, p[i]);
        ++i;
    }
    return crc;
#else
    return detail::Crc32cUpdateSw(crc, p, len);
#endif
}

inline uint32_t Crc32cFinal(uint32_t crc) noexcept {
    return crc ^ 0xFFFFFFFFU;
}

inline uint32_t Crc32c(const void* data, size_t len) noexcept {
    return Crc32cFinal(Crc32cUpdate(Crc32cInit(), data, len));
}

}  // namespace core
}  // namespace xyzt
