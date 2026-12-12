// net/HttpServer.h — HTTP 接入层
//
// 只管网络与 HTTP 协议本身：监听、收请求、拆请求行与请求头、回响应。
// 不懂任何业务 — 业务模块通过 Register 注册路由（method + 路径）。
// 每个连接一个线程（当前阶段够用；高并发改造走事件循环，接口不变）。
#pragma once
#include <cctype>
#include <functional>
#include <map>
#include <string>
#include <vector>

// 中间件策略：路由注册时声明，请求进接口前由中间件统一处理，通过才放行。
enum class Policy { Public, Service, Credential, Search };

struct Request {
    std::string method;
    std::string peerIp;   // TCP 对端 IP（中间件限流键；可信转发时取 X-Forwarded-For）
    std::string path;   // 不含 query string
    std::string query;  // '?' 之后原文（未解码），无则为空
    std::string body;
    std::map<std::string, std::string> headers;  // 键为小写头名
    std::string Header(const std::string& name) const {  // 大小写不敏感
        std::string key = name;
        for (auto& c : key) c = (char)std::tolower((unsigned char)c);
        auto it = headers.find(key);
        return it == headers.end() ? std::string() : it->second;
    }
};

void HttpReply(int fd, int code, const char* contentType, const std::string& body);

class HttpServer {
public:
    using Handler = std::function<void(int fd, const Request&)>;
    void Route(const std::string& method, const std::string& path, bool prefix, Handler h,
               Policy policy = Policy::Public);
    void SetStaticDir(std::string dir) { staticDir_ = std::move(dir); }
    int Run(int port);  // 阻塞运行

private:
    struct RouteEntry { std::string method, path; bool prefix; Handler h; Policy policy; };
    std::vector<RouteEntry> routes_;
    std::string staticDir_;
    void HandleConn(int fd);
};
