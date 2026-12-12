// db/DbRouter.h — 逻辑分库路由器（分库 4A：ARCHITECTURE.md §八）
//
// 按数据域（Account / Save / Audit / Meta）路由到独立 PgConnSlot；
// 连接串相同的角色自动复用同一物理连接槽（默认单库零额外连接，拆库仅改配置）。
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct pg_conn;
typedef struct pg_conn PGconn;
struct pg_result;
typedef struct pg_result PGresult;

enum class DbRole : uint8_t { Account = 0, Save = 1, Audit = 2, Meta = 3 };

struct DbEndpoints {
    std::string fallback;  // 未单独配置的角色统一回退到此连接串
    std::string account;
    std::string save;
    std::string audit;
    std::string meta;

    const std::string& For(DbRole role) const {
        const std::string* s = nullptr;
        switch (role) {
            case DbRole::Account: s = &account; break;
            case DbRole::Save:    s = &save; break;
            case DbRole::Audit:   s = &audit; break;
            case DbRole::Meta:    s = &meta; break;
        }
        return (s && !s->empty()) ? *s : fallback;
    }
};

class PgConnSlot {
public:
    ~PgConnSlot();
    PgConnSlot() = default;
    PgConnSlot(const PgConnSlot&) = delete;
    PgConnSlot& operator=(const PgConnSlot&) = delete;

    bool Connect(const std::string& connInfo);
    bool Connected() const;
    std::string LastError() const;
    const std::string& ConnInfo() const { return connInfo_; }
    std::mutex& Mutex() const { return mu_; }

    // 以下方法均须由调用方持有 Mutex() 后调用。
    bool EnsureConn();
    bool BeginTx();
    int EndTx(int rc);
    PGresult* Query(const char* sql, const std::vector<std::string>& vals);
    bool ExecOk(const char* sql, const std::vector<std::string>& vals);
    bool ExecRaw(const char* sql);

private:
    PGconn* conn_ = nullptr;
    std::string connInfo_;
    bool inTx_ = false;  // 事务中断线绝不重连重试（防 PQTRANS_UNKNOWN 半截提交）
    mutable std::mutex mu_;
};

class DbRouter {
public:
    static constexpr size_t kRoleCount = 4;

    // 按角色连接串去重并建连；所有角色都未配置或全部失败时返回 false。
    bool Connect(const DbEndpoints& eps);
    // 仅绑定路由拓扑（用于单测验证 conninfo 去重与角色映射，不发起真实网络连接）。
    void ConfigureTopologyForTest(const DbEndpoints& eps);

    bool AnyConnected() const;
    bool Connected(DbRole role) const;
    PgConnSlot* Route(DbRole role, uint64_t shardKey = 0) const {
        (void)shardKey;  // 4B 水平分片预留键，调用点零改动
        return slots_[static_cast<size_t>(role)].get();
    }
    const std::vector<std::shared_ptr<PgConnSlot>>& UniqueSlots() const { return uniqueSlots_; }
    bool SamePhysicalDb(DbRole a, DbRole b) const {
        return slots_[static_cast<size_t>(a)] == slots_[static_cast<size_t>(b)];
    }

private:
    std::array<std::shared_ptr<PgConnSlot>, kRoleCount> slots_{};
    std::vector<std::shared_ptr<PgConnSlot>> uniqueSlots_;
};
