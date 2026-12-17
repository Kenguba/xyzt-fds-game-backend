#include "net/HttpServer.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>

#include "util/Crypto.h"
#include "util/Json.h"

static bool SendAll(int fd, std::string_view data) {
    while (!data.empty()) {
        ssize_t n = ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data.remove_prefix((size_t)n);
    }
    return true;
}

void HttpReplyEx(int fd,int c,const char* ct,const std::string& b,std::string_view ex){
  const char* rs=c==200?"OK":c==204?"No Content":c==304?"Not Modified":c==400?"Bad Request":
    c==401?"Unauthorized":c==403?"Forbidden":c==404?"Not Found":c==408?"Request Timeout":
    c==409?"Conflict":c==413?"Payload Too Large":c==429?"Too Many Requests":
    c==500?"Internal Server Error":c==503?"Service Unavailable":"OK";
  char h[768];
  int n=std::snprintf(h,sizeof(h),"HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
    "Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, POST, PUT, PATCH, DELETE, OPTIONS\r\n"
    "Access-Control-Allow-Headers: Authorization, Content-Type, X-Service-Token, If-None-Match\r\n"
    "Access-Control-Expose-Headers: ETag\r\nAccess-Control-Max-Age: 86400\r\n%.*sConnection: close\r\n\r\n",
    c,rs,ct,b.size(),(int)ex.size(),ex.data());
  SendAll(fd,{h,(size_t)n});
  if(c!=304&&!b.empty())SendAll(fd,b);
}
void HttpReply(int fd,int c,const char* ct,const std::string& b){HttpReplyEx(fd,c,ct,b,"");}
bool HttpStreamFile(int fd,const std::string& p,const char* ct,std::string_view ex,uint64_t maxB){
  std::ifstream f(p,std::ios::binary|std::ios::ate);
  if(!f)return false;
  auto sz=(uint64_t)f.tellg();
  if(!sz||sz>maxB)return false;
  f.seekg(0);
  timeval tv{30,0};::setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
  char h[768];
  int n=std::snprintf(h,sizeof(h),"HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %llu\r\n"
    "Access-Control-Allow-Origin: *\r\nAccess-Control-Expose-Headers: ETag\r\n%.*sConnection: close\r\n\r\n",
    ct,(unsigned long long)sz,(int)ex.size(),ex.data());
  if(!SendAll(fd,{h,(size_t)n}))return true;
  char buf[65536];
  while(f){f.read(buf,sizeof(buf));auto g=f.gcount();if(g>0&&!SendAll(fd,{buf,(size_t)g}))return true;}
  return true;
}

static std::string ReadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void HttpServer::Route(const std::string& method, const std::string& path, bool prefix, Handler h,
                       Policy policy) {
    routes_.push_back({method, path, {}, prefix, std::move(h), policy});
}

void HttpServer::RouteSuffix(const std::string& method, const std::string& prefixPath,
                       const std::string& suffix, Handler h, Policy policy) {
    routes_.push_back({method, prefixPath, suffix, true, std::move(h), policy});
}

bool HttpServer::MatchPath(const RouteEntry& e, const std::string& path) {
    if (!e.suffix.empty()) {
        return path.size() > e.path.size() + e.suffix.size() &&
               path.rfind(e.path, 0) == 0 &&
               path.compare(path.size() - e.suffix.size(), e.suffix.size(), e.suffix) == 0;
    }
    return e.prefix ? (path.rfind(e.path, 0) == 0) : (path == e.path);
}

const HttpServer::Handler* HttpServer::MatchRouteForTest(const std::string& method,
                                                         const std::string& path) const {
    for (const auto& e : routes_) {
        if (MatchPath(e, path) && (e.method.empty() || e.method == method)) return &e.h;
    }
    return nullptr;
}

// ---- 中间件：鉴权 / 限流 / 校验统一在进接口前处理，通过才放行 ----
// 服务令牌：环境变量注入，未配置 fail-closed 全拒；常量时间比较。
static bool ServiceOk(const Request& r) {
    const char* env = std::getenv("XYZTD_SERVICE_TOKEN");
    return env && *env && crypto::ConstTimeEqual(r.Header("X-Service-Token"), env);
}

