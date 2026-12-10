// util/Json.h — 极简扁平 JSON 解析（基础设施层）
//
// 只解析「扁平对象」：{"k":"v","n":123.4,...} —— XYZt 账本一行就是这种形状。
// 单趟扫描、零拷贝：回调拿到 key/value 的 string_view，调用方自己落数；
// 数字用 strtod 直解。不建 DOM、不做多余分配，这是本后端「解析快」的根。
#pragma once
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

struct FlatJson {
    // 对每个键值对调用 fn(key, rawValue, isString)。失败返回 false。
    template <typename Fn>
    static bool Parse(std::string_view s, Fn&& fn) {
        size_t i = 0;
        auto skipWs = [&] { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i; };
        skipWs();
        if (i >= s.size() || s[i] != '{') return false;
        ++i;
        skipWs();
        if (i < s.size() && s[i] == '}') return true;
        while (i < s.size()) {
            skipWs();
            if (i >= s.size() || s[i] != '"') return false;
            size_t ks = ++i;
            while (i < s.size() && s[i] != '"') { if (s[i] == '\\') ++i; ++i; }
            if (i >= s.size()) return false;
            std::string_view key = s.substr(ks, i - ks);
            ++i;
            skipWs();
            if (i >= s.size() || s[i] != ':') return false;
            ++i;
            skipWs();
            if (i >= s.size()) return false;
            bool isStr = false;
            size_t vs = i;
            if (s[i] == '"') {  // 字符串值
                isStr = true;
                ++i;
                while (i < s.size() && s[i] != '"') { if (s[i] == '\\') ++i; ++i; }
                if (i >= s.size()) return false;
                ++i;
            } else {  // 数字 / true / false / null：读到 , 或 }
                while (i < s.size() && s[i] != ',' && s[i] != '}') ++i;
            }
            fn(key, s.substr(vs, i - vs), isStr);
            skipWs();
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == '}') return true;
            return false;
        }
        return false;
    }
    static double Num(std::string_view raw, double dflt) {
        if (raw.empty()) return dflt;
        char buf[40];
        size_t n = raw.size() < sizeof(buf) - 1 ? raw.size() : sizeof(buf) - 1;
        std::memcpy(buf, raw.data(), n);
        buf[n] = '\0';
        char* end = nullptr;
        double v = std::strtod(buf, &end);
        return end == buf ? dflt : v;
    }
    static std::string Str(std::string_view raw) {  // 去掉首尾引号（不处理转义，够账本用）
        if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"')
            return std::string(raw.substr(1, raw.size() - 2));
        return std::string(raw);
    }
};
