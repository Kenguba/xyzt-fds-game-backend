#include "net/HttpServer.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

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

static bool SendAll(int fd, std::string_view data) {
    while (!data.empty()) {
        ssize_t n = ::send(fd, data.data(), data.size(), 0);
        if (n <= 0) return false;
        data.remove_prefix((size_t)n);
    }
    return true;
}

void HttpReply(int fd, int code, const char* contentType, const std::string& body) {
    const char* reason = code == 200 ? "OK" : code == 204 ? "No Content" :
        code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" :
        code == 403 ? "Forbidden" : code == 404 ? "Not Found" :
        code == 409 ? "Conflict" : code == 429 ? "Too Many Requests" :
        code == 500 ? "Internal Server Error" :
        code == 503 ? "Service Unavailable" : "OK";
    char head[512];
    int hn = std::snprintf(head, sizeof(head),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET, POST, DELETE, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Authorization, Content-Type, X-Service-Token\r\n"
        "Access-Control-Max-Age: 86400\r\nConnection: close\r\n\r\n",
        code, reason, contentType, body.size());
    SendAll(fd, std::string_view(head, (size_t)hn));
    SendAll(fd, body);
}

static std::string ReadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void HttpServer::Route(const std::string& method, const std::string& path, bool prefix, Handler h,
                       Policy policy) {
    routes_.push_back({method, path, prefix, std::move(h), policy});
}

// ---- 中间件：鉴权 / 限流 / 校验统一在进接口前处理，通过才放行 ----
// 服务令牌：环境变量注入，未配置 fail-closed 全拒；常量时间比较。
static bool ServiceOk(const Request& r) {
    const char* env = std::getenv("XYZTD_SERVICE_TOKEN");
    return env && *env && crypto::ConstTimeEqual(r.Header("X-Service-Token"), env);
}

// 限流键：默认 TCP 对端；带有效服务令牌的可信转发（竞速服务）才认
// X-Forwarded-For 首段真实 IP，公网直连伪造该头无效。
static std::string ClientIp(const Request& r) {
    if (ServiceOk(r)) {
        std::string xff = r.Header("X-Forwarded-For");
        size_t comma = xff.find(',');
        std::string first = xff.substr(0, comma);
        size_t b = first.find_first_not_of(" \t"), e = first.find_last_not_of(" \t");
        if (b != std::string::npos) return first.substr(b, e - b + 1);
    }
    return r.peerIp.empty() ? "unknown" : r.peerIp;
}

// 凭据接口 IP 限流：同 IP 60 秒内最多 20 次注册/登录（滑动窗口，纯内存）。
static bool CredentialRateOk(const std::string& ip, long long now) {
    static std::mutex mu;
    static std::map<std::string, std::deque<long long>> hits;
    std::lock_guard<std::mutex> g(mu);
    if (hits.size() > 10000)  // 防海量 IP 撑爆内存：清过期
        for (auto it = hits.begin(); it != hits.end();)
            it = it->second.empty() || now - it->second.back() > 60 ? hits.erase(it) : std::next(it);
    auto& q = hits[ip];
    while (!q.empty() && now - q.front() >= 60) q.pop_front();
    if (q.size() >= 20) return false;
    q.push_back(now);
    return true;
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

// 中间件总入口：返回 true 放行；false 已回错误响应，接口不执行。
static bool Middleware(int fd, const Request& r, Policy policy) {
    switch (policy) {
        case Policy::Public: return true;
        case Policy::Service:  // 世界写接口 + 内部接口：只认服务令牌
            if (ServiceOk(r)) return true;
            HttpReply(fd, 401, "application/json", "{\"error\":\"bad service token\"}");
            return false;
        case Policy::Credential:  // 注册/登录：IP 限流 + 只收 RSA 密文
            if (!CredentialRateOk(ClientIp(r), (long long)std::time(nullptr))) {
                HttpReply(fd, 429, "application/json",
                          "{\"error\":\"too many attempts, try later\"}");
                return false;
            }
            if (r.body.find("\"password\"") != std::string::npos) {
                HttpReply(fd, 400, "application/json",
                          "{\"error\":\"plaintext password not accepted, use password_enc\"}");
                return false;
            }
            return true;
        case Policy::Search:
            if (SearchQueryOk(r.query)) return true;
            HttpReply(fd, 400, "application/json", "{\"error\":\"q too long (max 64)\"}");
            return false;
    }
    return true;
}

// 解析请求头块（请求行之后）：头名转小写存入 map，值去首尾空白；重复头后者覆盖。
static void ParseHeaders(std::string_view head, Request& r) {
    size_t pos = head.find("\r\n");
    if (pos == std::string_view::npos) return;
    pos += 2;
    while (pos < head.size()) {
        size_t eol = head.find("\r\n", pos);
        std::string_view line = head.substr(pos, eol == std::string_view::npos ? eol : eol - pos);
        size_t colon = line.find(':');
        if (colon != std::string_view::npos && colon > 0) {
            std::string name(line.substr(0, colon));
            for (auto& c : name) c = (char)std::tolower((unsigned char)c);
            std::string_view val = line.substr(colon + 1);
            size_t b = val.find_first_not_of(" \t");
            size_t e = val.find_last_not_of(" \t\r");
            r.headers[std::move(name)] =
                b == std::string_view::npos ? std::string() : std::string(val.substr(b, e - b + 1));
        }
        if (eol == std::string_view::npos) break;
        pos = eol + 2;
    }
}

void HttpServer::HandleConn(int fd) {
    timeval tv{10, 0};  // 收发超时 10 秒，防慢连接占线程
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    std::string req;
    char buf[8192];
    size_t headerEnd = std::string::npos;
    size_t contentLen = 0;
    Request r;
    while (req.size() < (1u << 20)) {  // 请求上限 1MB
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) { ::close(fd); return; }
        req.append(buf, (size_t)n);
        if (headerEnd == std::string::npos) {
            headerEnd = req.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                ParseHeaders(std::string_view(req.data(), headerEnd), r);
                contentLen = (size_t)std::strtoul(r.Header("Content-Length").c_str(), nullptr, 10);
            }
        }
        if (headerEnd != std::string::npos && req.size() >= headerEnd + 4 + contentLen) break;
    }
    if (headerEnd == std::string::npos) { ::close(fd); return; }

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
        bool pathOk = e.prefix ? (r.path.rfind(e.path, 0) == 0) : (r.path == e.path);
        if (pathOk && (e.method.empty() || e.method == r.method)) {
            if (Middleware(fd, r, e.policy)) e.h(fd, r);
            ::close(fd);
            return;
        }
    }
    if (r.method == "GET" && (r.path == "/" || r.path == "/index.html") && !staticDir_.empty()) {
        std::string html = ReadFile(staticDir_ + "/index.html");
        if (html.empty()) HttpReply(fd, 404, "text/plain", "index.html not found");
        else HttpReply(fd, 200, "text/html; charset=utf-8", html);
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
        std::thread(&HttpServer::HandleConn, this, fd).detach();
    }
}
