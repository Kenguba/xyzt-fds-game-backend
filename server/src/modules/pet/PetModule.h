// modules/pet/PetModule.h — 宠物模块（owner_uid 绑定，DbRole::Save，零跨库 JOIN）
#pragma once

class HttpServer;
class Database;
class ServerClock;

void RegisterPetModule(HttpServer& http, Database& db, ServerClock& clock);
