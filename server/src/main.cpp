// main.cpp — 装配层：只负责把各层接起来，不写任何业务。
//
// 启动顺序：
//   1. 读配置（config/server.conf，可由第一个参数指定路径）
//   2. 连 PostgreSQL 并应用建表脚本（db/schema.sql）
//   3. 恢复世界：先读数据库快照；快照为空则重放事件账本，并把结果同步进库
//   4. 接线持久化：每次变更 → 追加账本 + 同步数据库快照
//   5. 注册模块路由，启动 HTTP
#include <cstdio>
#include <ctime>

#include "config/Config.h"
#include "core/Ledger.h"
#include "core/World.h"
#include "db/Database.h"
#include "modules/account/AccountModule.h"
#include "modules/ai/AiMcpModule.h"
#include "modules/asset/AssetModule.h"
#include "modules/building/BuildingModule.h"
#include "modules/character/CharacterModule.h"
#include "modules/cultivation/CultivationModule.h"
#include "modules/entity/EntityModule.h"
#include "modules/map/MapModule.h"
#include "modules/model/ModelModule.h"
#include "modules/pet/PetModule.h"
#include "modules/world/WorldModule.h"
#include "net/HttpServer.h"
#include "util/Clock.h"

int main(int argc, char** argv) {
    Config cfg;
    std::string cfgPath = argc > 1 ? argv[1] : "../config/server.conf";
    if (!cfg.Load(cfgPath))
        std::fprintf(stderr, "[boot] config not found (%s), using defaults\n", cfgPath.c_str());

    ServerClock clock(cfg.seasonSeconds);
    World world;
    Ledger ledger(cfg.ledgerFile);
    Database db;

    DbEndpoints dbEps{cfg.pgConnInfo, cfg.pgConnInfoAccount, cfg.pgConnInfoSave,
                      cfg.pgConnInfoAudit, cfg.pgConnInfoMeta};
    bool hasDb = db.Connect(dbEps);
    if (hasDb) {
        db.ApplySchema(cfg.schemaFile);
        std::vector<Obj> objs;
        if (db.LoadObjects(objs)) {
            for (auto& o : objs) world.PutSilent(o);
            std::fprintf(stderr, "[boot] world restored from db: %zu objects\n", objs.size());
        }
    }
    if (world.Size() == 0) {  // 库里没有快照 → 从账本重放，并同步进库
        ledger.Replay(world);
        if (hasDb) for (auto& o : world.Snapshot()) db.UpsertObject(o);
    }

    double maxT = 0;
    for (auto& o : world.Snapshot()) if (o.t > maxT) maxT = o.t;
    clock.SetBase(maxT);
    const uint64_t tickBase = hasDb ? db.InitTickHighWaterMark(20)
                                    : static_cast<uint64_t>(std::time(nullptr)) * 20ULL;
    clock.InitTickBase(tickBase, 20);

    world.onChange = [&](const char* op, const Obj& o) {
        ledger.Append(op, o);
        if (hasDb) {
            if (op[0] == 'd') db.DeleteObject(o.id);
            else db.UpsertObject(o);
        }
    };

    HttpServer http;
    http.SetStaticDir(cfg.wwwDir);
    RegisterWorldModule(http, world, clock);
    RegisterCultivationModule(http, db, clock);
    RegisterPetModule(http, db, clock);
    RegisterBuildingModule(http, db, clock);
    RegisterMapModule(http, db, clock);
    RegisterAssetModule(http, db);
    RegisterEntityModule(http, db, clock);
    RegisterCharacterModule(http, db);
    RegisterModelModule(http, db, clock);
    RegisterAiMcpModule(http, db);
    std::jthread deletionSweeper = RegisterAccountModule(http, db);  // 栈逆序：先停线程再析构 db
    std::fprintf(stderr, "[boot] xyzt-fds-game-backend up, port %d, www=%s, ledger=%s, db=%s\n",
                 cfg.port, cfg.wwwDir.c_str(), cfg.ledgerFile.c_str(), hasDb ? "on" : "off");
    return http.Run(cfg.port);
}
