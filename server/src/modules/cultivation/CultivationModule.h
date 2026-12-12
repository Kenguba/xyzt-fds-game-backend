// modules/cultivation/CultivationModule.h — 养成 24 倍结算模块（DbRole::Save）
#pragma once

class HttpServer;
class Database;
class ServerClock;

void RegisterCultivationModule(HttpServer& http, Database& db, ServerClock& clock);
