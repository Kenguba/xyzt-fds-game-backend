#pragma once
class HttpServer;
class Database;
class ServerClock;
void RegisterModelModule(HttpServer& http, Database& db, ServerClock& clock);
