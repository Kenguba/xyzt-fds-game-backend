// config/Config.h — 配置加载（基础设施层）
//
// 配置文件是简单的 key=value 文本（config/server.conf）。
// 敏感项（数据库连接串）可被环境变量 XYZTD_PG_CONNINFO 覆盖，
// 生产环境用环境变量注入，不把生产密码写进仓库。
#pragma once
#include <string>

struct Config {
    int port = 8080;
    std::string wwwDir = "../frontend";
    std::string ledgerFile = "data/ledger.log";
    std::string schemaFile = "../db/schema.sql";
    double seasonSeconds = 60.0;
    std::string pgConnInfo;  // libpq 默认连接串；为空 = 不连数据库（仅账本模式）
    // 分库 4A 角色独立连接串（留空自动回退 pgConnInfo，默认单库零额外连接）
    std::string pgConnInfoAccount;
    std::string pgConnInfoSave;
    std::string pgConnInfoAudit;
    std::string pgConnInfoMeta;

    // 从文件加载；文件不存在时用默认值。返回是否读到了文件。
    bool Load(const std::string& path);
};
