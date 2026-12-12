// core/Object.h — 世界物体 = XYZt 的一行账（核心层）
//
// 这是全家的「数据形状合同」：字段与含义定死，前端、游戏、后端都认它；
// 实现（语言、数据库）可以换，这行账的定义不能随便动。
#pragma once
#include <cmath>
#include <cstdio>
#include <string>

#include "util/Json.h"

struct Obj {
    long id = 0;                    // 编号：全场唯一身份证，服务器分配
    std::string type = "tree";      // 类型：tree / house / rock / sakura / player ...
    double x = 0, y = 0, z = 0;     // 位置 XYZ
    double rot = 0;                 // 朝向（度）
    double scale = 1;               // 大小
    std::string state = "normal";   // 状态：normal / withered / selected ...
    double t = 0;                   // 最后修改的服务器时间（服务器盖章）
};

inline std::string ObjToJson(const Obj& o) {
    // type/state 必须转义（防 JSON/账本 JSONL 注入），动态拼接不截断；
    // 非有限数归 0（入口已校验，这里兜底保证输出恒为合法 JSON）。
    auto num = [](double v, const char* fmt) {
        char b[48];
        std::snprintf(b, sizeof(b), fmt, std::isfinite(v) ? v : 0.0);
        return std::string(b);
    };
    return "{\"id\":" + std::to_string(o.id) +
           ",\"type\":\"" + FlatJson::Escape(o.type) + "\",\"x\":" + num(o.x, "%.3f") +
           ",\"y\":" + num(o.y, "%.3f") + ",\"z\":" + num(o.z, "%.3f") +
           ",\"rot\":" + num(o.rot, "%.2f") + ",\"scale\":" + num(o.scale, "%.3f") +
           ",\"state\":\"" + FlatJson::Escape(o.state) + "\",\"t\":" + num(o.t, "%.3f") + "}";
}
