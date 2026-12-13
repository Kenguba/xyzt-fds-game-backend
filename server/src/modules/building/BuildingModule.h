// modules/building/BuildingModule.h — 建筑模块路由与 DbRole::Meta 持久化装配（Batch 3A）
#pragma once

class Database;
class HttpServer;
class ServerClock;

void RegisterBuildingModule(HttpServer& http, Database& db, ServerClock& clock);
