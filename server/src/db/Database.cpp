#include "db/Database.h"

#include <libpq-fe.h>

#include <cstdio>
#include <fstream>
#include <sstream>

Database::~Database() { if (conn_) PQfinish(conn_); }

std::string Database::LastError() const {
    return conn_ ? PQerrorMessage(conn_) : "not connected";
}

bool Database::Connect(const std::string& connInfo) {
    if (connInfo.empty()) return false;
    conn_ = PQconnectdb(connInfo.c_str());
    if (!conn_ || PQstatus(conn_) != CONNECTION_OK) {
        std::fprintf(stderr, "[db] connect failed: %s", LastError().c_str());
        if (conn_) { PQfinish(conn_); conn_ = nullptr; }
        return false;
    }
    std::fprintf(stderr, "[db] connected: %s\n", PQdb(conn_));
    return true;
}

bool Database::ApplySchema(const std::string& schemaPath) {
    if (!conn_) return false;
    std::ifstream f(schemaPath);
    if (!f) { std::fprintf(stderr, "[db] schema file not found: %s\n", schemaPath.c_str()); return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    PGresult* r = PQexec(conn_, ss.str().c_str());
    bool ok = r && (PQresultStatus(r) == PGRES_COMMAND_OK || PQresultStatus(r) == PGRES_TUPLES_OK);
    if (!ok) std::fprintf(stderr, "[db] apply schema failed: %s", LastError().c_str());
    if (r) PQclear(r);
    return ok;
}

static std::string D(double v) { char b[40]; std::snprintf(b, sizeof(b), "%.6f", v); return b; }

bool Database::LoadObjects(std::vector<Obj>& out) {
    if (!conn_) return false;
    PGresult* r = PQexec(conn_,
        "SELECT id,type,x,y,z,rot,scale,state,t FROM world_objects ORDER BY id");
    if (!r || PQresultStatus(r) != PGRES_TUPLES_OK) {
        std::fprintf(stderr, "[db] load objects failed: %s", LastError().c_str());
        if (r) PQclear(r);
        return false;
    }
    int n = PQntuples(r);
    for (int i = 0; i < n; ++i) {
        Obj o;
        o.id = std::atol(PQgetvalue(r, i, 0));
        o.type = PQgetvalue(r, i, 1);
        o.x = std::atof(PQgetvalue(r, i, 2));
        o.y = std::atof(PQgetvalue(r, i, 3));
        o.z = std::atof(PQgetvalue(r, i, 4));
        o.rot = std::atof(PQgetvalue(r, i, 5));
        o.scale = std::atof(PQgetvalue(r, i, 6));
        o.state = PQgetvalue(r, i, 7);
        o.t = std::atof(PQgetvalue(r, i, 8));
        out.push_back(o);
    }
    PQclear(r);
    return true;
}

bool Database::UpsertObject(const Obj& o) {
    if (!conn_) return false;
    std::string id = std::to_string(o.id), x = D(o.x), y = D(o.y), z = D(o.z),
                rot = D(o.rot), sc = D(o.scale), t = D(o.t);
    const char* vals[9] = {id.c_str(), o.type.c_str(), x.c_str(), y.c_str(), z.c_str(),
                           rot.c_str(), sc.c_str(), o.state.c_str(), t.c_str()};
    PGresult* r = PQexecParams(conn_,
        "INSERT INTO world_objects(id,type,x,y,z,rot,scale,state,t) "
        "VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9) "
        "ON CONFLICT (id) DO UPDATE SET type=EXCLUDED.type,x=EXCLUDED.x,y=EXCLUDED.y,"
        "z=EXCLUDED.z,rot=EXCLUDED.rot,scale=EXCLUDED.scale,state=EXCLUDED.state,"
        "t=EXCLUDED.t,updated_at=now()",
        9, nullptr, vals, nullptr, nullptr, 0);
    bool ok = r && PQresultStatus(r) == PGRES_COMMAND_OK;
    if (!ok) std::fprintf(stderr, "[db] upsert failed: %s", LastError().c_str());
    if (r) PQclear(r);
    return ok;
}

bool Database::DeleteObject(long id) {
    if (!conn_) return false;
    std::string s = std::to_string(id);
    const char* vals[1] = {s.c_str()};
    PGresult* r = PQexecParams(conn_, "DELETE FROM world_objects WHERE id=$1",
                               1, nullptr, vals, nullptr, nullptr, 0);
    bool ok = r && PQresultStatus(r) == PGRES_COMMAND_OK;
    if (r) PQclear(r);
    return ok;
}
