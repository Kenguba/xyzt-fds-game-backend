// net/HttpServer.h — HTTP 接入层
//
// 只管网络与 HTTP 协议本身：监听、收请求、拆请求行与请求头、回响应。
// 不懂任何业务 — 业务模块通过 Register 注册路由（method + 路径）。
// 每个连接一个线程（当前阶段够用；高并发改造走事件循环，接口不变）。
#pragma once
#include <atomic>
#include <cctype>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

// 中间件策略（位掩码，可叠加）：路由注册时声明，请求进接口前统一处理，通过才放行。
// 例：Policy::Search | Policy::RateLimit = 长度校验 + IP 限流同时生效。
enum Policy : uint32_t { Public = 0, Service = 1, Credential = 2, Search = 4, RateLimit = 8, ReadPull = 16 };
inline Policy operator|(Policy a, Policy b) { return (Policy)((uint32_t)a | (uint32_t)b); }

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
void HttpReplyEx(int fd,int c,const char* ct,const std::string& b,std::string_view ex);
bool HttpStreamFile(int fd,const std::string& p,const char* ct,std::string_view ex,uint64_t maxB=16777216ULL);
// 限流/锁定键用的真实客户端 IP：可信转发（有效服务令牌）才认 X-Forwarded-For 首段。
std::string ClientIpOf(const Request& r);

class HttpServer {
public:
    using Handler = std::function<void(int fd, const Request&)>;
    void Route(const std::string& method, const std::string& path, bool prefix, Handler h,
               Policy policy = Policy::Public);
    // 前缀+后缀路由（如 "/api/users/" + "/results"）：不匹配后缀时自动穿透给同前缀其他模块
    void RouteSuffix(const std::string& method, const std::string& prefixPath, const std::string& suffix,
               Handler h, Policy policy = Policy::Public);
    void SetStaticDir(std::string dir) { staticDir_ = std::move(dir); }
    // 路由匹配辅助（供连接处理与单测共用）
    const Handler* MatchRouteForTest(const std::string& method, const std::string& path) const;
    int Run(int port);  // 阻塞运行

private:
    struct RouteEntry { std::string method, path, suffix; bool prefix; Handler h; Policy policy; };
    static bool MatchPath(const RouteEntry& e, const std::string& path);
    std::vector<RouteEntry> routes_;
    std::string staticDir_;
    std::atomic<int> activeConns_{0};  // 并发连接上限 128，超限 503（防线程/fd 耗尽）
    void HandleConn(int fd);
};
