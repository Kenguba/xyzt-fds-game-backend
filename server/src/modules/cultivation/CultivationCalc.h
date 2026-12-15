// modules/cultivation/CultivationCalc.h — 养成 24 倍纯整数结算引擎（零浮点、零 DB 依赖）
//
// 口径见 文档/游戏开发文档/四件并发开发.md：
//   - 现实 1 秒 = 养成 24 秒（20Hz 节拍，DEN = 20 * 10000 = 200,000）
//   - 单次未结算窗口上限 12h 现实时间 = 43,200s = 864,000 ticks（在线离线同口径）
//   - 加成上限 +400%（buff_bps in [0, 40000]），exp/pool_exp 硬顶 10^15
//   - 中间积强制 unsigned __int128，余数结转确保碎片结算与一次结算逐位一致
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>

namespace cultivation {

constexpr uint64_t kTicksPerSec = 20ULL;
constexpr uint64_t kTimeScale = 24ULL;
constexpr uint64_t kBpsBase = 10000ULL;
constexpr uint64_t kDen = kTicksPerSec * kBpsBase;  // 200,000
constexpr uint64_t kMaxWindowTicks = 864000ULL;     // 12h * 3600 * 20Hz
constexpr int32_t kMaxBuffBps = 40000;              // +400%
constexpr int64_t kMaxBaseRate = 1000000000LL;      // 10^9/s
constexpr int64_t kMaxExp = 1000000000000000LL;     // 10^15
constexpr int32_t kMinLevel = 1;
constexpr int32_t kMaxLevel = 1000;
constexpr int32_t kMinRealm = 0;
constexpr int32_t kMaxRealm = 100;
constexpr int32_t kFormulaVersion = 1;
constexpr int32_t kConfigVersion = 1;

struct State {
    int64_t uid = 0;
    int32_t realm = 0;
    int32_t level = 1;
    int64_t exp = 0;
    int64_t poolExp = 0;
    uint64_t lastSettledTick = 0;
    int64_t remainder = 0;
    int32_t buffBps = 0;
    uint64_t buffExpireTick = 0;
    int32_t formulaVersion = kFormulaVersion;
    int32_t configVersion = kConfigVersion;
    uint64_t lastFromTick = 0;
    int64_t lastDeltaExp = 0;
    std::string lastReqId;
};

struct SettleResult {
    State next;
    uint64_t fromTick = 0;
    uint64_t toTick = 0;
    uint64_t effectiveDt = 0;
    int64_t deltaExp = 0;
    int64_t overflowExp = 0;
    bool cappedWindow = false;
};

struct BreakthroughResult {
    bool ok = false;
    State next;
    int64_t requiredExp = 0;
};

inline int64_t BaseRateOf(int32_t realm, int32_t level) {
    int64_t r = std::clamp(realm, kMinRealm, kMaxRealm);
    int64_t l = std::clamp(level, kMinLevel, kMaxLevel);
    int64_t rate = 100LL + r * 500LL + (l - 1LL) * 20LL;
    return std::min(rate, kMaxBaseRate);
}

inline int64_t BreakthroughCost(int32_t realm, int32_t level) {
    int64_t r = std::clamp(realm, kMinRealm, kMaxRealm);
    int64_t l = std::clamp(level, kMinLevel, kMaxLevel);
    unsigned __int128 c = static_cast<unsigned __int128>(1000ULL) *
                          static_cast<unsigned __int128>(l) *
                          static_cast<unsigned __int128>(1ULL + static_cast<uint64_t>(r));
    if (c > static_cast<unsigned __int128>(kMaxExp)) return kMaxExp;
    return static_cast<int64_t>(c);
}

inline SettleResult SettlePreview(const State& in, uint64_t nowTick) {
    SettleResult res;
    res.next = in;
    res.next.realm = std::clamp(in.realm, kMinRealm, kMaxRealm);
    res.next.level = std::clamp(in.level, kMinLevel, kMaxLevel);
    res.next.exp = std::clamp(in.exp, int64_t{0}, kMaxExp);
    res.next.poolExp = std::clamp(in.poolExp, int64_t{0}, kMaxExp);
    res.next.remainder = std::clamp(in.remainder, int64_t{0}, static_cast<int64_t>(kDen - 1));
    res.next.buffBps = std::clamp(in.buffBps, int32_t{0}, kMaxBuffBps);
    res.next.formulaVersion = kFormulaVersion;
    res.next.configVersion = kConfigVersion;

    uint64_t fromTick = in.lastSettledTick;
    if (fromTick == 0) {
        res.fromTick = nowTick;
        res.toTick = nowTick;
        res.next.lastSettledTick = nowTick;
        res.next.lastFromTick = nowTick;
        res.next.lastDeltaExp = 0;
        return res;
    }
    res.fromTick = fromTick;
    res.toTick = nowTick;
    if (nowTick <= fromTick) {
        res.next.lastFromTick = fromTick;
        res.next.lastDeltaExp = 0;
        return res;
    }

    uint64_t rawDt = nowTick - fromTick;
    res.cappedWindow = rawDt > kMaxWindowTicks;
    uint64_t dt = res.cappedWindow ? kMaxWindowTicks : rawDt;
    res.effectiveDt = dt;

    uint64_t baseRate = static_cast<uint64_t>(BaseRateOf(res.next.realm, res.next.level));
    uint64_t buffDt = 0;
    if (res.next.buffBps > 0 && fromTick < res.next.buffExpireTick) {
        buffDt = std::min(dt, res.next.buffExpireTick - fromTick);
    }
    uint64_t plainDt = dt - buffDt;

    unsigned __int128 rem = static_cast<unsigned __int128>(res.next.remainder);
    unsigned __int128 gained = 0;
    auto accumulate = [&](uint64_t segDt, uint64_t effBuffBps) {
        if (segDt == 0) return;
        unsigned __int128 acc = rem + static_cast<unsigned __int128>(segDt) *
                                          static_cast<unsigned __int128>(baseRate) *
                                          static_cast<unsigned __int128>(kTimeScale) *
                                          static_cast<unsigned __int128>(kBpsBase + effBuffBps);
        gained += acc / kDen;
        rem = acc % kDen;
    };
    accumulate(buffDt, static_cast<uint64_t>(res.next.buffBps));
    accumulate(plainDt, 0ULL);

    // 若 buff 已在本次结算后过期，归零 buff 状态
    if (nowTick >= res.next.buffExpireTick) {
        res.next.buffBps = 0;
        res.next.buffExpireTick = 0;
    }

    int64_t room = kMaxExp - res.next.exp;
    int64_t added = 0;
    int64_t overflow = 0;
    if (gained <= static_cast<unsigned __int128>(room)) {
        added = static_cast<int64_t>(gained);
    } else {
        added = room;
        unsigned __int128 ov = gained - static_cast<unsigned __int128>(room);
        overflow = ov > static_cast<unsigned __int128>(kMaxExp) ? kMaxExp : static_cast<int64_t>(ov);
    }

    res.next.exp += added;
    res.next.remainder = static_cast<int64_t>(rem);
    res.next.lastSettledTick = nowTick;
    res.next.lastFromTick = fromTick;
    res.next.lastDeltaExp = added;
    res.deltaExp = added;
    res.overflowExp = overflow;
    return res;
}

inline BreakthroughResult TryBreakthrough(const State& settled) {
    BreakthroughResult br;
    br.next = settled;
    br.requiredExp = BreakthroughCost(settled.realm, settled.level);
    if (settled.level >= kMaxLevel && settled.realm >= kMaxRealm) {
        return br;
    }
    if (settled.exp < br.requiredExp) {
        return br;
    }
    br.ok = true;
    br.next.exp -= br.requiredExp;
    if (br.next.level < kMaxLevel) {
        ++br.next.level;
        if (br.next.level % 10 == 0 && br.next.realm < kMaxRealm) {
            ++br.next.realm;
        }
    } else if (br.next.realm < kMaxRealm) {
        ++br.next.realm;
    }
    return br;
}

}  // namespace cultivation
