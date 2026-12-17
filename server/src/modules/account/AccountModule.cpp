#include "modules/account/AccountModule.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iterator>
#include <map>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <string>

#include "db/Database.h"
#include "db/DbRouter.h"
#include <libpq-fe.h>
#include "modules/AuthHelper.h"
#include "net/HttpServer.h"
#include "util/Crypto.h"
#include "util/Json.h"

namespace {

void Reply(int fd, int code, const std::string& body) {
    HttpReply(fd, code, "application/json; charset=utf-8", body);
}
void Err(int fd, int code, const char* msg) {
    Reply(fd, code, std::string("{\"error\":\"") + msg + "\"}");
}
std::string Q(const std::string& s) { return "\"" + FlatJson::Escape(s) + "\""; }
struct PgRes {
    PGresult* r = nullptr;
    explicit PgRes(PGresult* p) : r(p) {}
    ~PgRes() { if (r) PQclear(r); }
    bool ok() const { return r && (PQresultStatus(r) == PGRES_TUPLES_OK || PQresultStatus(r) == PGRES_COMMAND_OK); }
    int rows() const { return r ? PQntuples(r) : 0; }
    std::string str(int row, int col) const { return (!r || PQgetisnull(r, row, col)) ? "" : std::string(PQgetvalue(r, row, col)); }
};
std::string QOrNull(const std::string& s) { return s.empty() ? "null" : Q(s); }

// 扁平 JSON body → 字段表（raw 原样保留，字符串用 Str 反转义）
struct Body {
    std::map<std::string, std::pair<std::string, bool>> f;  // key → (raw, isString)
    bool ok = false;
    explicit Body(const std::string& s) {
        ok = FlatJson::Parse(s, [&](std::string_view k, std::string_view v, bool isStr) {
            f[std::string(k)] = {std::string(v), isStr};
        });
    }
    bool Has(const char* k) const { return f.count(k) != 0; }
    std::string Str(const char* k) const {
        auto it = f.find(k);
        return it == f.end() || !it->second.second ? std::string() : FlatJson::Str(it->second.first);
    }
    double Num(const char* k, double dflt) const {
        auto it = f.find(k);
        return it == f.end() ? dflt : FlatJson::Num(it->second.first, dflt);
    }
    bool IsNull(const char* k) const {
        auto it = f.find(k);
        return it == f.end() || it->second.first == "null";
    }
};

// 取明文密码：只收 *_enc（RSA-OAEP-256 密文）；明文字段已由中间件拦截。
// 返回 0 成功 / 400 无密文或密文非法 / 503 私钥未就绪。绝不回退明文（防降级）。
int ResolvePassword(const Body& b, std::string& plain, const char* field = "password_enc") {
    if (!b.Has(field)) return 400;
    if (!crypto::RsaKey::Instance().Available()) return 503;
    return crypto::RsaKey::Instance().DecryptB64(b.Str(field), plain) ? 0 : 400;
}
// 明文密码 RAII 擦除：所有早退路径都不漏（析构 Wipe）。
struct WipeGuard {
    std::string& s;
    ~WipeGuard() { crypto::Wipe(s); }
};
// sex 严格解析：缺省 dflt；给了必须是整数 0/1/2（字符串/小数/越界一律非法）。
bool SexOf(const Body& b, int dflt, int& out) {
    auto it = b.f.find("sex");
    if (it == b.f.end()) { out = dflt; return true; }
    if (it->second.second || it->second.first.size() != 1 ||
        it->second.first[0] < '0' || it->second.first[0] > '2') return false;
    out = it->second.first[0] - '0';
    return true;
}
bool ValidAccountName(std::string_view acct) {
    if (acct.size() < 3 || acct.size() > 32) return false;
    for (char c : acct) if ((unsigned char)c <= ' ' || c == '"' || c == '\\') return false;
    return true;
}
bool ValidDeviceId(std::string_view d) {
    if (d.size() < 16 || d.size() > 128) return false;
    for (char c : d)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return false;
    return true;
}
// 登录锁定复合键：IP+账号（攻击者只能锁自己 IP 下的尝试，锁不死他人正常登录）。
std::string LockKey(const Request& r, const std::string& account) {
    return ClientIpOf(r) + '\0' + account;
}

// 登录限流（定版配套）：同 IP+账号连续失败 5 次锁定 5 分钟（复合键，防锁死他人）。
// 纯内存计数，进程重启清零（单实例可接受）；成功即清零；硬上限 10000 驱逐最老。
struct LoginLimiter {
    struct Entry { int fails = 0; long long lockUntil = 0, lastFail = 0; };
    std::mutex mu;
    std::map<std::string, Entry> m;
    long long lastSweep = 0;
    long long LockedFor(const std::string& key, long long now) {  // 剩余锁定秒数，0=未锁
        std::lock_guard<std::mutex> g(mu);
        auto it = m.find(key);
        return it != m.end() && it->second.lockUntil > now ? it->second.lockUntil - now : 0;
    }
    void Fail(const std::string& key, long long now) {
        std::lock_guard<std::mutex> g(mu);
        if (now - lastSweep >= 60) {  // 每分钟清过期，不每次全扫
            lastSweep = now;
            for (auto it = m.begin(); it != m.end();)
                it = it->second.lockUntil <= now && now - it->second.lastFail > 900
                         ? m.erase(it) : std::next(it);
        }
        if (!m.count(key))
            while (m.size() >= 10000) {  // 硬上限：驱逐最老条目，内存有界
                auto oldest = m.begin();
                for (auto it = m.begin(); it != m.end(); ++it)
                    if (it->second.lastFail < oldest->second.lastFail) oldest = it;
                m.erase(oldest);
            }
        Entry& e = m[key];
        if (now - e.lastFail > 900 && e.lockUntil <= now) e.fails = 0;  // 久未失败重新计数
        e.lastFail = now;
        if (++e.fails >= 5) { e.lockUntil = now + 300; e.fails = 0; }
    }
    void Clear(const std::string& key) {
        std::lock_guard<std::mutex> g(mu);
        m.erase(key);
    }
};
LoginLimiter& Limiter() { static LoginLimiter l; return l; }
bool CheckLocked(int fd, const std::string& key, long long now) {
    if (long long wait = Limiter().LockedFor(key, now)) {
        Reply(fd, 429, "{\"error\":\"too many attempts, try later\",\"retry_after\":" +
                       std::to_string(wait) + "}");
        return true;
    }
    return false;
}

using auth::BearerToken;
int Auth(Database& db, const Request& r, AccountRecord& out) { return auth::Authenticate(db, r, out); }

std::string ResultsJson(const std::vector<RaceResult>& rs) {
    std::string out = "[";
    for (size_t i = 0; i < rs.size(); ++i) {
        const RaceResult& x = rs[i];
        char prog[40];
        std::snprintf(prog, sizeof(prog), "%.6f", x.progress);
        if (i) out += ',';
        out += "{\"race_id\":" + x.raceIdJson +
               ",\"rank\":" + std::to_string(x.rank) +
               ",\"laps_done\":" + std::to_string(x.lapsDone) +
               ",\"progress\":" + prog +
               ",\"finish_time_ms\":" + (x.hasFinish ? std::to_string(x.finishTimeMs) : "null") +
               ",\"collisions\":" + std::to_string(x.collisions) +
               ",\"created_at\":" + std::to_string(x.createdAt) + "}";
    }
    return out + "]";
}

// query string 取值并 URL 解码（%XX 与 +）
std::string QueryParam(const std::string& query, const char* key) {
    std::string want = std::string(key) + "=";
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        std::string part = query.substr(pos, amp == std::string::npos ? amp : amp - pos);
        if (part.rfind(want, 0) == 0) {
            std::string v = part.substr(want.size()), out;
            for (size_t i = 0; i < v.size(); ++i) {
                if (v[i] == '+') out += ' ';
                else if (v[i] == '%' && i + 2 < v.size()) {
                    auto hv = [](char c) {
                        return c >= '0' && c <= '9' ? c - '0' :
                               c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                               c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                    };
                    int hi = hv(v[i + 1]), lo = hv(v[i + 2]);
                    if (hi >= 0 && lo >= 0) { out += (char)(hi * 16 + lo); i += 2; }
                    else out += v[i];
                } else out += v[i];
            }
            return out;
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return {};
}

}  // namespace

std::jthread RegisterAccountModule(HttpServer& http, Database& db) {
    // 恒时防枚举假哈希：启动预热一次，不在请求锁内跑 Argon2，避免满载返空破坏恒时
    static const std::string kDummy = crypto::HashPassword("dummy-password-for-timing");
    // 注销满期处理：启动先扫一次，之后每分钟扫；只逻辑删除，不物理删行。
    // jthread：main 栈逆序先停线程再析构 db。
    std::jthread sweeper([&db](std::stop_token stop) {
        std::mutex mu;
        std::condition_variable_any cv;
        std::unique_lock<std::mutex> lock(mu);
        while (!stop.stop_requested()) {
            lock.unlock();
            if (db.Connected()) db.FinalizeDueAccountDeletions();
            lock.lock();
            cv.wait_for(lock, stop, std::chrono::seconds(60), [] { return false; });
        }
    });
    http.Route("GET", "/api/ping", false, [](int fd, const Request&) {
        Reply(fd, 200, "{\"ok\":true}");
    });

    // 前端加密公钥：由私钥导出 SPKI；私钥未就绪 503，前端报错且不回退明文
    http.Route("GET", "/api/pubkey", false, [](int fd, const Request&) {
        std::string spki = crypto::RsaKey::Instance().SpkiB64();
        if (spki.empty()) return Err(fd, 503, "encryption unavailable");
        Reply(fd, 200, "{\"alg\":\"RSA-OAEP-256\",\"spki\":" + Q(spki) + "}");
    });

    http.Route("POST", "/api/register", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        Body b(r.body);
        std::string account = b.Str("account"), password, nickname = b.Str("nickname");
        WipeGuard wipe{password};
        if (int rc = ResolvePassword(b, password))
            return Err(fd, rc, rc == 503 ? "encryption unavailable" : "bad password_enc");
        int sex = 0;
        if (!b.ok || !ValidAccountName(account) ||
            password.size() < 6 || password.size() > 256 || !SexOf(b, 0, sex))
            return Err(fd, 400, "account 3-32 chars, password 6-256 chars, sex 0/1/2");
        if (nickname.empty()) nickname = account;
        if (nickname.find('\0') != std::string::npos) return Err(fd, 400, "invalid nickname");
        if (nickname.size() > 128) {  // 按 UTF-8 边界截断，不切碎多字节字
            nickname = nickname.substr(0, 128);
            while (!nickname.empty() && ((unsigned char)nickname.back() & 0xC0) == 0x80)
                nickname.pop_back();
            if (!nickname.empty() && (unsigned char)nickname.back() >= 0xC0) nickname.pop_back();
        }
        bool busy = false;
        std::string hash = crypto::HashPassword(password, &busy);  // Argon2id 加盐
        if (busy) return Err(fd, 503, "server busy, try later");
        if (hash.empty()) return Err(fd, 500, "hash unavailable");
        AccountRecord a;
        int rc = db.RegisterAccount(account, nickname, hash, sex, a);
        if (rc == 0) return Err(fd, 409, "account exists");
        if (rc < 0) return Err(fd, 500, "db error");
        Reply(fd, 200, "{\"uid\":" + std::to_string(a.uid) + ",\"account\":" + Q(a.account) +
                       ",\"nickname\":" + Q(a.nickname) + ",\"sex\":" + std::to_string(a.sex) + "}");
    }, Policy::Credential);

