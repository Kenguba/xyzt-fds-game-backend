#include "net/HttpServer.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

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
    char head[256];
    int hn = std::snprintf(head, sizeof(head),
        "HTTP/1.1 %d OK\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n",
        code, contentType, body.size());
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

void HttpServer::HandleConn(int fd) {
    std::string req;
    char buf[8192];
    size_t headerEnd = std::string::npos;
    size_t contentLen = 0;
    while (req.size() < (1u << 20)) {  // 请求上限 1MB
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) { ::close(fd); return; }
        req.append(buf, (size_t)n);
        if (headerEnd == std::string::npos) {
            headerEnd = req.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                std::string_view head(req.data(), headerEnd);
                size_t p = head.find("Content-Length:");
                if (p != std::string_view::npos)
                    contentLen = (size_t)std::strtoul(std::string(head.substr(p + 15, 12)).c_str(), nullptr, 10);
            }
        }
        if (headerEnd != std::string::npos && req.size() >= headerEnd + 4 + contentLen) break;
    }
    if (headerEnd == std::string::npos) { ::close(fd); return; }

    Request r;
    r.body = req.size() > headerEnd + 4 ? req.substr(headerEnd + 4, contentLen) : "";
    size_t sp1 = req.find(' ');
    size_t sp2 = sp1 == std::string::npos ? sp1 : req.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) { ::close(fd); return; }
    r.method = req.substr(0, sp1);
    r.path = req.substr(sp1 + 1, sp2 - sp1 - 1);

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
