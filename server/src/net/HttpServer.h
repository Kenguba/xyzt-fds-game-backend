// net/HttpServer.h — HTTP 接入层
//
// 只管网络与 HTTP 协议本身：监听、收请求、拆请求行、回响应。
// 不懂任何业务 — 业务模块通过 Register 注册路由（method + 路径）。
// 每个连接一个线程（当前阶段够用；高并发改造走事件循环，接口不变）。
#pragma once
#include <functional>
#include <string>
#include <vector>

struct Request {
    std::string method;
    std::string path;
    std::string body;
};

void HttpReply(int fd, int code, const char* contentType, const std::string& body);

class HttpServer {
public:
    using Handler = std::function<void(int fd, const Request&)>;
    void Route(const std::string& method, const std::string& path, bool prefix, Handler h);
    void SetStaticDir(std::string dir) { staticDir_ = std::move(dir); }
    int Run(int port);  // 阻塞运行

private:
    struct RouteEntry { std::string method, path; bool prefix; Handler h; };
    std::vector<RouteEntry> routes_;
    std::string staticDir_;
    void HandleConn(int fd);
};
