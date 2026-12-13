#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include "core/ChunkKey.h"
#include "core/SlotStorage.h"
#include "modules/building/BuildingIndex.h"
#include "util/Crypto.h"
#include "util/Json.h"
namespace xyzt::core {
using ll = long long; using ull = unsigned long long;
enum class EntityType : uint8_t { Building = 1, DynamicObj = 2, Brick = 3, RepairRef = 4, OverlapRef = 5 };
constexpr uint32_t kEntityFlagDamaged=1,kEntityFlagBuilding=2,kEntityFlagSeedOverride=4,kEntityFlagTombstone=8,kEntityFlagOccupyRef=16,kEntityFlagRepairing=32;
constexpr int64_t kMaxNormalSpanMm=256000,kMaxRecipeDurationTicks=1728000;
constexpr size_t kMaxRecipeMaterials=16,kMaxRecipeSteps=32;
inline bool ParseI64(std::string_view v, int64_t lo, int64_t hi, int64_t& o) noexcept { int64_t n = 0; return FlatJson::StrictInt64(v, n) && n >= lo && n <= hi && (o = n, true); }
inline bool PackBrickSlot(int32_t x, int32_t y, int32_t z, uint32_t& o) noexcept { return (x | y | z) >= 0 && x < 256 && y < 256 && z < 256 && (o = uint32_t(x) | (uint32_t(z) << 8) | (uint32_t(y) << 16), true); }
inline void UnpackBrickSlot(uint32_t s, int32_t& x, int32_t& y, int32_t& z) noexcept { x = int32_t(s & 255U); z = int32_t((s >> 8) & 255U); y = int32_t((s >> 16) & 255U); }
struct WorldEntityRow {
 int32_t map_id = 1; uint64_t chunk_key = 0; int64_t entity_id = 0; EntityType entity_type = EntityType::Building;
 int64_t parent_id = 0; uint32_t local_slot = 0; int32_t local_x_mm = 0, local_y_mm = 0, local_z_mm = 0, template_id = 0;
 uint8_t yaw_u8 = 0, scale_u8 = 100; uint32_t state_flags = 0; int16_t hp_permille = 1000;
 int64_t owner_uid = 0, epoch = 1, rev = 1; uint64_t updated_tick = 0; std::string meta_json = "{}";
};
struct RepairMaterialSpec { int32_t item_id = 0, qty = 0; };
struct RepairStepSpec { std::string op; int16_t target_hp = 1000; int32_t delay_ticks = 0; };
struct RepairRecipe {
 int64_t recipe_id = 0; int32_t template_id = 0, version = 1, duration_ticks = 20;
 std::vector<RepairMaterialSpec> materials; std::vector<RepairStepSpec> steps;
 std::string canonical_json, sha256;
};
inline WorldEntityRow SlotToWorldEntity(int32_t mid, uint64_t ck, const StoredSlot& s, int64_t eid) {
 uint8_t ly = 0, gx = 0, gz = 0; int8_t fl = 0; UnpackLocalSlot(s.rec.local_slot, ly, fl, gx, gz);
 char b[160]; snprintf(b, sizeof(b), "{\"v\":1,\"src\":\"world_slots\",\"flags_u8\":%u,\"anchor_chunk\":%llu,\"anchor_slot\":%u,\"span\":[%u,%u,%u]}", s.rec.flags_u8, (ull)s.anchor_chunk_key, s.anchor_local_slot, s.span_x, s.span_z, s.span_y);
 int32_t cs = int32_t(kSlotCellSizeMm);
 return {mid, ck, eid, EntityType::Building, 0, s.rec.local_slot, gx * cs, fl * cs, gz * cs, s.rec.template_id, s.rec.yaw_u8, s.rec.scale_u8, ((s.rec.flags_u8 & kSlotFlagTombstone) ? 8U : 0U) | ((s.rec.flags_u8 & kSlotFlagOccupyRef) ? 16U : 0U), 1000, s.owner_uid, 1, int64_t(s.rev ? s.rev : 1), s.updated_tick, b};
}
inline bool WorldEntityToSlot(const WorldEntityRow& r, StoredSlot& o) {
 if (r.entity_type != EntityType::Building || r.local_slot > 65535U) return false;
 o = {}; o.rec = {uint16_t(r.local_slot), uint16_t(std::clamp(r.template_id, 0, 65535)), r.yaw_u8, r.scale_u8, 0, 0};
 o.owner_uid = r.owner_uid; o.rev = uint64_t(r.rev > 0 ? r.rev : 1); o.updated_tick = r.updated_tick;
 FlatJson::Parse(r.meta_json, [&](auto k, auto val, bool s) { int64_t v = 0; if (!s && FlatJson::StrictInt64(val, v)) { if (k == "flags_u8") o.rec.flags_u8 = uint8_t(v); else if (k == "anchor_chunk") o.anchor_chunk_key = uint64_t(v); else if (k == "anchor_slot") o.anchor_local_slot = uint16_t(v); } });
 int x = 1, z = 1, y = 1;
 if (auto p = r.meta_json.find("\"span\":["); p != std::string::npos && sscanf(r.meta_json.c_str() + p + 8, "%d,%d,%d", &x, &z, &y) == 3) o.span_x = uint8_t(x), o.span_z = uint8_t(z), o.span_y = uint8_t(y);
 return o.rec.rev_u16 = (o.rec.flags_u8 & kSlotFlagOccupyRef) ? o.anchor_local_slot : uint16_t(o.rev & 0xFFFFU), true;
}
inline bool BuildOverlapRefsForBuilding(const building::BuildingEntry& b, std::vector<WorldEntityRow>& refs, std::string& err) {
 refs.clear(); const auto& a = b.world_aabb;
 if (b.id <= 0) return err = "bad_bid", false;
 if (!b.group_id && (a.max_x - a.min_x > kMaxNormalSpanMm || a.max_z - a.min_z > kMaxNormalSpanMm)) return err = "span_limit_256m", false;
 int32_t c2d = 0; std::vector<uint64_t> cov;
 if (!building::ComputeFootprintChunks(a, c2d, cov, b.face_id)) return err = "footprint_oob", false;
 if (c2d > (b.group_id > 0 ? building::kMaxLandmarkChunks2D : building::kMaxNormalChunks2D)) return err = b.group_id > 0 ? "landmark_limit" : "chunk_limit", false;
 uint64_t hck = b.home_chunk, dum = 0;
 if (!hck && !WorldMmToChunkAndLocal(0, b.face_id, b.tf.anchor_x_mm, b.tf.anchor_y_mm, b.tf.anchor_z_mm, hck, dum)) return err = "anchor_oob", false;
 char mb[224]; snprintf(mb, sizeof(mb), "{\"v\":1,\"home_chunk\":%llu,\"face_id\":%u,\"aabb\":[%lld,%lld,%lld,%lld,%lld,%lld]}", (ull)hck, b.face_id, (ll)a.min_x, (ll)a.min_y, (ll)a.min_z, (ll)a.max_x, (ll)a.max_y, (ll)a.max_z);
 for (uint64_t ck : cov) if (ck != hck) refs.push_back({b.map_id, ck, b.id, EntityType::OverlapRef, b.id, 0, 0, 0, 0, b.template_id, 0, 100, 0, 1000, b.owner_uid, 1, b.rev > 0 ? b.rev : 1, 0, mb});
 return true;
}
inline bool ValidateRepairRecipeJson(std::string_view raw, int32_t tid, RepairRecipe& o, std::string& err) {
 using SV = std::string_view; o = {}; o.template_id = tid;
 if (tid <= 0 || raw.empty() || raw.size() > 8192) return err = "invalid_recipe", false;
 for (SV t : {"<script", "eval(", "function(", "=>", "import ", "require(", "DROP ", "DELETE ", "SELECT ", "wasm"}) if (raw.find(t) != SV::npos) return err = "forbidden_code", false;
 std::string mr, sr; bool bad = false;
 if (!FlatJson::Parse(raw, [&](auto k, auto v, bool s) { int64_t n = 0; if (!s && k == "version" && ParseI64(v, 1, 1000, n)) o.version = int32_t(n); else if (!s && k == "duration_ticks" && ParseI64(v, 1, kMaxRecipeDurationTicks, n)) o.duration_ticks = int32_t(n); else if (!s && k == "materials") mr = v; else if (!s && k == "steps") sr = v; else bad = true; }) || bad) return err = "invalid_fields", false;
 auto scan = [](SV a, auto&& fn) {
 size_t i = 0; auto ws = [&] { while (i < a.size() && (unsigned char)a[i] <= ' ') ++i; };
 ws(); if (i >= a.size() || a[i++] != '[') return false;
 ws(); if (i < a.size() && a[i] == ']') return true;
 for (; i < a.size();) {
 ws(); if (i >= a.size() || a[i] != '{') return false;
 size_t st = i; int d = 0; bool q = false;
 for (; i < a.size();) { char c = a[i++]; if (q) { if (c == '\\' && i < a.size()) ++i; else if (c == '"') q = false; } else if (c == '"') q = true; else if (c == '{') ++d; else if (c == '}' && !--d) break; }
 if (d || !fn(a.substr(st, i - st))) return false;
 ws(); if (i < a.size() && a[i] == ',') ++i; else return i < a.size() && a[i] == ']';
 }
 return false;
 };
 if (!mr.empty() && !scan(mr, [&](SV obj) {
 if (o.materials.size() >= kMaxRecipeMaterials) return false;
 RepairMaterialSpec m; bool f = false;
 if (!FlatJson::Parse(obj, [&](auto k, auto v, bool s) { int64_t n = 0; if (!s && k == "item_id" && ParseI64(v, 1, 65535, n)) m.item_id = int32_t(n); else if (!s && k == "qty" && ParseI64(v, 1, 10000, n)) m.qty = int32_t(n); else f = true; }) || f || !m.item_id || !m.qty) return false;
 return o.materials.push_back(m), true;
 })) return err = "invalid_materials", false;
 if (sr.empty() || !scan(sr, [&](SV obj) {
 if (o.steps.size() >= kMaxRecipeSteps) return false;
 RepairStepSpec st; bool f = false;
 if (!FlatJson::Parse(obj, [&](auto k, auto v, bool s) { int64_t n = 0; if (k == "op" && s) { auto op = FlatJson::Str(v); if (op == "restore_hp" || op == "replace_brick" || op == "reset_seed") st.op = std::move(op); else f = true; } else if (!s && k == "target_hp" && ParseI64(v, 1, 1000, n)) st.target_hp = int16_t(n); else if (!s && k == "delay_ticks" && ParseI64(v, 0, 60000, n)) st.delay_ticks = int32_t(n); else f = true; }) || f || st.op.empty()) return false;
 return o.steps.push_back(std::move(st)), true;
 }) || o.steps.empty()) return err = "invalid_steps", false;
 std::string c; char b[128]; auto W = [&](const char* f, auto... a) { snprintf(b, sizeof(b), f, a...); c += b; };
 W("{\"template_id\":%d,\"version\":%d,\"duration_ticks\":%d,\"materials\":[", o.template_id, o.version, o.duration_ticks);
 for (size_t i = 0; i < o.materials.size(); ++i) W("%s{\"item_id\":%d,\"qty\":%d}", i ? "," : "", o.materials[i].item_id, o.materials[i].qty);
 c += "],\"steps\":[";
 for (size_t i = 0; i < o.steps.size(); ++i) W("%s{\"op\":\"%s\",\"target_hp\":%d,\"delay_ticks\":%d}", i ? "," : "", o.steps[i].op.c_str(), int(o.steps[i].target_hp), o.steps[i].delay_ticks);
 return o.canonical_json = c + "]}", o.sha256 = crypto::Sha256Hex(o.canonical_json), true;
}
class WorldEntityIndex {
 using ET=EntityType; using Lock=std::lock_guard<std::mutex>; using S=std::string; using Row=WorldEntityRow; template<class T> using V=std::vector<T>;
 using i16 = int16_t; using i32 = int32_t; using i64 = int64_t; using u32 = uint32_t; using u64 = uint64_t;
 Row* Host(i32 m, i64 id) { for (auto& r : rows_) if (r.map_id == m && r.entity_id == id && r.entity_type == ET::Building) return &r; return nullptr; }
 const Row* Host(i32 m, i64 id) const { for (const auto& r : rows_) if (r.map_id == m && r.entity_id == id && r.entity_type == ET::Building) return &r; return nullptr; }
 void Put(Row r) { for (auto& e : rows_) if (e.map_id == r.map_id && e.chunk_key == r.chunk_key && e.entity_id == r.entity_id && e.entity_type == r.entity_type) { e = std::move(r); return; } rows_.push_back(std::move(r)); }
public:
 struct AoiResult { V<Row> entities; S etag; };
 int UpsertBuilding(Row r, bool rep, i64 erev, const V<Row>& refs, S& err) {
 if (r.entity_type != ET::Building || r.entity_id <= 0) return err = "invalid_building", 400;
 Lock lk(mu_);
 if (!(r.state_flags & 8U) && !rep) for (const auto& c : rows_) if (c.map_id == r.map_id && c.chunk_key == r.chunk_key && c.entity_type == ET::Building && !(c.state_flags & 8U) && c.local_slot == r.local_slot && c.entity_id != r.entity_id) return err = "slot_occupied", 409;
 if (auto* h = Host(r.map_id, r.entity_id)) { if (erev > 0 && h->rev != erev) return err = "rev_conflict", 409; r.rev = h->rev + 1; std::erase_if(rows_, [&](const auto& x) { return x.map_id == r.map_id && x.entity_id == r.entity_id && x.entity_type == ET::Building; }); }
 std::erase_if(rows_, [&](const auto& x) { return x.map_id == r.map_id && x.parent_id == r.entity_id && x.entity_type == ET::OverlapRef; });
 Put(r); for (auto rf : refs) rf.rev = r.rev, Put(std::move(rf)); return 200;
 }
 int MutateBrick(i32 mid, i64 pid, u32 bs, i32 tid, std::string_view act, i16 dhp, i64 erev, i64 uid, bool adm, u64 tk, Row& o, S& err) {
 if (pid <= 0 || bs > 0xFFFFFFU) return err = "invalid_brick", 400;
 Lock lk(mu_); auto* h = Host(mid, pid); if (!h || (h->state_flags & 8U)) return err = "host_not_found", 404;
 if (!adm && h->owner_uid && h->owner_uid != uid) return err = "forbidden", 403;
 Row* b = nullptr; for (auto& x : rows_) if (x.map_id == mid && x.parent_id == pid && x.entity_type == ET::Brick && x.local_slot == bs) { b = &x; break; }
 if (act == "place") {
 if (b && !(b->state_flags & 8U)) return err = "brick_occupied", 409;
 i32 x = 0, y = 0, z = 0; UnpackBrickSlot(bs, x, y, z);
 Row r{mid, h->chunk_key, b ? b->entity_id : next_id_++, ET::Brick, pid, bs, std::clamp(x * 250, 0, 63999), y * 250, std::clamp(z * 250, 0, 63999), tid > 0 ? tid : 1, 0, 100, 0, 1000, uid, 1, b ? b->rev + 1 : 1, tk};
 return Put(r), o = r, 200;
 }
 if (!b || (b->state_flags & 8U)) return err = "brick_not_found", 404;
 if (erev > 0 && b->rev != erev) return err = "rev_conflict", 409;
 if (act == "damage") { i32 nh = b->hp_permille - std::max<i16>(1, dhp); b->hp_permille = i16(std::max(0, nh)); b->state_flags |= 1U | (nh <= 0 ? 8U : 0U); }
 else if (act == "repair") { b->hp_permille = i16(std::min<i32>(1000, b->hp_permille + std::max<i16>(1, dhp))); if (b->hp_permille >= 1000) b->state_flags &= ~1U; }
 else return err = "invalid_action", 400;
 return b->rev += 1, b->updated_tick = tk, o = *b, 200;
 }
 int DeleteHostCascade(i32 mid, i64 hid, i64 uid, bool adm, i64 erev, u64 tk, size_t& purged, S& err) {
 purged = 0; Lock lk(mu_); auto* h = Host(mid, hid); if (!h || (h->state_flags & 8U)) return err = "not_found", 404;
 if (!adm && h->owner_uid != uid) return err = "forbidden", 403;
 if (erev > 0 && h->rev != erev) return err = "rev_conflict", 409;
 h->state_flags |= 8U; h->rev += 1; h->updated_tick = tk;
 return purged = std::erase_if(rows_, [&](const auto& x) { return x.map_id == mid && x.parent_id == hid && x.entity_type >= ET::Brick; }), 200;
 }
 bool RegisterRecipe(const RepairRecipe& rec, RepairRecipe& sv) {
 Lock lk(mu_); for (const auto& x : recipes_) if (x.sha256 == rec.sha256) return sv = x, true;
 RepairRecipe c = rec; if (c.recipe_id <= 0) c.recipe_id = next_rid_++;
 return recipes_.push_back(c), sv = c, true;
 }
 int ApplyRepair(i32 mid, i64 hid, i64 rid, i64 uid, bool adm, u64 tk, size_t& restored, S& err, Row* hostOut = nullptr, V<Row>* changed = nullptr) {
 restored = 0; Lock lk(mu_); const RepairRecipe* rp = nullptr; for (const auto& x : recipes_) if (x.recipe_id == rid) rp = &x;
 if (!rp) return err = "recipe_not_found", 404;
 auto* h = Host(mid, hid); if (!h || (h->state_flags & 8U)) return err = "not_found", 404;
 if (!adm && h->owner_uid != uid) return err = "forbidden", 403;
 for (const auto& st : rp->steps) {
 if (st.op == "restore_hp" || st.op == "reset_seed") { h->hp_permille = std::max(h->hp_permille, st.target_hp); if (h->hp_permille >= 1000) h->state_flags &= ~1U; }
 else if (st.op == "replace_brick") for (auto& r : rows_) if (r.map_id == mid && r.parent_id == hid && r.entity_type == ET::Brick && (r.state_flags & 9U)) r.state_flags &= ~9U, r.hp_permille = st.target_hp, r.rev += 1, r.updated_tick = tk, ++restored, changed ? changed->push_back(r) : void();
 }
 h->rev += 1, h->updated_tick = tk; if (hostOut) *hostOut = *h; return 200;
 }
 AoiResult QueryAoiChunks(i32 mid, const V<u64>& cks) const {
 AoiResult res; Lock lk(mu_); std::set<u64> qs(cks.begin(), cks.end()); std::set<std::pair<i64, uint8_t>> seen; S es = std::to_string(mid) + "|"; char b[40]; for (u64 ck : qs) es += std::to_string(ck) + ","; es += "|";
 auto add = [&](const Row& r) { if (seen.insert({r.entity_id, uint8_t(r.entity_type)}).second) res.entities.push_back(r), snprintf(b, sizeof(b), "%lld:%d:%lld;", (ll)r.entity_id, int(r.entity_type), (ll)r.rev), es += b; };
 for (const auto& r : rows_) if (r.map_id == mid && qs.count(r.chunk_key)) { if (r.entity_type == ET::OverlapRef) { if (auto* h = Host(mid, r.parent_id); h && !(h->state_flags & 8U)) add(*h); } else add(r); }
 return res.etag = crypto::Sha256Hex(es).substr(0, 16), res;
 }
 void LoadRow(Row r) { Lock lk(mu_); if (r.entity_id >= next_id_) next_id_ = r.entity_id + 1; Put(std::move(r)); }
 void ClearRows() { Lock lk(mu_); rows_.clear(); }
 size_t CountByParentAndType(i32 mid, i64 pid, ET t) const { Lock lk(mu_); size_t n = 0; for (const auto& r : rows_) if (r.map_id == mid && r.parent_id == pid && r.entity_type == t) ++n; return n; }
private:
 mutable std::mutex mu_; V<Row> rows_; V<RepairRecipe> recipes_; i64 next_id_ = 1000001, next_rid_ = 1;
};
}  // namespace xyzt::core