// 限流键：默认 TCP 对端；带有效服务令牌的可信转发（竞速服务），或对端为
// 回环/内网时才认 XFF：自右剥离可信代理段（隧道/nginx 追加），首个非可信段为真实 IP。
static bool TrustedPeer(const std::string& ip) {
    if (ip == "127.0.0.1" || ip == "::1") return true;
    unsigned a = 0, b = 0;
    if (std::sscanf(ip.c_str(), "%u.%u.", &a, &b) != 2) return false;
    return a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168);
}
std::string ClientIpOf(const Request& r) {
    if (ServiceOk(r) || TrustedPeer(r.peerIp)) {
        std::string xff = r.Header("X-Forwarded-For");
        while (!xff.empty()) {
            size_t comma = xff.rfind(',');
            std::string seg = comma == std::string::npos ? xff : xff.substr(comma + 1);
            size_t b = seg.find_first_not_of(" \t"), e = seg.find_last_not_of(" \t");
            std::string ip = b == std::string::npos ? "" : seg.substr(b, e - b + 1);
            if (ip.rfind("::ffff:", 0) == 0) ip.erase(0, 7);
            if (!ip.empty() && !TrustedPeer(ip)) return ip;
            if (comma == std::string::npos) { if (!ip.empty()) return ip; break; }
            xff.erase(comma);
        }
    }
    return r.peerIp.empty() ? "unknown" : r.peerIp;
}

// IP 限流（滑动窗口，纯内存）：按 bucket 独立分桶防跨桶驱逐——凭据 20/分，search 60/分。
static bool RateOk(char bucket, const std::string& ip, long long now, size_t limit) {
    static std::mutex mu;
    static std::map<char, std::map<std::string, std::deque<long long>>> buckets;
    std::lock_guard<std::mutex> g(mu);
    auto& hits = buckets[bucket];
    if (hits.size() >= 5000 && !hits.count(ip)) {  // 桶内上限 5000：清过期，仍满驱逐桶内最老
        for (auto it = hits.begin(); it != hits.end();)
            it = it->second.empty() || now - it->second.back() > 60 ? hits.erase(it) : std::next(it);
        while (hits.size() >= 5000) {
            auto old = hits.begin();
            for (auto it = hits.begin(); it != hits.end(); ++it)
                if (it->second.back() < old->second.back()) old = it;
            hits.erase(old);
        }
    }
    auto& q = hits[ip];
    while (!q.empty() && now - q.front() >= 60) q.pop_front();
    if (q.size() >= limit) return false;
    q.push_back(now);
    return true;
}

// 明文密码检测：只看顶层键名（account="password" 等合法值不误杀）。
static bool HasPlaintextPasswordKey(const std::string& body) {
    bool bad = false;
    FlatJson::Parse(body, [&](std::string_view k, std::string_view, bool) {
        if (k == "password" || k == "old_password" || k == "new_password") bad = true;
    });
    return bad;
}

