#pragma once
class HttpServer;
class Database;
class ServerClock;
void RegisterEntityModule(HttpServer& http, Database& db, ServerClock& clock);
