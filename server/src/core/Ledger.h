// core/Ledger.h — 事件账本（核心层）
//
// 账本即真相：每一次变更追加一行（一行一个 JSON），永不改旧行。
// 它记的是「发生过什么」（历史/审计/回放），与数据库的「当前快照」分工。
#pragma once
#include <string>

#include "core/Object.h"

class World;  // 重放时往 World 里灌

class Ledger {
public:
    explicit Ledger(std::string path) : path_(std::move(path)) {}
    void Append(const char* op, const Obj& o);   // op: "put" / "del"；调用方已保证线程安全时序
    long Replay(World& world);                   // 启动重放，返回恢复的物体数
    const std::string& Path() const { return path_; }

private:
    std::string path_;
};
