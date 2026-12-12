#include "modules/world/WorldModule.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "core/World.h"
#include "net/HttpServer.h"
#include "util/Clock.h"
#include "util/Json.h"

namespace {

// 物体校验：type 1..64B、state 0..64B、禁控制字符；坐标/朝向有限且 |v|<=1e9，scale 有限 >0。
bool ValidObj(const Obj& o) {
    auto strOk = [](const std::string& s, size_t lo) {
        if (s.size() < lo || s.size() > 64) return false;
        for (unsigned char c : s) if (c < 0x20 || c == 0x7f) return false;
        return true;
    };
    auto numOk = [](double v) { return std::isfinite(v) && std::fabs(v) <= 1e9; };
    return strOk(o.type, 1) && strOk(o.state, 0) && numOk(o.x) && numOk(o.y) && numOk(o.z) &&
           numOk(o.rot) && std::isfinite(o.scale) && o.scale > 0 && o.scale <= 1e9;
}

// body 字段落到副本 o（增量语义：有什么改什么）；JSON 非法返回 false。
bool ApplyBody(Obj& o, const std::string& body) {
    return FlatJson::Parse(body, [&](std::string_view k, std::string_view v, bool) {
        if (k == "type") o.type = FlatJson::Str(v);
        else if (k == "x") o.x = FlatJson::Num(v, o.x);
        else if (k == "y") o.y = FlatJson::Num(v, o.y);
        else if (k == "z") o.z = FlatJson::Num(v, o.z);
        else if (k == "rot") o.rot = FlatJson::Num(v, o.rot);
        else if (k == "scale") o.scale = FlatJson::Num(v, o.scale);
        else if (k == "state") o.state = FlatJson::Str(v);
    });
}

// 路径尾 id 严格解析：纯正整数（防 /api/objects/1abc 误删 1 号），非法 -1。
long ParseId(const std::string& path) {
    std::string s = path.substr(13);  // "/api/objects/" 长 13
    if (s.empty() || s.size() > 18) return -1;
    long id = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return -1;
        id = id * 10 + (c - '0');
    }
    return id > 0 ? id : -1;
}

void BadObj(int fd) {
    HttpReply(fd, 400, "application/json",
              "{\"error\":\"invalid object: type 1-64B, state 0-64B, finite coords, scale>0\"}");
}

}  // namespace

void RegisterWorldModule(HttpServer& http, World& world, ServerClock& clock) {
    http.Route("GET", "/api/time", false, [&clock](int fd, const Request&) {
        double now = clock.Now();
        int s = clock.SeasonOf(now);
        char b[160];
        std::snprintf(b, sizeof(b),
            "{\"t\":%.3f,\"season\":%d,\"seasonName\":\"%s\",\"seasonSeconds\":%.0f}",
            now, s, ServerClock::SeasonName(s), clock.SeasonSeconds());
        HttpReply(fd, 200, "application/json", b);
    });

    http.Route("GET", "/api/objects", false, [&world, &clock](int fd, const Request&) {
        auto objs = world.Snapshot();
        std::string out = "{\"t\":" + std::to_string(clock.Now()) + ",\"objects\":[";
        for (size_t i = 0; i < objs.size(); ++i) { if (i) out += ','; out += ObjToJson(objs[i]); }
        out += "]}";
        HttpReply(fd, 200, "application/json", out);
    });

    http.Route("POST", "/api/objects", false, [&world, &clock](int fd, const Request& r) {
        Obj o;
        if (!ApplyBody(o, r.body) || !ValidObj(o)) return BadObj(fd);
        Obj created = world.Create(o, clock.Now());
        HttpReply(fd, 200, "application/json", ObjToJson(created));
    }, Policy::Service);  // 写接口走中间件服务令牌鉴权

    // 改：POST /api/objects/<id>（显式方法注册，GET 不误落 Service 策略）
    http.Route("POST", "/api/objects/", true, [&world, &clock](int fd, const Request& r) {
        long id = ParseId(r.path);
        if (id < 0) { HttpReply(fd, 400, "application/json", "{\"error\":\"bad id\"}"); return; }
        Obj copy;
        if (!world.Get(id, copy)) { HttpReply(fd, 404, "application/json", "{\"error\":\"no such id\"}"); return; }
        if (!ApplyBody(copy, r.body) || !ValidObj(copy)) return BadObj(fd);  // 副本校验过才落
        Obj out;
        bool ok = world.Update(id, [&](Obj& o) { o = copy; }, clock.Now(), out);
        if (!ok) { HttpReply(fd, 404, "application/json", "{\"error\":\"no such id\"}"); return; }
        HttpReply(fd, 200, "application/json", ObjToJson(out));
    }, Policy::Service);

    // 删：DELETE /api/objects/<id>
    http.Route("DELETE", "/api/objects/", true, [&world, &clock](int fd, const Request& r) {
        long id = ParseId(r.path);
        if (id < 0) { HttpReply(fd, 400, "application/json", "{\"error\":\"bad id\"}"); return; }
        Obj removed;
        if (!world.Erase(id, clock.Now(), removed)) { HttpReply(fd, 404, "application/json", "{\"error\":\"no such id\"}"); return; }
        HttpReply(fd, 200, "application/json", "{\"ok\":true}");
    }, Policy::Service);
}
