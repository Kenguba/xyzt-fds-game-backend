// db/Database.h — 数据层（PostgreSQL）
//
// 全后端只有这一层碰数据库：业务模块只认 Obj 结构体，不写 SQL。
// 以后换数据库（或换语言重写）只换这一层 — 接口不变，上层无感。
// 写法：全部走 PQexecParams 参数化查询（防注入 + 免手工转义）。
#pragma once
#include <string>
#include <vector>

#include "core/Object.h"

struct pg_conn;
typedef struct pg_conn PGconn;

class Database {
public:
    ~Database();
    bool Connect(const std::string& connInfo);   // 失败只降级（账本模式），不退出
    bool Connected() const { return conn_ != nullptr; }
    bool ApplySchema(const std::string& schemaPath);  // 执行 db/schema.sql（幂等）
    bool LoadObjects(std::vector<Obj>& out);     // 启动时把当前世界快照读进内存
    bool UpsertObject(const Obj& o);             // 建/改后同步快照
    bool DeleteObject(long id);
    std::string LastError() const;

private:
    PGconn* conn_ = nullptr;
};
