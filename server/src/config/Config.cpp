#include "config/Config.h"

#include <cstdlib>
#include <fstream>

bool Config::Load(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        size_t b = line.find_first_not_of(" \t\r\n");
        if (b == std::string::npos || line[b] == '#') continue;
        size_t eq = line.find('=', b);
        if (eq == std::string::npos) continue;
        std::string key = line.substr(b, eq - b);
        size_t ke = key.find_last_not_of(" \t");
        if (ke != std::string::npos) key = key.substr(0, ke + 1);
        std::string val = line.substr(eq + 1);
        size_t vb = val.find_first_not_of(" \t");
        if (vb != std::string::npos) val = val.substr(vb);
        size_t e = val.find_last_not_of(" \t\r\n");
        if (e != std::string::npos) val = val.substr(0, e + 1);
        if (key == "port") port = std::atoi(val.c_str());
        else if (key == "www_dir") wwwDir = val;
        else if (key == "ledger_file") ledgerFile = val;
        else if (key == "schema_file") schemaFile = val;
        else if (key == "season_seconds") seasonSeconds = std::atof(val.c_str());
        else if (key == "pg_conninfo") pgConnInfo = val;
        else if (key == "pg_conninfo_account") pgConnInfoAccount = val;
        else if (key == "pg_conninfo_save") pgConnInfoSave = val;
        else if (key == "pg_conninfo_audit") pgConnInfoAudit = val;
        else if (key == "pg_conninfo_meta") pgConnInfoMeta = val;
    }
    if (const char* env = std::getenv("XYZTD_PG_CONNINFO")) pgConnInfo = env;
    if (const char* env = std::getenv("XYZTD_PG_CONNINFO_ACCOUNT")) pgConnInfoAccount = env;
    if (const char* env = std::getenv("XYZTD_PG_CONNINFO_SAVE")) pgConnInfoSave = env;
    if (const char* env = std::getenv("XYZTD_PG_CONNINFO_AUDIT")) pgConnInfoAudit = env;
    if (const char* env = std::getenv("XYZTD_PG_CONNINFO_META")) pgConnInfoMeta = env;
    return true;
}
