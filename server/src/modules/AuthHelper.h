// modules/AuthHelper.h — 跨模块复用 Bearer 令牌解析与账号鉴权（阶段 0 共用底座）
//
// 由 AccountModule 下沉：养成/宠物/建筑/地图模块共用同一鉴权口径，零重复实现。
#pragma once
#include <string>

#include "db/Database.h"
#include "net/HttpServer.h"
#include "util/Crypto.h"

namespace auth {

inline std::string BearerToken(const Request& r) {
    std::string h = r.Header("Authorization");
    constexpr std::string_view p = "Bearer ";
    return h.rfind(p, 0) == 0 ? h.substr(p.size()) : std::string();
}

// 鉴权：0 成功（out 已填）/ 401 无效或过期 / 403 封禁、注销冷静期或已逻辑注销
inline int Authenticate(Database& db, const Request& r, AccountRecord& out) {
    std::string token = BearerToken(r);
    long long uid = 0;
    if (token.empty() || !db.FindSessionUid(crypto::Sha256Hex(token), uid)) return 401;
    if (!db.FindAccountByUid(uid, out)) return 401;
    return out.status != 0 ? 403 : 0;
}

}  // namespace auth
