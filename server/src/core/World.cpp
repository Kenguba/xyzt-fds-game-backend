#include "core/World.h"

void World::RebuildIndex() {
    index_.clear();
    for (size_t i = 0; i < objs_.size(); ++i) index_[objs_[i].id] = i;
}

std::vector<Obj> World::Snapshot() {
    std::lock_guard<std::mutex> lk(mu_);
    return objs_;
}

bool World::Get(long id, Obj& out) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = index_.find(id);
    if (it == index_.end()) return false;
    out = objs_[it->second];
    return true;
}

void World::PutSilent(Obj o) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = index_.find(o.id);
    if (it == index_.end()) { index_[o.id] = objs_.size(); objs_.push_back(o); }
    else objs_[it->second] = o;
    if (o.id >= nextId_) nextId_ = o.id + 1;
}

Obj World::Create(Obj o, double now) {
    std::lock_guard<std::mutex> lk(mu_);
    o.id = nextId_++;
    o.t = now;
    index_[o.id] = objs_.size();
    objs_.push_back(o);
    if (onChange) onChange("put", o);
    return o;
}

int World::Update(long id, const std::function<bool(Obj&)>& mutate, double now, Obj& out) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = index_.find(id);
    if (it == index_.end()) return 0;
    Obj copy = objs_[it->second];
    if (!mutate(copy)) return -1;
    copy.t = now;
    objs_[it->second] = copy;
    out = copy;
    if (onChange) onChange("put", copy);
    return 1;
}

bool World::Erase(long id, double now, Obj& removed) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = index_.find(id);
    if (it == index_.end()) return false;
    removed = objs_[it->second];
    removed.t = now;
    if (onChange) onChange("del", removed);
    objs_.erase(objs_.begin() + (long)it->second);
    RebuildIndex();
    return true;
}

size_t World::Size() {
    std::lock_guard<std::mutex> lk(mu_);
    return objs_.size();
}