    http.Route("POST", "/api/login", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        Body b(r.body);
        std::string account = b.Str("account"), password;
        WipeGuard wipe{password};
        std::string lockKey = LockKey(r, account);
        long long now = (long long)std::time(nullptr);
        if (CheckLocked(fd, lockKey, now)) return;
        if (int rc = ResolvePassword(b, password)) {
            if (rc == 400) Limiter().Fail(lockKey, now);  // 密文非法也计失败，防解密试探
            return Err(fd, rc == 503 ? 503 : 401,
                       rc == 503 ? "encryption unavailable" : "bad account or password");
        }
        AccountRecord a;
        // 账号不存在与密码错同为 401 且同样跑一遍 Argon2id，不泄漏账号是否存在
        bool found = b.ok && db.FindAccountByName(account, a);
        bool busy = false;
        bool pwOk = crypto::VerifyPassword(password, found ? a.passHash : kDummy, &busy);
        if (busy) return Err(fd, 503, "server busy, try later");  // 忙不计锁定
        if (!found || !pwOk) {
            Limiter().Fail(lockKey, now);
            return Err(fd, 401, "bad account or password");
        }
        if (a.isGuest != 0) {
            Limiter().Fail(lockKey, now);
            return Err(fd, 403, "guest password login disabled");
        }
        Limiter().Clear(lockKey);
        bool deletionCancelled = false;
        if (a.status == 2) {  // 7 天冷静期内登录即取消注销；满期先逻辑注销再拒登
            int crc = db.CancelAccountDeletion(a.uid);
            if (crc < 0) return Err(fd, 500, "db error");
            if (crc == 0) {  // 0 行：或满期，或并发登录已抢先取消——复查再定
                AccountRecord cur;
                if (!db.FindAccountByUid(a.uid, cur)) return Err(fd, 500, "db error");
                if (cur.status == 1) return Err(fd, 403, "account banned");
                if (cur.status != 0) {
                    db.FinalizeDueAccountDeletions();
                    return Err(fd, 403, "account deleted");
                }
                a = cur;  // 已被并发登录救回，继续签发会话
            }
            a.status = 0;
            a.deleteRequestedAt = 0;
            deletionCancelled = true;
        }
        if (a.status != 0)
            return Err(fd, 403, a.status == 3 ? "account deleted" : "account banned");
        // 旧 pbkdf2（或低参数 Argon2id）登录成功自动重哈希写回；失败不挡登录，下次再试
        if (crypto::NeedsRehash(a.passHash)) {
            std::string hash = crypto::HashPassword(password);
            if (!hash.empty() && db.UpdatePassHash(a.uid, hash)) a.passHash = std::move(hash);
        }
        std::string token = crypto::RandomToken();
        long long expires = (long long)std::time(nullptr) + 30LL * 24 * 3600;  // 30 天
        int src = token.empty() ? -1 : db.CreateSession(crypto::Sha256Hex(token), a.uid, expires, a.passHash);
        if (src == 0) return Err(fd, 401, "account state changed, retry login");
        if (src < 0) return Err(fd, 500, "db error");
        db.TouchLastLogin(a.uid);
        Reply(fd, 200, "{\"token\":" + Q(token) + ",\"uid\":" + std::to_string(a.uid) +
                       ",\"nickname\":" + Q(a.nickname) +
                       ",\"deletion_cancelled\":" + (deletionCancelled ? "true" : "false") + "}");
    }, Policy::Credential);

    // 游客自动建号/识别登录：IP+设备哈希优先匹配，IP 变化按设备哈希找回；
    // 默认密码 123456（走 Argon2id 哈希落库，不存明文），禁止走 /api/login 密码登录。
    http.Route("POST", "/api/guest", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        Body b(r.body);
        std::string devId = b.Str("device_id"), pw;
        WipeGuard wipe{pw};
        if (!b.ok || !ValidDeviceId(devId)) return Err(fd, 400, "invalid device_id");
        if (b.Has("password_enc")) {
            if (int rc = ResolvePassword(b, pw))
                return Err(fd, rc, rc == 503 ? "encryption unavailable" : "bad password_enc");
            if (pw != "123456") return Err(fd, 400, "invalid guest password");
        } else {
            pw = "123456";
        }
        std::string devHash = crypto::Sha256Hex("xyzt_guest_dev_v1:" + devId);
        std::string ipDevHash = crypto::Sha256Hex("xyzt_guest_ip_dev_v1:" + ClientIpOf(r) + ":" + devId);
        AccountRecord a;
        bool created = false;
        bool found = db.FindGuestByIpDevice(ipDevHash, a);
        if (!found && db.FindGuestByDevice(devHash, a)) {
            found = true;
            db.UpdateGuestIpDeviceHash(a.uid, ipDevHash);
        }
        if (!found) {
            bool busy = false;
            std::string hash = crypto::HashPassword(pw, &busy);
            if (busy) return Err(fd, 503, "server busy, try later");
            if (hash.empty()) return Err(fd, 500, "hash unavailable");
            for (int attempt = 0; attempt < 5; ++attempt) {
                uint8_t rb[6];
                if (!crypto::RandomBytes(rb, sizeof(rb))) return Err(fd, 500, "rng unavailable");
                std::string suffix = crypto::Hex(rb, sizeof(rb));
                int rc = db.RegisterGuestAccount("guest_" + suffix, "游客_" + suffix.substr(0, 6),
                                                 hash, devHash, ipDevHash, a);
                if (rc == 1) { created = true; found = true; break; }
                if (rc < 0) return Err(fd, 500, "db error");
                if (db.FindGuestByDevice(devHash, a)) { found = true; break; }
            }
            if (!found) return Err(fd, 500, "guest allocation failed");
        }
        bool deletionCancelled = false;
        if (a.status == 2) {
            int crc = db.CancelAccountDeletion(a.uid);
            if (crc < 0) return Err(fd, 500, "db error");
            if (crc == 0) {
                AccountRecord cur;
                if (!db.FindAccountByUid(a.uid, cur)) return Err(fd, 500, "db error");
                if (cur.status == 1) return Err(fd, 403, "account banned");
                if (cur.status != 0) { db.FinalizeDueAccountDeletions(); return Err(fd, 403, "account deleted"); }
                a = cur;
            }
            a.status = 0; deletionCancelled = true;
        }
        if (a.status != 0) return Err(fd, 403, a.status == 3 ? "account deleted" : "account banned");
        std::string token = crypto::RandomToken();
        long long expires = (long long)std::time(nullptr) + 30LL * 24 * 3600;
        int src = token.empty() ? -1 : db.CreateSession(crypto::Sha256Hex(token), a.uid, expires, a.passHash);
        if (src <= 0) return Err(fd, src == 0 ? 401 : 500, src == 0 ? "retry guest login" : "db error");
        db.TouchLastLogin(a.uid);
        Reply(fd, 200, "{\"token\":" + Q(token) + ",\"uid\":" + std::to_string(a.uid) +
                       ",\"account\":" + Q(a.account) + ",\"nickname\":" + Q(a.nickname) +
                       ",\"is_guest\":true,\"created\":" + (created ? "true" : "false") +
                       ",\"deletion_cancelled\":" + (deletionCancelled ? "true" : "false") + "}");
    }, Policy::Credential);

    http.Route("POST", "/api/logout", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord a;
        if (int rc = Auth(db, r, a)) return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        db.DeleteSession(crypto::Sha256Hex(BearerToken(r)));
        Reply(fd, 200, "{\"ok\":true}");
    });


    // 自助注销：Bearer 令牌 + 重输密码（RSA 密文），过 Credential 中间件限流/拒明文。
    // ken 定版：7 天冷静期，期内登录取消；满期全部逻辑删除，绝不物理删除。
    http.Route("POST", "/api/account/delete", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord a;
        if (int rc = Auth(db, r, a))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        if (a.isAdmin) return Err(fd, 403, "admin cannot self-delete");
        long long now = (long long)std::time(nullptr);
        std::string lockKey = LockKey(r, a.account);
        if (CheckLocked(fd, lockKey, now)) return;  // 与登录同一复合键锁定，防令牌被盗爆破
        Body b(r.body);
        std::string password;
        WipeGuard wipe{password};
        if (int rc = ResolvePassword(b, password)) {
            if (rc == 400) Limiter().Fail(lockKey, now);  // 密文非法也计失败
            return Err(fd, rc, rc == 503 ? "encryption unavailable" : "bad password_enc");
        }
        bool busy = false;
        bool pwOk = b.ok && crypto::VerifyPassword(password, a.passHash, &busy);
        if (busy) return Err(fd, 503, "server busy, try later");  // 忙不计锁定
        if (!pwOk) {
            Limiter().Fail(lockKey, now);
            return Err(fd, 401, "bad password");
        }
        long long requestedAt = 0;
        int drc = db.RequestAccountDeletion(a.uid, requestedAt);
        if (drc == 0) return Err(fd, 409, "account state changed");
        if (drc < 0) return Err(fd, 500, "db error");
        Limiter().Clear(lockKey);
        now = requestedAt;  // 响应时间戳用 PG 时钟，与库内一致
        Reply(fd, 200, "{\"ok\":true,\"uid\":" + std::to_string(a.uid) +
                       ",\"status\":2,\"cooling_days\":7,\"logical_delete\":true" +
                       ",\"delete_requested_at\":" + std::to_string(now) +
                       ",\"deletion_effective_at\":" + std::to_string(now + 7LL * 24 * 3600) + "}");
    }, Policy::Credential);

    // 自助改密：Bearer + 旧密码密文 + 新密码密文，过 Credential 中间件；
    // 验旧失败计锁定；成功换 Argon2id 哈希并撤销其余会话（保留当前令牌）。
    http.Route("POST", "/api/password", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord a;
        if (int rc = Auth(db, r, a))
            return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        long long now = (long long)std::time(nullptr);
        std::string lockKey = LockKey(r, a.account);
        if (CheckLocked(fd, lockKey, now)) return;
        Body b(r.body);
        std::string oldPw, newPw;
        WipeGuard wipeOld{oldPw}, wipeNew{newPw};
        int rcOld = ResolvePassword(b, oldPw, "old_password_enc");
        int rcNew = rcOld ? 0 : ResolvePassword(b, newPw, "new_password_enc");
        if (rcOld || rcNew) {
            int rc = rcOld ? rcOld : rcNew;
            if (rc == 400) Limiter().Fail(lockKey, now);  // 密文非法也计失败
            return Err(fd, rc, rc == 503 ? "encryption unavailable" : "bad password_enc");
        }
        std::string newAccount = b.Has("new_account") ? b.Str("new_account") : std::string();
        if (!b.ok || newPw.size() < 6 || newPw.size() > 256 ||
            (a.isGuest != 0 && newPw == "123456") ||
            (!newAccount.empty() && (a.isGuest == 0 || !ValidAccountName(newAccount))))
            return Err(fd, 400, "new password 6-256 chars");
        if (!newAccount.empty()) {
            AccountRecord dup;
            if (db.FindAccountByName(newAccount, dup) && dup.uid != a.uid)
                return Err(fd, 409, "account exists");
        }
        bool busy = false;
        bool pwOk = crypto::VerifyPassword(oldPw, a.passHash, &busy);
        if (busy) return Err(fd, 503, "server busy, try later");  // 忙不计锁定
        if (!pwOk) {
            Limiter().Fail(lockKey, now);
            return Err(fd, 401, "bad old password");
        }
        std::string hash = crypto::HashPassword(newPw, &busy);
        if (busy) return Err(fd, 503, "server busy, try later");
        if (hash.empty()) return Err(fd, 500, "hash unavailable");
        int crc = db.ChangePassword(a.uid, hash, crypto::Sha256Hex(BearerToken(r)), newAccount);
        if (crc == 0) return Err(fd, 409, "account state changed");
        if (crc < 0) return Err(fd, 500, "db error");
        Limiter().Clear(lockKey);
        Reply(fd, 200, "{\"ok\":true,\"uid\":" + std::to_string(a.uid) + ",\"is_guest\":false}");
    }, Policy::Credential);

    http.Route("GET", "/api/me", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord a;
        if (int rc = Auth(db, r, a)) return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        Reply(fd, 200, "{\"uid\":" + std::to_string(a.uid) + ",\"account\":" + Q(a.account) +
                       ",\"nickname\":" + Q(a.nickname) + ",\"sex\":" + std::to_string(a.sex) +
                       ",\"real_name\":" + QOrNull(a.realName) + ",\"phone\":" + QOrNull(a.phone) +
                       ",\"id_card_set\":" + (a.idCardSet ? "true" : "false") +
                       ",\"created_at\":" + std::to_string(a.createdAt) +
                       ",\"is_guest\":" + (a.isGuest ? "true" : "false") + ",\"is_admin\":" + std::to_string(a.isAdmin) + "}");
    });

    http.Route("POST", "/api/profile", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord a;
        if (int rc = Auth(db, r, a)) return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        Body b(r.body);
        if (!b.ok) return Err(fd, 400, "bad json");
        std::string nickname = b.Has("nickname") ? b.Str("nickname") : a.nickname;
        int sex = a.sex;
        if (nickname.empty() || nickname.size() > 128 ||
            nickname.find('\0') != std::string::npos || !SexOf(b, a.sex, sex))
            return Err(fd, 400, "nickname 1-128 bytes, sex 0/1/2");
        int prc = db.UpdateProfile(a.uid, nickname, sex);
        if (prc == 0) return Err(fd, 409, "account state changed");
        if (prc < 0) return Err(fd, 500, "db error");
        Reply(fd, 200, "{\"ok\":true,\"uid\":" + std::to_string(a.uid) +
                       ",\"nickname\":" + Q(nickname) + ",\"sex\":" + std::to_string(sex) + "}");
    });

    http.Route("GET", "/api/results/mine", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord a;
        if (int rc = Auth(db, r, a)) return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        std::vector<RaceResult> rs;
        if (!db.GetRaceResults(a.uid, rs)) return Err(fd, 500, "db error");
        Reply(fd, 200, "{\"results\":" + ResultsJson(rs) + "}");
    });

    http.Route("GET", "/api/search", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        std::string q = QueryParam(r.query, "q");
        std::vector<AccountRecord> users;
        if (!q.empty() && !db.SearchAccounts(q, users)) return Err(fd, 500, "db error");
        std::string out = "{\"users\":[";
        for (size_t i = 0; i < users.size(); ++i) {
            const AccountRecord& a = users[i];
            if (i) out += ',';
            out += "{\"uid\":" + std::to_string(a.uid) +
                   ",\"nickname\":" + Q(a.nickname) + ",\"sex\":" + std::to_string(a.sex) +
                   ",\"races\":" + std::to_string(a.races) + "}";  // 公开接口不暴露登录名 account
        }
        Reply(fd, 200, out + "]}");
    }, Policy::Search | Policy::RateLimit);  // 长度校验 + IP 限流叠加

    // GET /api/users/<uid>/results（前缀+后缀路由，不拦截 /api/users/<uid>/pets 等其他子路径）
    http.RouteSuffix("GET", "/api/users/", "/results", [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        const std::string prefix = "/api/users/", suffix = "/results";
        std::string idStr = r.path.substr(prefix.size(), r.path.size() - prefix.size() - suffix.size());
        char* end = nullptr;
        long long uid = std::strtoll(idStr.c_str(), &end, 10);
        if (!end || *end != '\0' || uid <= 0) return Err(fd, 404, "no such user");
        AccountRecord a;
        if (!db.FindAccountByUid(uid, a) || a.status >= 2) return Err(fd, 404, "no such user");
        std::vector<RaceResult> rs;
        if (!db.GetRaceResults(uid, rs)) return Err(fd, 500, "db error");
        Reply(fd, 200, "{\"user\":{\"uid\":" + std::to_string(a.uid) +
                       ",\"nickname\":" + Q(a.nickname) +
                       ",\"sex\":" + std::to_string(a.sex) + "},\"results\":" +
                       ResultsJson(rs) + "}");
    });

    http.Route("GET", "/api/admin/accounts", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = Auth(db, r, me)) return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        if (!me.isAdmin) return Err(fd, 403, "admin only");
        auto pageNum = [&](const char* k, long long dflt, long long& out) {
            std::string v = QueryParam(r.query, k);
            if (v.empty()) { out = dflt; return true; }
            out = 0;
            for (char c : v) {
                if (c < '0' || c > '9') return false;
                out = out * 10 + (c - '0');
                if (out > 1000000000LL) return false;
            }
            return true;
        };
        long long limit = 1000, offset = 0;
        if (!pageNum("limit", 1000, limit) || !pageNum("offset", 0, offset) ||
            limit < 1 || limit > 1000)
            return Err(fd, 400, "limit 1-1000, offset >=0");
        std::vector<AccountRecord> list;
        if (!db.ListAccounts(list, limit, offset)) return Err(fd, 500, "db error");
        std::string out = "{\"accounts\":[";
        for (size_t i = 0; i < list.size(); ++i) {
            const AccountRecord& a = list[i];
            if (i) out += ',';
            out += "{\"uid\":" + std::to_string(a.uid) + ",\"account\":" + Q(a.account) +
                   ",\"nickname\":" + Q(a.nickname) + ",\"sex\":" + std::to_string(a.sex) +
                   ",\"status\":" + std::to_string(a.status) +
                   ",\"is_admin\":" + std::to_string(a.isAdmin) +
                   ",\"created_at\":" + std::to_string(a.createdAt) +
                   ",\"last_login_at\":" +
                   (a.lastLoginAt ? std::to_string(a.lastLoginAt) : "null") +
                   ",\"delete_requested_at\":" +
                   (a.deleteRequestedAt ? std::to_string(a.deleteRequestedAt) : "null") +
                   ",\"deleted_at\":" +
                   (a.deletedAt ? std::to_string(a.deletedAt) : "null") + "}";
        }
        Reply(fd, 200, out + "]}");
    });

    http.Route("POST", "/api/admin/ban", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        AccountRecord me;
        if (int rc = Auth(db, r, me)) return Err(fd, rc, rc == 403 ? "account unavailable" : "unauthorized");
        if (!me.isAdmin) return Err(fd, 403, "admin only");
        Body b(r.body);
        long long uid = (long long)b.Num("uid", 0);
        int status = (int)b.Num("status", -1);
        if (!b.ok || uid <= 0 || (status != 0 && status != 1))
            return Err(fd, 400, "uid and status 0/1 required");
        AccountRecord target;
        if (!db.FindAccountByUid(uid, target)) return Err(fd, 404, "no such user");
        if (target.status >= 2) return Err(fd, 409, "account deleting or deleted");
        if (status != 0 && target.isAdmin) return Err(fd, 403, "cannot ban admin");
        int brc = db.SetAccountStatus(uid, status);
        if (brc == 0) return Err(fd, 409, "account state changed");
        if (brc < 0) return Err(fd, 500, "db error");
        Reply(fd, 200, "{\"ok\":true}");
    });

    http.Route("POST", "/api/internal/results", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        Body b(r.body);
        double dUid = b.Num("uid", 0), dRank = b.Num("rank", 0), dLaps = b.Num("laps_done", 0),
               dProg = b.Num("progress", 0), dFin = b.Num("finish_time_ms", 0),
               dCol = b.Num("collisions", 0), dAt = b.Num("created_at", 0);
        if (!std::isfinite(dUid) || !std::isfinite(dRank) || !std::isfinite(dLaps) ||
            !std::isfinite(dProg) || !std::isfinite(dFin) || !std::isfinite(dCol) || !std::isfinite(dAt))
            return Err(fd, 400, "numeric fields must be finite");
        long long uid = (long long)dUid;
        if (!b.ok || uid <= 0 || !b.Has("race_id") || b.IsNull("race_id"))
            return Err(fd, 400, "uid and race_id required");
        AccountRecord a;
        if (!db.FindAccountByUid(uid, a) || a.status >= 2) return Err(fd, 404, "no such user");
        RaceResult x;
        auto it = b.f.find("race_id");
        if (it->second.second) {
            std::string rid = b.Str("race_id");
            if (rid.empty()) return Err(fd, 400, "race_id empty");
            x.raceIdJson = Q(rid);
        } else {
            double dRid = b.Num("race_id", 0);
            if (!std::isfinite(dRid)) return Err(fd, 400, "numeric fields must be finite");
            x.raceIdJson = std::to_string((long long)dRid);
        }
        x.rank = (int)dRank;
        x.lapsDone = (int)dLaps;
        x.progress = dProg;
        x.hasFinish = !b.IsNull("finish_time_ms");
        x.finishTimeMs = (long long)dFin;
        x.collisions = (int)dCol;
        x.createdAt = (long long)dAt;
        if (x.createdAt <= 0) x.createdAt = (long long)std::time(nullptr);
        int rrc = db.AddRaceResult(uid, x);
        if (rrc == 0) return Err(fd, 409, "account deleting or deleted");
        if (rrc < 0) return Err(fd, 500, "db error");
        Reply(fd, 200, "{\"ok\":true}");
    }, Policy::Service);

    http.Route("GET", "/api/internal/stats", false, [&db](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        long long accounts = 0, results = 0;
        if (!db.Stats(accounts, results)) return Err(fd, 500, "db error");
        Reply(fd, 200, "{\"accounts\":" + std::to_string(accounts) +
                       ",\"results\":" + std::to_string(results) + "}");
    }, Policy::Service);

    // Round 19: /home 卡片布局持久化 + 玩家背包/仓库后端存储（DbRole::Save，支持登录态与游客 account_id=0）
    auto resolveUid = [&db](const Request& r) -> long long {
        AccountRecord a;
        return (Auth(db, r, a) == 0 && a.uid > 0) ? a.uid : 0;
    };

    http.Route("GET", "/api/ui-layout", false, [&db, resolveUid](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        long long uid = resolveUid(r);
        std::string page = "home";
        if (auto qp = r.query.find("page="); qp != std::string::npos) {
            auto end = r.query.find('&', qp + 5);
            page = r.query.substr(qp + 5, end == std::string::npos ? std::string::npos : end - (qp + 5));
            if (page.empty() || page.size() > 32) page = "home";
        }
        auto* s = db.Router().Route(DbRole::Save, uid);
        if (!s || !s->Connected()) return Err(fd, 503, "save db unavailable");
        std::lock_guard<std::mutex> g(s->Mutex());
        std::string uidS = std::to_string(uid);
        PgRes res(s->Query(
            "SELECT layout_json::text, EXTRACT(EPOCH FROM updated_at)::bigint "
            "FROM player_ui_layouts WHERE account_id=$1::bigint AND page_key=$2",
            {uidS, page}));
        if (!res.ok()) return Reply(fd, 200, "{\"ok\":true,\"page\":" + Q(page) + ",\"layout\":null,\"source\":\"pending_migration\"}");
        if (res.rows() == 0) return Reply(fd, 200, "{\"ok\":true,\"page\":" + Q(page) + ",\"layout\":null}");
        Reply(fd, 200, "{\"ok\":true,\"uid\":" + uidS + ",\"page\":" + Q(page) +
                       ",\"layout\":" + res.str(0, 0) + ",\"updated_at\":" + res.str(0, 1) + "}");
    });

    http.Route("POST", "/api/ui-layout", false, [&db, resolveUid](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        long long uid = resolveUid(r);
        if (r.body.empty() || r.body.size() > 16384) return Err(fd, 400, "invalid layout payload");
        std::string page = "home";
        Body b(r.body);
        if (b.ok && b.Has("page") && !b.Str("page").empty() && b.Str("page").size() <= 32) page = b.Str("page");
        auto* s = db.Router().Route(DbRole::Save, uid);
        if (!s || !s->Connected()) return Err(fd, 503, "save db unavailable");
        std::lock_guard<std::mutex> g(s->Mutex());
        std::string uidS = std::to_string(uid);
        PgRes res(s->Query(
            "INSERT INTO player_ui_layouts(account_id,page_key,layout_json,updated_at) "
            "VALUES($1::bigint,$2,$3::jsonb,now()) "
            "ON CONFLICT(account_id,page_key) DO UPDATE SET layout_json=EXCLUDED.layout_json,updated_at=now()",
            {uidS, page, r.body}));
        if (!res.ok()) return Err(fd, 500, "save layout failed");
        Reply(fd, 200, "{\"ok\":true,\"uid\":" + uidS + ",\"page\":" + Q(page) + "}");
    });

    http.Route("GET", "/api/inventory", false, [&db, resolveUid](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        long long uid = resolveUid(r);
        auto* s = db.Router().Route(DbRole::Save, uid);
        if (!s || !s->Connected()) return Err(fd, 503, "save db unavailable");
        std::lock_guard<std::mutex> g(s->Mutex());
        std::string uidS = std::to_string(uid);
        PgRes res(s->Query(
            "SELECT storage_type,item_code,item_name,category,qty,meta::text "
            "FROM player_inventory WHERE account_id=$1::bigint AND qty>0 ORDER BY updated_at DESC,item_code",
            {uidS}));
        if (!res.ok()) return Reply(fd, 200, "{\"ok\":true,\"backpack\":[],\"warehouse\":[],\"source\":\"pending_migration\"}");
        std::string bp = "[", wh = "[";
        bool bpFirst = true, whFirst = true;
        for (int i = 0; i < res.rows(); ++i) {
            std::string st = res.str(i, 0);
            std::string item = "{\"item_code\":" + Q(res.str(i, 1)) +
                               ",\"item_name\":" + Q(res.str(i, 2)) +
                               ",\"category\":" + Q(res.str(i, 3)) +
                               ",\"qty\":" + res.str(i, 4) +
                               ",\"meta\":" + (res.str(i, 5).empty() ? "{}" : res.str(i, 5)) + "}";
            if (st == "warehouse") { if (!whFirst) wh += ","; wh += item; whFirst = false; }
            else { if (!bpFirst) bp += ","; bp += item; bpFirst = false; }
        }
        bp += "]"; wh += "]";
        Reply(fd, 200, "{\"ok\":true,\"uid\":" + uidS + ",\"backpack\":" + bp + ",\"warehouse\":" + wh + "}");
    });

    http.Route("POST", "/api/inventory/pickup", false, [&db, resolveUid](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        long long uid = resolveUid(r);
        Body b(r.body);
        if (!b.ok) return Err(fd, 400, "bad json");
        std::string code = b.Str("item_code"), name = b.Str("item_name"), cat = b.Has("category") ? b.Str("category") : "material";
        int qty = (int)b.Num("qty", 1);
        if (code.empty() || code.size() > 64 || name.empty() || name.size() > 128 || qty <= 0 || qty > 9999)
            return Err(fd, 400, "invalid item fields");
        auto* s = db.Router().Route(DbRole::Save, uid);
        if (!s || !s->Connected()) return Err(fd, 503, "save db unavailable");
        std::lock_guard<std::mutex> g(s->Mutex());
        std::string uidS = std::to_string(uid), qtyS = std::to_string(qty);
        PgRes res(s->Query(
            "INSERT INTO player_inventory(account_id,storage_type,item_code,item_name,category,qty,updated_at) "
            "VALUES($1::bigint,'backpack',$2,$3,$4,$5::int,now()) "
            "ON CONFLICT(account_id,storage_type,item_code) DO UPDATE "
            "SET qty=player_inventory.qty+EXCLUDED.qty,item_name=EXCLUDED.item_name,updated_at=now() "
            "RETURNING qty",
            {uidS, code, name, cat, qtyS}));
        if (!res.ok() || res.rows() == 0) return Err(fd, 500, "pickup save failed");
        Reply(fd, 200, "{\"ok\":true,\"item_code\":" + Q(code) + ",\"storage\":\"backpack\",\"qty\":" + res.str(0, 0) + "}");
    });

    http.Route("POST", "/api/inventory/transfer", false, [&db, resolveUid](int fd, const Request& r) {
        if (!db.Connected()) return Err(fd, 503, "db unavailable");
        long long uid = resolveUid(r);
        Body b(r.body);
        if (!b.ok) return Err(fd, 400, "bad json");
        std::string code = b.Str("item_code"), from = b.Str("from"), to = b.Str("to");
        int qty = (int)b.Num("qty", 1);
        if (code.empty() || code.size() > 64 || qty <= 0 || qty > 9999 ||
            (from != "backpack" && from != "warehouse") ||
            (to != "backpack" && to != "warehouse" && to != "discard") || from == to)
            return Err(fd, 400, "invalid transfer");
        auto* s = db.Router().Route(DbRole::Save, uid);
        if (!s || !s->Connected()) return Err(fd, 503, "save db unavailable");
        std::lock_guard<std::mutex> g(s->Mutex());
        std::string uidS = std::to_string(uid), qtyS = std::to_string(qty);
        PgRes dec(s->Query(
            "UPDATE player_inventory SET qty=qty-$4::int,updated_at=now() "
            "WHERE account_id=$1::bigint AND storage_type=$2 AND item_code=$3 AND qty>=$4::int "
            "RETURNING item_name,category,qty",
            {uidS, from, code, qtyS}));
        if (!dec.ok() || dec.rows() == 0) return Err(fd, 409, "insufficient qty");
        if (to != "discard") {
            PgRes inc(s->Query(
                "INSERT INTO player_inventory(account_id,storage_type,item_code,item_name,category,qty,updated_at) "
                "VALUES($1::bigint,$2,$3,$4,$5,$6::int,now()) "
                "ON CONFLICT(account_id,storage_type,item_code) DO UPDATE "
                "SET qty=player_inventory.qty+EXCLUDED.qty,updated_at=now()",
                {uidS, to, code, dec.str(0, 0), dec.str(0, 1), qtyS}));
            if (!inc.ok()) return Err(fd, 500, "transfer dest failed");
        }
        Reply(fd, 200, "{\"ok\":true,\"item_code\":" + Q(code) + ",\"from\":" + Q(from) +
                       ",\"to\":" + Q(to) + ",\"moved\":" + qtyS + ",\"from_left\":" + dec.str(0, 2) + "}");
    });

    return sweeper;
}
