#include "db/DbRouter.h"

#include <libpq-fe.h>

#include <cstdio>
#include <unordered_map>

PgConnSlot::~PgConnSlot() {
    if (conn_) PQfinish(conn_);
}

bool PgConnSlot::Connect(const std::string& connInfo) {
    std::lock_guard<std::mutex> g(mu_);
    if (conn_) { PQfinish(conn_); conn_ = nullptr; }
    inTx_ = false;
    connInfo_ = connInfo;
    if (connInfo_.empty()) return false;
    conn_ = PQconnectdb(connInfo_.c_str());
    if (!conn_ || PQstatus(conn_) != CONNECTION_OK) {
        std::fprintf(stderr, "[db] connect failed: %s", conn_ ? PQerrorMessage(conn_) : "no conn\n");
        if (conn_) { PQfinish(conn_); conn_ = nullptr; }
        return false;
    }
    std::fprintf(stderr, "[db] connected: %s\n", PQdb(conn_));
    return true;
}

bool PgConnSlot::Connected() const {
    std::lock_guard<std::mutex> g(mu_);
    return conn_ != nullptr;
}

std::string PgConnSlot::LastError() const {
    std::lock_guard<std::mutex> g(mu_);
    return conn_ ? PQerrorMessage(conn_) : "not connected";
}

bool PgConnSlot::EnsureConn() {
    if (!conn_) return false;
    if (PQstatus(conn_) == CONNECTION_OK) return true;
    std::fprintf(stderr, "[db] connection lost, PQreset reconnect\n");
    PQreset(conn_);
    if (PQstatus(conn_) != CONNECTION_OK && !connInfo_.empty()) {
        PQfinish(conn_);
        conn_ = PQconnectdb(connInfo_.c_str());
    }
    inTx_ = false;
    return conn_ && PQstatus(conn_) == CONNECTION_OK;
}

bool PgConnSlot::BeginTx() {
    if (!ExecOk("BEGIN", {})) return false;
    inTx_ = true;
    return true;
}

int PgConnSlot::EndTx(int rc) {
    bool ok = ExecOk(rc == 1 ? "COMMIT" : "ROLLBACK", {});
    inTx_ = false;
    return (rc == 1 && !ok) ? -1 : rc;
}

PGresult* PgConnSlot::Query(const char* sql, const std::vector<std::string>& vals) {
    if (!conn_) return nullptr;
    std::vector<const char*> p;
    p.reserve(vals.size());
    for (const auto& v : vals) p.push_back(v.c_str());
    for (int attempt = 0; attempt < 2; ++attempt) {
        PGresult* r = PQexecParams(conn_, sql, static_cast<int>(p.size()), nullptr,
                                   p.empty() ? nullptr : p.data(), nullptr, nullptr, 0);
        ExecStatusType st = r ? PQresultStatus(r) : PGRES_FATAL_ERROR;
        if (st == PGRES_TUPLES_OK || st == PGRES_COMMAND_OK) return r;
        std::fprintf(stderr, "[db] query failed: %s", PQerrorMessage(conn_));
        if (r) PQclear(r);
        if (attempt == 0 && !inTx_ && PQstatus(conn_) != CONNECTION_OK &&
            PQtransactionStatus(conn_) != PQTRANS_INTRANS && EnsureConn())
            continue;
        return nullptr;
    }
    return nullptr;
}

bool PgConnSlot::ExecOk(const char* sql, const std::vector<std::string>& vals) {
    PGresult* r = Query(sql, vals);
    if (r) PQclear(r);
    return r != nullptr;
}

bool PgConnSlot::ExecRaw(const char* sql) {
    if (!EnsureConn()) return false;
    PGresult* r = PQexec(conn_, sql);
    bool ok = r && (PQresultStatus(r) == PGRES_COMMAND_OK || PQresultStatus(r) == PGRES_TUPLES_OK);
    if (!ok) std::fprintf(stderr, "[db] exec failed: %s", PQerrorMessage(conn_));
    if (r) PQclear(r);
    return ok;
}

void DbRouter::ConfigureTopologyForTest(const DbEndpoints& eps) {
    slots_.fill(nullptr);
    uniqueSlots_.clear();
    std::unordered_map<std::string, std::shared_ptr<PgConnSlot>> byConn;
    for (size_t i = 0; i < kRoleCount; ++i) {
        const std::string& ci = eps.For(static_cast<DbRole>(i));
        if (ci.empty()) continue;
        auto it = byConn.find(ci);
        if (it == byConn.end()) {
            auto slot = std::make_shared<PgConnSlot>();
            uniqueSlots_.push_back(slot);
            it = byConn.emplace(ci, std::move(slot)).first;
        }
        slots_[i] = it->second;
    }
}

bool DbRouter::Connect(const DbEndpoints& eps) {
    slots_.fill(nullptr);
    uniqueSlots_.clear();
    std::unordered_map<std::string, std::shared_ptr<PgConnSlot>> byConn;
    bool anyOk = false;
    for (size_t i = 0; i < kRoleCount; ++i) {
        const std::string& ci = eps.For(static_cast<DbRole>(i));
        if (ci.empty()) continue;
        auto it = byConn.find(ci);
        if (it == byConn.end()) {
            auto slot = std::make_shared<PgConnSlot>();
            if (slot->Connect(ci)) anyOk = true;
            uniqueSlots_.push_back(slot);
            it = byConn.emplace(ci, std::move(slot)).first;
        }
        slots_[i] = it->second;
    }
    return anyOk;
}

bool DbRouter::AnyConnected() const {
    for (const auto& s : uniqueSlots_) {
        if (s && s->Connected()) return true;
    }
    return false;
}

bool DbRouter::Connected(DbRole role) const {
    auto* s = Route(role);
    return s && s->Connected();
}
