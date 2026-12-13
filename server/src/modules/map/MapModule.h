// modules/map/MapModule.h — 地图/DiffBlob v2/块通信路由装配（Batch 3B）
#pragma once
class Database; class HttpServer; class ServerClock;
void RegisterMapModule(HttpServer& http, Database& db, ServerClock& clock);
