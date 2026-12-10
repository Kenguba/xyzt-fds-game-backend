// modules/account/AccountModule.h — 账号模块（模块层）
//
// 接口形状与旧竞速服务一致（前端跨域调 api 域）：注册/登录/登出/资料/
// 战绩/搜索/管理员/内部写入。只翻译 HTTP ↔ Database，不写 SQL。
// DB 未连时账号接口一律 503（fail-closed），不降级放行。
#pragma once

class HttpServer;
class Database;

void RegisterAccountModule(HttpServer& http, Database& db);