// search 的 q 解码后长度上限 64 字节，防大 LIKE 扫描拖库。
static bool SearchQueryOk(const std::string& query) {
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        std::string_view part(query.data() + pos,
                              (amp == std::string::npos ? query.size() : amp) - pos);
        if (part.rfind("q=", 0) == 0) {
            size_t decoded = 0;
            for (size_t i = 2; i < part.size(); ++i, ++decoded)
                if (part[i] == '%' && i + 2 < part.size()) i += 2;
            return decoded <= 64;
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return true;
}

// 中间件总入口：位掩码逐关检查，任一不过回错误响应、接口不执行。
static bool Middleware(int fd, const Request& r, Policy policy) {
    long long now = (long long)std::time(nullptr);
    if (policy & Policy::Service) {  // 世界写接口 + 内部接口：只认服务令牌
        if (!ServiceOk(r)) {
            HttpReply(fd, 401, "application/json", "{\"error\":\"bad service token\"}");
            return false;
        }
    }
    if (policy & Policy::Credential) {  // 注册/登录/注销/改密：IP 限流 + 只收 RSA 密文
        if (!RateOk('c', ClientIpOf(r), now, 20)) {
            HttpReply(fd, 429, "application/json",
                      "{\"error\":\"too many attempts, try later\"}");
            return false;
        }
        if (HasPlaintextPasswordKey(r.body)) {
            HttpReply(fd, 400, "application/json",
                      "{\"error\":\"plaintext password not accepted, use *_enc\"}");
            return false;
        }
    }
    if (policy & Policy::RateLimit) {  // 通用 IP 限流（如 search 防拖库）
        if (!RateOk('r', ClientIpOf(r), now, 60)) {
            HttpReply(fd, 429, "application/json",
                      "{\"error\":\"too many requests, try later\"}");
            return false;
        }
    }
    if (policy & Policy::ReadPull) {  // 只读拉取（坐标/manifest/blob）：600/分，独立桶
        if (!RateOk('g', ClientIpOf(r), now, 600)) {
            HttpReply(fd, 429, "application/json",
                      "{\"error\":\"too many requests, try later\"}");
            return false;
        }
    }
    if (policy & Policy::Search) {
        if (!SearchQueryOk(r.query)) {
            HttpReply(fd, 400, "application/json", "{\"error\":\"q too long (max 64)\"}");
            return false;
        }
    }
    return true;
}

// 解析请求头块：拒 Transfer-Encoding 与重复且不等的 Content-Length（防走私）。
static bool ParseHeaders(std::string_view head, Request& r) {
    size_t pos = head.find("\r\n");
    if (pos == std::string_view::npos) return true;
    pos += 2;
    while (pos < head.size()) {
        size_t eol = head.find("\r\n", pos);
        std::string_view line = head.substr(pos, eol == std::string_view::npos ? eol : eol - pos);
        size_t colon = line.find(':');
        if (colon != std::string_view::npos && colon > 0) {
            std::string name(line.substr(0, colon));
            for (auto& c : name) c = (char)std::tolower((unsigned char)c);
            if (name == "transfer-encoding") return false;
            std::string_view val = line.substr(colon + 1);
            size_t b = val.find_first_not_of(" \t");
            size_t e = val.find_last_not_of(" \t\r");
            std::string v = b == std::string_view::npos ? std::string()
                                                        : std::string(val.substr(b, e - b + 1));
            if (name == "content-length") {
                auto it = r.headers.find(name);
                if (it != r.headers.end() && it->second != v) return false;
            }
            r.headers[std::move(name)] = std::move(v);
        }
        if (eol == std::string_view::npos) break;
        pos = eol + 2;
    }
    return true;
}

void HttpServer::HandleConn(int fd) {
    struct ConnGuard {  // 连接计数 RAII 递减（Run 已递增并查上限）
        HttpServer* s;
        ~ConnGuard() { s->activeConns_--; }
    } guard{this};
    timeval stv{10, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
    // 资源关：整请求 15 秒总超时（防慢速滴灌占线），头段上限 16KiB，体上限 1MiB。
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    std::string req;
    char buf[8192];
    size_t headerEnd = std::string::npos;
    size_t contentLen = 0;
    Request r;
    auto fail = [&](int code, const char* msg) {
        timeval qtv{0, 200000};  // 408/413/400 短发送超时 200ms，不拖占连接槽
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &qtv, sizeof(qtv));
        HttpReply(fd, code, "application/json", std::string("{\"error\":\"") + msg + "\"}");
        ::close(fd);
    };
    while (true) {
        if (headerEnd != std::string::npos && req.size() - (headerEnd + 4) >= contentLen) break;
        long long remainMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 deadline - std::chrono::steady_clock::now()).count();
        if (remainMs <= 0) { fail(408, "request timeout"); return; }
        timeval tv{(time_t)(remainMs / 1000), (suseconds_t)(remainMs % 1000 * 1000)};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) { fail(408, "request timeout"); return; }
        if (n <= 0) { ::close(fd); return; }
        req.append(buf, (size_t)n);
        if (headerEnd == std::string::npos) {
            headerEnd = req.find("\r\n\r\n");
            if (headerEnd == std::string::npos) {
                if (req.size() > 16384) { fail(413, "headers too large"); return; }
                continue;
            }
            if (headerEnd > 16384) { fail(413, "headers too large"); return; }
            if (!ParseHeaders(std::string_view(req.data(), headerEnd), r)) { fail(400, "bad headers"); return; }
            // Content-Length 严格纯数字解析：非法 400，超 1MiB 立回 413（不读体、不溢出）
            std::string cl = r.Header("Content-Length");
            for (char c : cl) {
                if (c < '0' || c > '9') { fail(400, "bad content-length"); return; }
                contentLen = contentLen * 10 + (size_t)(c - '0');
                if (contentLen > (1u << 20)) { fail(413, "body too large (max 1MB)"); return; }
            }
        }
    }

    sockaddr_in peer{};
    socklen_t plen = sizeof(peer);
    if (::getpeername(fd, (sockaddr*)&peer, &plen) == 0) {
        char ip[INET_ADDRSTRLEN];
        if (::inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip))) r.peerIp = ip;
    }
    r.body = req.size() > headerEnd + 4 ? req.substr(headerEnd + 4, contentLen) : "";
    size_t sp1 = req.find(' ');
    size_t sp2 = sp1 == std::string::npos ? sp1 : req.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) { ::close(fd); return; }
    r.method = req.substr(0, sp1);
    r.path = req.substr(sp1 + 1, sp2 - sp1 - 1);
    size_t q = r.path.find('?');
    if (q != std::string::npos) { r.query = r.path.substr(q + 1); r.path = r.path.substr(0, q); }

    if (r.method == "OPTIONS") {  // CORS 预检（前端跨域 api 域）
        HttpReply(fd, 204, "text/plain", "");
        ::close(fd);
        return;
    }

    for (auto& e : routes_) {
        if (MatchPath(e, r.path) && (e.method.empty() || e.method == r.method)) {
            if (Middleware(fd, r, e.policy)) e.h(fd, r);
            ::close(fd);
            return;
        }
    }
    if (r.method == "GET" && !staticDir_.empty() && r.path.find("..") == std::string::npos) {
        std::string rel; const char* ct = nullptr;
        if (r.path == "/" || r.path == "/index.html" || r.path == "/home" || r.path == "/home.html") { rel = "/pages/index.html"; ct = "text/html; charset=utf-8"; }
        else if (r.path == "/game" || r.path == "/game.html") { rel = "/pages/game.html"; ct = "text/html; charset=utf-8"; }
        else if (r.path == "/map" || r.path == "/map.html") { rel = "/pages/map.html"; ct = "text/html; charset=utf-8"; }
        else if (r.path == "/characters" || r.path == "/characters.html" || r.path == "/models" || r.path == "/models.html") { rel = "/pages/characters.html"; ct = "text/html; charset=utf-8"; }
        else if (r.path == "/actions" || r.path == "/actions.html") { rel = "/pages/actions.html"; ct = "text/html; charset=utf-8"; }
        else if (r.path == "/unlock" || r.path == "/unlock.html") { rel = "/pages/unlock.html"; ct = "text/html; charset=utf-8"; }
        else if (r.path.starts_with("/models/jsd/") && r.path.ends_with(".jsd")) { rel = r.path; ct = "application/javascript; charset=utf-8"; }
        else if (r.path.starts_with("/sky/") && r.path.ends_with(".js")) { rel = r.path; ct = "application/javascript; charset=utf-8"; }
        else if (r.path.starts_with("/sky/") && r.path.ends_with(".css")) { rel = r.path; ct = "text/css; charset=utf-8"; }
        else if (r.path.starts_with("/shared/") && r.path.ends_with(".js")) { rel = r.path; ct = "application/javascript; charset=utf-8"; }
        else if (r.path.starts_with("/zones/") && r.path.ends_with(".js")) { rel = r.path; ct = "application/javascript; charset=utf-8"; }
        else if (r.path.starts_with("/textures/")) { rel = r.path; ct = r.path.ends_with(".png") ? "image/png" : r.path.ends_with(".webp") ? "image/webp" : r.path.ends_with(".jpg") ? "image/jpeg" : r.path.ends_with(".ktx2") ? "image/ktx2" : nullptr; }
        if (ct) {
            std::string body = ReadFile(staticDir_ + rel);
            if (body.empty()) HttpReply(fd, 404, "text/plain", "not found");
            else HttpReply(fd, 200, ct, body);
        } else {
            HttpReply(fd, 404, "application/json", "{\"error\":\"not found\"}");
        }
    } else {
        HttpReply(fd, 404, "application/json", "{\"error\":\"not found\"}");
    }
    ::close(fd);
}

int HttpServer::Run(int port) {
    int srv = ::socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    ::setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((uint16_t)port);
    if (::bind(srv, (sockaddr*)&addr, sizeof(addr)) != 0) { std::perror("bind"); return 1; }
    if (::listen(srv, 64) != 0) { std::perror("listen"); return 1; }
    std::fprintf(stderr, "[http] listening on :%d\n", port);
    while (true) {
        int fd = ::accept(srv, nullptr, nullptr);
        if (fd < 0) continue;
        auto quickBusy = [](int cfd) {
            timeval tv{0, 200000};
            ::setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            HttpReply(cfd, 503, "application/json", "{\"error\":\"server busy\"}");
            ::close(cfd);
        };
        if (activeConns_.fetch_add(1) >= 128) {  // 连接上限 128：超限 503 不建线程
            activeConns_--;
            quickBusy(fd);
            continue;
        }
        try {
            std::thread(&HttpServer::HandleConn, this, fd).detach();
        } catch (const std::system_error&) {  // 线程耗尽不崩进程
            activeConns_--;
            quickBusy(fd);
        }
    }
}
