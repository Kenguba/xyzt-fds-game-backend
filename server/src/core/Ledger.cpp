#include "core/Ledger.h"

#include <cstdio>
#include <fstream>

#include "core/World.h"
#include "util/Json.h"

void Ledger::Append(const char* op, const Obj& o) {
    std::ofstream f(path_, std::ios::app);
    if (f) f << "{\"op\":\"" << op << "\"," << ObjToJson(o).substr(1) << "\n";
}

long Ledger::Replay(World& world) {
    std::ifstream f(path_);
    if (!f) return 0;
    std::string line;
    long restored = 0;
    while (std::getline(f, line)) {
        std::string op;
        Obj o;
        bool hasId = false;
        FlatJson::Parse(line, [&](std::string_view k, std::string_view v, bool) {
            if (k == "op") op = FlatJson::Str(v);
            else if (k == "id") { o.id = (long)FlatJson::Num(v, 0); hasId = true; }
            else if (k == "type") o.type = FlatJson::Str(v);
            else if (k == "x") o.x = FlatJson::Num(v, 0);
            else if (k == "y") o.y = FlatJson::Num(v, 0);
            else if (k == "z") o.z = FlatJson::Num(v, 0);
            else if (k == "rot") o.rot = FlatJson::Num(v, 0);
            else if (k == "scale") o.scale = FlatJson::Num(v, 1);
            else if (k == "state") o.state = FlatJson::Str(v);
            else if (k == "t") o.t = FlatJson::Num(v, 0);
        });
        if (!hasId) continue;
        if (op == "del") {
            Obj tmp;
            world.Erase(o.id, o.t, tmp);  // 重放期 onChange 未接线，不会重复落账
        } else {
            world.PutSilent(o);
            ++restored;
        }
    }
    std::fprintf(stderr, "[ledger] replayed from %s: %zu objects\n", path_.c_str(), world.Size());
    return restored;
}
