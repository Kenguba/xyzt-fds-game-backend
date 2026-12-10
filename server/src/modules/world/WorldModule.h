// modules/world/WorldModule.h — 世界模块（模块层）
//
// 模块 1：坐标与时间。只负责把 HTTP 请求翻译成对 World 的操作，
// 不碰网络细节、不写 SQL、不管落账 — 那些都是别的层的事。
#pragma once

class HttpServer;
class World;
class ServerClock;

void RegisterWorldModule(HttpServer& http, World& world, ServerClock& clock);
