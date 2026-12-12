#include "modules/world/WorldModule.h"

#include <cstdio>
#include <cstdlib>

#include "core/World.h"
#include "net/HttpServer.h"
#include "util/Clock.h"
#include "util/Json.h"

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
        FlatJson::Parse(r.body, [&](std::string_view k, std::string_view v, bool) {
            if (k == "type") o.type = FlatJson::Str(v);
            else if (k == "x") o.x = FlatJson::Num(v, 0);
            else if (k == "y") o.y = FlatJson::Num(v, 0);
            else if (k == "z") o.z = FlatJson::Num(v, 0);
            else if (k == "rot") o.rot = FlatJson::Num(v, 0);
            else if (k == "scale") o.scale = FlatJson::Num(v, 1);
            else if (k == "state") o.state = FlatJson::Str(v);
        });
        Obj created = world.Create(o, clock.Now());
        HttpReply(fd, 200, "application/json", ObjToJson(created));
    }, Policy::Service);  // 写接口走中间件服务令牌鉴权

    // 改 / 删：/api/objects/<id>
    http.Route("", "/api/objects/", true, [&world, &clock](int fd, const Request& r) {
        long id = std::strtol(r.path.c_str() + 13, nullptr, 10);
        if (r.method == "DELETE") {
            Obj removed;
            if (!world.Erase(id, clock.Now(), removed)) { HttpReply(fd, 404, "application/json", "{\"error\":\"no such id\"}"); return; }
            HttpReply(fd, 200, "application/json", "{\"ok\":true}");
        } else if (r.method == "POST") {  // 增量更新：body 里有什么改什么
            Obj out;
            bool ok = world.Update(id, [&](Obj& o) {
                FlatJson::Parse(r.body, [&](std::string_view k, std::string_view v, bool) {
                    if (k == "x") o.x = FlatJson::Num(v, o.x);
                    else if (k == "y") o.y = FlatJson::Num(v, o.y);
                    else if (k == "z") o.z = FlatJson::Num(v, o.z);
                    else if (k == "rot") o.rot = FlatJson::Num(v, o.rot);
                    else if (k == "scale") o.scale = FlatJson::Num(v, o.scale);
                    else if (k == "state") o.state = FlatJson::Str(v);
                    else if (k == "type") o.type = FlatJson::Str(v);
                });
            }, clock.Now(), out);
            if (!ok) { HttpReply(fd, 404, "application/json", "{\"error\":\"no such id\"}"); return; }
            HttpReply(fd, 200, "application/json", ObjToJson(out));
        } else {
            HttpReply(fd, 404, "application/json", "{\"error\":\"not found\"}");
        }
    }, Policy::Service);  // 改/删走中间件服务令牌鉴权
}
