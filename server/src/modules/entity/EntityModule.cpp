#include "modules/entity/EntityModule.h"
#include <libpq-fe.h>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "core/ChunkKey.h"
#include "core/WorldEntities.h"
#include "db/Database.h"
#include "modules/AuthHelper.h"
#include "net/HttpServer.h"
#include "util/Clock.h"
#include "util/Json.h"
namespace {
using namespace xyzt::core;using namespace std;using Lock=lock_guard<mutex>;using Row=WorldEntityRow;using i64=int64_t;using u64=uint64_t;using ll=long long;using ull=unsigned long long;
constexpr const char* kCT="application/json; charset=utf-8";constexpr i64 kM=1LL << 53;
void Err(int fd,int c,const string& m) { HttpReply(fd,c,kCT,"{\"error\":\""+FlatJson::Escape(m)+"\"}");}
template <class T> string S(T v) { return to_string(v);}
bool QInt(const string& q,const char* k,i64 lo,i64 hi,i64 def,i64& o) {
 string p=string(k)+"=";
 for (size_t i=0,e=0;i < q.size();i=e+1) {
 e=q.find('&',i);if (e==string::npos) e=q.size();
 if (e-i>=p.size()&&q.compare(i,p.size(),p)==0) return ParseI64({q.data()+i+p.size(),e-i-p.size()},lo,hi,o);
 }
 return o=def,true;
}
string EJson(const Row& r) {
 char b[512];
 snprintf(b,sizeof(b),"{\"map_id\":%d,\"chunk_key\":%llu,\"entity_id\":%lld,\"entity_type\":%d,\"parent_id\":%lld,\"local_slot\":%u,\"local_x_mm\":%d,\"local_y_mm\":%d,\"local_z_mm\":%d,\"template_id\":%d,\"yaw_u8\":%u,\"scale_u8\":%u,\"state_flags\":%u,\"hp_permille\":%d,\"owner_uid\":%lld,\"epoch\":%lld,\"rev\":%lld,\"updated_tick\":%llu,\"meta\":",r.map_id,(ull)r.chunk_key,(ll)r.entity_id,int(r.entity_type),(ll)r.parent_id,r.local_slot,r.local_x_mm,r.local_y_mm,r.local_z_mm,r.template_id,r.yaw_u8,r.scale_u8,r.state_flags,int(r.hp_permille),(ll)r.owner_uid,(ll)r.epoch,(ll)r.rev,(ull)r.updated_tick);
 return string(b)+(r.meta_json.empty() ? "{}" : r.meta_json)+"}";
}
bool DbExec(auto* m,const char* sql,const vector<string>& a) { if (PGresult* r=m->Query(sql,a)) return PQclear(r),true;return false;}
struct State { WorldEntityIndex idx;mutex wmu;};
}  // namespace
void RegisterEntityModule(HttpServer& http,Database& db,ServerClock& clock) {
 auto st=make_shared<State>();
 if (auto* m=db.Connected() ? db.Router().Route(DbRole::Meta) : nullptr) {
 Lock g(m->Mutex());
 if (PGresult* rr=m->Query("SELECT recipe_id,template_id,version,recipe_json::text FROM repair_recipes",{})) {
 for (int i=0;i < PQntuples(rr);++i) { RepairRecipe rec,sv;string e;if (ValidateRepairRecipeJson(PQgetvalue(rr,i,3),atoi(PQgetvalue(rr,i,1)),rec,e)) rec.recipe_id=atoll(PQgetvalue(rr,i,0)),rec.version=atoi(PQgetvalue(rr,i,2)),st->idx.RegisterRecipe(rec,sv);}
 PQclear(rr);
 }
 }
 auto Reload=[st](auto* m) {
 st->idx.ClearRows();
 if (PGresult* er=m->Query("SELECT map_id,chunk_key,entity_id,entity_type,parent_id,local_slot,local_x_mm,local_y_mm,local_z_mm,template_id,yaw_u8,scale_u8,state_flags,hp_permille,owner_uid,epoch,rev,updated_tick,meta_json::text FROM world_entities ORDER BY entity_type,entity_id",{})) {
 for (int i=0;i < PQntuples(er);++i) { auto I=[&](int c) { return atoi(PQgetvalue(er,i,c));};auto L=[&](int c) { return atoll(PQgetvalue(er,i,c));};st->idx.LoadRow({I(0),u64(L(1)),L(2),EntityType(I(3)),L(4),uint32_t(L(5)),I(6),I(7),I(8),I(9),uint8_t(I(10)),uint8_t(I(11)),uint32_t(L(12)),int16_t(I(13)),L(14),L(15),L(16),u64(L(17)),PQgetvalue(er,i,18)});}
 PQclear(er);
 }
 };
 if (auto* m=db.Connected() ? db.Router().Route(DbRole::Meta) : nullptr) { Lock g(m->Mutex()); Reload(m); }
 auto Auth=[&,Reload](const char* meth,const char* path,bool pfx,auto fn) {
 http.Route(meth,path,pfx,[&db,st,fn,Reload](int fd,const auto& r) {
 if (!db.Connected()) return Err(fd,503,"db_off");
 AccountRecord me;if (int rc=auth::Authenticate(db,r,me)) return Err(fd,rc,rc==403 ? "acct_off" : "unauthorized");
 auto* m=db.Router().Route(DbRole::Meta);if (!m) return Err(fd,503,"meta_off");
 Lock wl(st->wmu);fn(fd,r,me,m,Reload);
 },Policy::RateLimit);
 };
 http.Route("GET","/api/v1/world/entities/aoi",false,[st](int fd,const auto& r) {
 i64 mid=1,f=0,cx=0,cz=0,rad=1;
 if (!QInt(r.query,"map_id",1,65535,1,mid)||!QInt(r.query,"face",0,3,0,f)||!QInt(r.query,"cx",kMinChunkCoord,kMaxChunkCoord,0,cx)||!QInt(r.query,"cz",kMinChunkCoord,kMaxChunkCoord,0,cz)||!QInt(r.query,"radius",0,4,1,rad)) return Err(fd,400,"bad_aoi");
 { i64 f2=-1; if (QInt(r.query,"face_id",0,3,-1,f2)&&f2>=0) f=f2; }
 vector<u64> cks;for (i64 dz=-rad;dz<=rad;++dz) for (i64 dx=-rad;dx<=rad;++dx) { u64 ck=0;if (MakeChunkKey(0,uint16_t(f),int32_t(cx+dx),0,int32_t(cz+dz),ck)) cks.push_back(ck);}
 auto res=st->idx.QueryAoiChunks(int32_t(mid),cks);auto inm=r.Header("if-none-match");
 if (inm.size()>=2&&inm.front()=='"' && inm.back() == '"') inm=inm.substr(1,inm.size()-2);
 if (!inm.empty()&&inm==res.etag) return HttpReplyEx(fd,304,kCT,"","ETag: \""+res.etag+"\"\r\n");
 string o="{\"map_id\":"+S(mid)+",\"chunk_count\":"+S(cks.size())+",\"entities\":[";
 for (size_t i=0;i < res.entities.size();++i) { if (i) o += ',';o += EJson(res.entities[i]);}
 HttpReplyEx(fd,200,kCT,o+"]}","ETag: \""+res.etag+"\"\r\n");
 },Policy::RateLimit);
 Auth("POST","/api/v1/world/bricks",false,[&clock,st](int fd,const auto& r,const auto& me,auto* m,auto Reload) {
 i64 mid=1,pid=0,bx=0,by=0,bz=0,tpl=1,dhp=200,erev=0;string act="place";bool bad=false;
 if (!FlatJson::Parse(r.body,[&](auto k,auto v,bool s) { if (k=="action"&&s) { act=FlatJson::Str(v);return;} if (s) { bad=true;return;} if (k=="map_id") bad |= !ParseI64(v,1,65535,mid);else if (k=="parent_id") bad |= !ParseI64(v,1,kM,pid);else if (k=="bx") bad |= !ParseI64(v,0,255,bx);else if (k=="by") bad |= !ParseI64(v,0,255,by);else if (k=="bz") bad |= !ParseI64(v,0,255,bz);else if (k=="template_id") bad |= !ParseI64(v,1,65535,tpl);else if (k=="delta_hp") bad |= !ParseI64(v,1,1000,dhp);else if (k=="expected_rev") bad |= !ParseI64(v,0,kM,erev);else bad=true;})||bad) return Err(fd,400,"bad_brick");
 uint32_t bs=0;if (!PackBrickSlot(int32_t(bx),int32_t(by),int32_t(bz),bs)) return Err(fd,400,"bad_slot");
 Row o;string err;
 if (int rc=st->idx.MutateBrick(int32_t(mid),pid,bs,int32_t(tpl),act,int16_t(dhp),erev,me.uid,me.isAdmin,clock.NowTick(),o,err);rc!=200) return Err(fd,rc,err);
 { Lock g(m->Mutex());if (!DbExec(m,"INSERT INTO world_entities(map_id,chunk_key,entity_id,entity_type,parent_id,local_slot,local_x_mm,local_y_mm,local_z_mm,template_id,state_flags,hp_permille,owner_uid,rev,updated_tick) VALUES($1,$2,$3,3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13,$14) ON CONFLICT(map_id,chunk_key,entity_id,entity_type) DO UPDATE SET template_id=EXCLUDED.template_id,local_x_mm=EXCLUDED.local_x_mm,local_y_mm=EXCLUDED.local_y_mm,local_z_mm=EXCLUDED.local_z_mm,state_flags=EXCLUDED.state_flags,hp_permille=EXCLUDED.hp_permille,owner_uid=EXCLUDED.owner_uid,rev=EXCLUDED.rev,updated_tick=EXCLUDED.updated_tick",{S(o.map_id),S(o.chunk_key),S(o.entity_id),S(o.parent_id),S(o.local_slot),S(o.local_x_mm),S(o.local_y_mm),S(o.local_z_mm),S(o.template_id),S(o.state_flags),S(o.hp_permille),S(o.owner_uid),S(o.rev),S(o.updated_tick)})) return Reload(m),Err(fd,500,"db_err");}
 HttpReply(fd,200,kCT,EJson(o));
 });
 Auth("DELETE","/api/v1/world/entities/",true,[&clock,st](int fd,const auto& r,const auto& me,auto* m,auto Reload) {
 i64 eid=0,mid=1,erev=0;if (!ParseI64(r.path.substr(23),1,kM,eid)) return Err(fd,404,"not_found");
 QInt(r.query,"map_id",1,65535,1,mid);QInt(r.query,"expected_rev",0,kM,0,erev);
 size_t purged=0;string err;u64 tk=clock.NowTick();
 if (int rc=st->idx.DeleteHostCascade(int32_t(mid),eid,me.uid,me.isAdmin,erev,tk,purged,err);rc!=200) return Err(fd,rc,err);
 { Lock g(m->Mutex());bool ok=DbExec(m,"BEGIN",{})&&DbExec(m,"UPDATE world_entities SET state_flags=(state_flags|8),rev=rev+1,updated_tick=$3 WHERE map_id=$1 AND entity_id=$2 AND entity_type=1",{S(mid),S(eid),S(tk)})&&DbExec(m,"DELETE FROM world_entities WHERE map_id=$1 AND parent_id=$2 AND entity_type IN (3,4,5)",{S(mid),S(eid)})&&DbExec(m,"COMMIT",{});if (!ok) return DbExec(m,"ROLLBACK",{}),Reload(m),Err(fd,500,"db_err");}
 HttpReply(fd,200,kCT,"{\"ok\":true,\"entity_id\":"+S(eid)+",\"purged_children\":"+S(purged)+"}");
 });
 Auth("POST","/api/v1/repair-recipes",false,[st](int fd,const auto& r,const auto&,auto* m,auto) {
 i64 tid=0;if (!QInt(r.query,"template_id",1,2147483647LL,0,tid)||tid<=0) return Err(fd,400,"bad_tpl");
 RepairRecipe rec,sv;string err;if (!ValidateRepairRecipeJson(r.body,int32_t(tid),rec,err)) return Err(fd,400,err);
 { Lock g(m->Mutex());if (PGresult* ex=m->Query("SELECT sha256 FROM repair_recipes WHERE template_id=$1 AND version=$2",{S(rec.template_id),S(rec.version)})) { bool conf=PQntuples(ex)&&rec.sha256!=PQgetvalue(ex,0,0);PQclear(ex);if (conf) return Err(fd,409,"recipe_version_conflict");}PGresult* res=m->Query("INSERT INTO repair_recipes(template_id,version,sha256,recipe_json) VALUES($1,$2,$3,$4::jsonb) ON CONFLICT(sha256) DO UPDATE SET updated_at=now() RETURNING recipe_id",{S(rec.template_id),S(rec.version),rec.sha256,rec.canonical_json});if (!res||PQntuples(res)!=1) { if (res) PQclear(res);return Err(fd,500,"db_err");} rec.recipe_id=atoll(PQgetvalue(res,0,0));PQclear(res);}
 st->idx.RegisterRecipe(rec,sv);
 HttpReply(fd,200,kCT,"{\"recipe_id\":"+S(sv.recipe_id)+",\"template_id\":"+S(sv.template_id)+",\"version\":"+S(sv.version)+",\"sha256\":\""+sv.sha256+"\"}");
 });
 Auth("POST","/api/v1/world/entities/",true,[&clock,st](int fd,const auto& r,const auto& me,auto* m,auto Reload) {
 if (r.path.size()<=30||!r.path.ends_with("/repair")) return Err(fd,404,"not_found");
 i64 eid=0,mid=1,rid=0;if (!ParseI64(r.path.substr(23,r.path.size()-30),1,kM,eid)) return Err(fd,404,"not_found");
 bool bad=false;FlatJson::Parse(r.body,[&](auto k,auto v,bool s) { if (s) bad=true;else if (k=="map_id") bad |= !ParseI64(v,1,65535,mid);else if (k=="recipe_id") bad |= !ParseI64(v,1,kM,rid);else bad=true;});
 if (bad||rid<=0) return Err(fd,400,"bad_repair");
 size_t restored=0;string err;u64 tk=clock.NowTick();Row host;vector<Row> changed;
 if (int rc=st->idx.ApplyRepair(int32_t(mid),eid,rid,me.uid,me.isAdmin,tk,restored,err,&host,&changed);rc!=200) return Err(fd,rc,err);
 { Lock g(m->Mutex());bool ok=true;auto Up=[&](const Row& x) { return DbExec(m,"UPDATE world_entities SET hp_permille=$5,state_flags=$6,rev=$7,updated_tick=$8 WHERE map_id=$1 AND chunk_key=$2 AND entity_id=$3 AND entity_type=$4",{S(x.map_id),S(x.chunk_key),S(x.entity_id),S(int(x.entity_type)),S(int(x.hp_permille)),S(x.state_flags),S(x.rev),S(x.updated_tick)});};ok=Up(host);for (auto& x:changed) ok=Up(x)&&ok;if (!ok) return Reload(m),Err(fd,500,"db_err");}
 HttpReply(fd,200,kCT,"{\"ok\":true,\"entity_id\":"+S(eid)+",\"restored_bricks\":"+S(restored)+"}");
 });
}
