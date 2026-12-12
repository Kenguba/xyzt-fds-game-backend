#pragma once

#include <cstdint>

namespace xyzt {
namespace core {

// Stateless counter-based hash RNG conforming to DATABASE.md Clause 28:
// - Whitelisted primitive: SplitMix64 (std::hash and FNV-1a are strictly forbidden)
// - Domain-separated salt mixing: world_salt || domain_tag || tick || op_id || seq
// - Unbiased range mapping: Lemire's method (no float modulo, no raw % N)
class CounterRng {
public:
    static constexpr uint64_t SplitMix64(uint64_t x) noexcept {
        x += 0x9E3779B97F4A7C15ULL;
        x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
        return x ^ (x >> 31U);
    }

    // Deterministic 64-bit counter hash with explicit domain separation.
    static constexpr uint64_t Hash64(uint64_t world_salt,
                                     uint64_t domain_tag,
                                     uint64_t tick,
                                     uint64_t op_id,
                                     uint32_t seq) noexcept {
        uint64_t h = SplitMix64(world_salt ^ 0x243F6A8885A308D3ULL);
        h = SplitMix64(h ^ domain_tag);
        h = SplitMix64(h ^ tick);
        h = SplitMix64(h ^ op_id);
        h = SplitMix64(h ^ (static_cast<uint64_t>(seq) * 0x9E3779B97F4A7C15ULL));
        return h;
    }

    // Lemire's nearly divisionless unbiased mapping into [0, bound).
    // Returns 0 if bound <= 1.
    static uint32_t RangeU32(uint64_t world_salt,
                             uint64_t domain_tag,
                             uint64_t tick,
                             uint64_t op_id,
                             uint32_t seq,
                             uint32_t bound) noexcept {
        if (bound <= 1U) {
            return 0U;
        }
        uint32_t attempt = 0U;
        uint64_t m = static_cast<uint64_t>(static_cast<uint32_t>(
                         Hash64(world_salt, domain_tag, tick, op_id, seq))) *
                     static_cast<uint64_t>(bound);
        uint32_t l = static_cast<uint32_t>(m);
        if (l < bound) {
            const uint32_t threshold = static_cast<uint32_t>(-bound) % bound;
            while (l < threshold) {
                ++attempt;
                const uint64_t salt_attempt = world_salt ^ (static_cast<uint64_t>(attempt) * 0xD1B54A32D192ED03ULL);
                const uint32_t r = static_cast<uint32_t>(
                    Hash64(salt_attempt, domain_tag, tick, op_id, seq));
                m = static_cast<uint64_t>(r) * static_cast<uint64_t>(bound);
                l = static_cast<uint32_t>(m);
            }
        }
        return static_cast<uint32_t>(m >> 32U);
    }

    // Lemire's 64-bit unbiased mapping into [0, bound).
    // Returns 0 if bound <= 1.
    static uint64_t RangeU64(uint64_t world_salt,
                             uint64_t domain_tag,
                             uint64_t tick,
                             uint64_t op_id,
                             uint32_t seq,
                             uint64_t bound) noexcept {
        if (bound <= 1ULL) {
            return 0ULL;
        }
        auto mul128 = [](uint64_t a, uint64_t b, uint64_t& hi, uint64_t& lo) noexcept {
#if defined(__SIZEOF_INT128__)
            const unsigned __int128 p = static_cast<unsigned __int128>(a) * static_cast<unsigned __int128>(b);
            hi = static_cast<uint64_t>(p >> 64U);
            lo = static_cast<uint64_t>(p);
#else
            const uint64_t a_lo = static_cast<uint32_t>(a);
            const uint64_t a_hi = a >> 32U;
            const uint64_t b_lo = static_cast<uint32_t>(b);
            const uint64_t b_hi = b >> 32U;
            const uint64_t p0 = a_lo * b_lo;
            const uint64_t p1 = a_lo * b_hi;
            const uint64_t p2 = a_hi * b_lo;
            const uint64_t p3 = a_hi * b_hi;
            const uint64_t mid = (p0 >> 32U) + static_cast<uint32_t>(p1) + static_cast<uint32_t>(p2);
            lo = (p0 & 0xFFFFFFFFULL) | (mid << 32U);
            hi = p3 + (p1 >> 32U) + (p2 >> 32U) + (mid >> 32U);
#endif
        };

        uint64_t hi = 0;
        uint64_t lo = 0;
        uint32_t attempt = 0U;
        mul128(Hash64(world_salt, domain_tag, tick, op_id, seq), bound, hi, lo);
        if (lo < bound) {
            const uint64_t threshold = static_cast<uint64_t>(-bound) % bound;
            while (lo < threshold) {
                ++attempt;
                const uint64_t salt_attempt = world_salt ^ (static_cast<uint64_t>(attempt) * 0xD1B54A32D192ED03ULL);
                mul128(Hash64(salt_attempt, domain_tag, tick, op_id, seq), bound, hi, lo);
            }
        }
        return hi;
    }
};

}  // namespace core
}  // namespace xyzt
