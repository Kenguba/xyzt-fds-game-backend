// util/Json.h — 极简扁平 JSON 解析（基础设施层）
//
// 只解析「扁平对象」：{"k":"v","n":123.4,...} —— XYZt 账本一行就是这种形状。
// 单趟扫描、零拷贝：回调拿到 key/value 的 string_view，调用方自己落数；
// 数字用 strtod 直解。不建 DOM、不做多余分配，这是本后端「解析快」的根。
#pragma once
#include <charconv>
#include <cstdint>
#include <cstdio>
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
            } else if (s[i] == '{' || s[i] == '[') {  // 嵌套对象/数组：深度扫描原文透传，业务层再校验
                int depth = 0;
                while (i < s.size()) {
                    char c = s[i];
                    if (c == '"') {
                        ++i;
                        while (i < s.size() && s[i] != '"') { if (s[i] == '\\') ++i; ++i; }
                        if (i >= s.size()) return false;
                    } else if (c == '{' || c == '[') ++depth;
                    else if (c == '}' || c == ']') { if (--depth == 0) { ++i; break; } }
                    ++i;
                }
                if (depth != 0) return false;
            } else {  // 数字 / true / false / null：读到 , 或 }，剥离尾随空白
                while (i < s.size() && s[i] != ',' && s[i] != '}') ++i;
            }
            size_t ve = i;
            if (!isStr) while (ve > vs && (s[ve - 1] == ' ' || s[ve - 1] == '\t' || s[ve - 1] == '\n' || s[ve - 1] == '\r')) --ve;
            fn(key, s.substr(vs, ve - vs), isStr);
            skipWs();
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == '}') return true;
            return false;
        }
        return false;
    }
    // 严格 int64：拒浮点/指数/溢出/尾随字符，坐标与 tick 等整数协议字段专用。
    static bool StrictInt64(std::string_view raw, int64_t& out) {
        if (raw.empty()) return false;
        auto r = std::from_chars(raw.data(), raw.data() + raw.size(), out);
        return r.ec == std::errc() && r.ptr == raw.data() + raw.size();
    }
    // 零拷贝流式遍历对象数组 [{...}, {...}]：每项回调 fn(objView)，返回 false 即提前中止。
    template <typename Fn>
    static bool ForEachObjectInArray(std::string_view s, Fn&& fn) {
        size_t i = 0;
        auto skipWs = [&] { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i; };
        skipWs();
        if (i >= s.size() || s[i] != '[') return false;
        ++i;
        skipWs();
        if (i < s.size() && s[i] == ']') { ++i; skipWs(); return i == s.size(); }
        while (i < s.size()) {
            skipWs();
            if (i >= s.size() || s[i] != '{') return false;
            size_t os = i;
            int depth = 0;
            while (i < s.size()) {
                char c = s[i];
                if (c == '"') {
                    ++i;
                    while (i < s.size() && s[i] != '"') { if (s[i] == '\\') ++i; ++i; }
                    if (i >= s.size()) return false;
                } else if (c == '{' || c == '[') ++depth;
                else if (c == '}' || c == ']') { if (--depth == 0) { ++i; break; } }
                ++i;
            }
            if (depth != 0) return false;
            if (!fn(s.substr(os, i - os))) return false;
            skipWs();
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == ']') { ++i; skipWs(); return i == s.size(); }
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
    // 字符串值反转义：\" \\ \/ \b \f \n \r \t 与 \uXXXX（含代理对 → UTF-8），
    // 对齐前端 JSON.stringify 的输出；无转义时与原文一致（账本行为不变）。
    static std::string Str(std::string_view raw) {
        if (raw.size() < 2 || raw.front() != '"' || raw.back() != '"') return std::string(raw);
        std::string_view s = raw.substr(1, raw.size() - 2);
        if (s.find('\\') == std::string_view::npos) return std::string(s);
        std::string out;
        out.reserve(s.size());
        auto hex4 = [&](size_t p, uint32_t& cp) {
            if (p + 4 > s.size()) return false;
            cp = 0;
            for (int k = 0; k < 4; ++k) {
                char c = s[p + k];
                cp <<= 4;
                if (c >= '0' && c <= '9') cp |= (uint32_t)(c - '0');
                else if (c >= 'a' && c <= 'f') cp |= (uint32_t)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') cp |= (uint32_t)(c - 'A' + 10);
                else return false;
            }
            return true;
        };
        auto utf8 = [&](uint32_t cp) {
            if (cp < 0x80) out += (char)cp;
            else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 63)); }
            else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 63)); out += (char)(0x80 | (cp & 63)); }
            else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 63)); out += (char)(0x80 | ((cp >> 6) & 63)); out += (char)(0x80 | (cp & 63)); }
        };
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] != '\\' || i + 1 >= s.size()) { out += s[i]; continue; }
            char e = s[++i];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    uint32_t cp;
                    if (!hex4(i + 1, cp)) { out += '?'; break; }
                    i += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < s.size() + 1 &&
                        i + 2 < s.size() && s[i + 1] == '\\' && s[i + 2] == 'u') {
                        uint32_t lo;
                        if (hex4(i + 3, lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            i += 6;
                        }
                    }
                    utf8(cp);
                    break;
                }
                default: out += e; break;
            }
        }
        return out;
    }
    // 输出转义（不带引号）：引号、反斜杠与控制字符；UTF-8 原样透传。
    static std::string Escape(std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (char ch : s) {
            unsigned char c = (unsigned char)ch;
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); out += b; }
                    else out += ch;
            }
        }
        return out;
    }
};
