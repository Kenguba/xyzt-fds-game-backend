#include "net/HttpServer.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <thread>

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

void HttpServer::Route(const std::string& method, const std::string& path, bool prefix, Handler h) {
    routes_.push_back({method, path, prefix, std::move(h)});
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
            e.h(fd, r);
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
