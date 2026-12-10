// core/Object.h — 世界物体 = XYZt 的一行账（核心层）
//
// 这是全家的「数据形状合同」：字段与含义定死，前端、游戏、后端都认它；
// 实现（语言、数据库）可以换，这行账的定义不能随便动。
#pragma once
#include <cstdio>
#include <string>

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
    char buf[512];
    std::snprintf(buf, sizeof(buf),
        "{\"id\":%ld,\"type\":\"%s\",\"x\":%.3f,\"y\":%.3f,\"z\":%.3f,"
        "\"rot\":%.2f,\"scale\":%.3f,\"state\":\"%s\",\"t\":%.3f}",
        o.id, o.type.c_str(), o.x, o.y, o.z, o.rot, o.scale, o.state.c_str(), o.t);
    return buf;
}
