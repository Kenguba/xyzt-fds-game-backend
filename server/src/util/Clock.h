// util/Clock.h — 服务器统一时钟（基础设施层）
//
// XYZt 的 t 只能由服务器发：客户端只读不改，全场对表。
// t 单调递增（秒），跨重启连续；季节由 t 推导。
#pragma once
#include <chrono>
#include <cmath>

class ServerClock {
public:
    explicit ServerClock(double seasonSeconds = 60.0)
        : boot_(std::chrono::steady_clock::now()), seasonSeconds_(seasonSeconds) {}

    double Now() const {  // 服务器统一时钟 t（秒）
        return base_ + std::chrono::duration<double>(std::chrono::steady_clock::now() - boot_).count();
    }
    void SetBase(double base) { base_ = base; }
    int SeasonOf(double t) const { return (int)std::floor(t / seasonSeconds_) % 4; }
    double SeasonSeconds() const { return seasonSeconds_; }
    static const char* SeasonName(int s) {
        static const char* kNames[4] = {"春", "夏", "秋", "冬"};
        return kNames[s & 3];
    }

private:
    std::chrono::steady_clock::time_point boot_;
    double base_ = 0.0;
    double seasonSeconds_;
};
