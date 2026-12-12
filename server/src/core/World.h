// core/World.h — 世界状态（核心层）
//
// 内存里维护当前世界（物体集合 + id 索引 + 下一个 id）。
// 实时读写走内存（快）；每次变更通过回调向外落账（账本 + 数据库快照），
// 本类不关心落到哪 — 持久化由装配层（main）接线。
#pragma once
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "core/Object.h"

class World {
public:
    // 变更回调：op = "put"（建/改）或 "del"（删）；在锁内触发，保证落账顺序与状态一致
    std::function<void(const char* op, const Obj&)> onChange;

    std::vector<Obj> Snapshot();                 // 全部物体（拷贝，线程安全）
    bool Get(long id, Obj& out);
    void PutSilent(Obj o);                       // 只入内存不触发回调（重放/加载用）
    Obj Create(Obj o, double now);               // 分配 id + 盖时间章 + 触发回调
    // 锁内原子改：mutate 在副本上修改并校验，返回 false 放弃；1 成功 / 0 无此 id / -1 校验失败
    int Update(long id, const std::function<bool(Obj&)>& mutate, double now, Obj& out);
    bool Erase(long id, double now, Obj& removed);  // 删并触发回调
    size_t Size();

private:
    std::mutex mu_;
    std::vector<Obj> objs_;
    std::unordered_map<long, size_t> index_;  // id -> objs_ 下标
    long nextId_ = 1;
    void RebuildIndex();
};
