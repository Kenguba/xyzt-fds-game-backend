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
using namespace xyzt::core;using namespace std;using Lock=lock_guard<mutex>;using ULock=unique_lock<mutex>;using Row=WorldEntityRow;using i64=int64_t;using u64=uint64_t;using ll=long long;using ull=unsigned long long;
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
 // 内部空间分表：POST /api/{buildings|spaces|props}/{id}/spaces 建子空间，子树递归拉取，rel 坐标前端逐层叠加
 auto SJson=[](auto* r,int i) {
  return string("{\"id\":")+PQgetvalue(r,i,0)+",\"parent_type\":\""+PQgetvalue(r,i,1)+"\",\"parent_id\":"+PQgetvalue(r,i,2)+",\"kind\":\""+FlatJson::Escape(PQgetvalue(r,i,3))+"\",\"template_id\":"+PQgetvalue(r,i,4)+",\"rel_x_mm\":"+PQgetvalue(r,i,5)+",\"rel_y_mm\":"+PQgetvalue(r,i,6)+",\"rel_z_mm\":"+PQgetvalue(r,i,7)+",\"yaw_mdeg\":"+PQgetvalue(r,i,8)+",\"scale_permille\":"+PQgetvalue(r,i,9)+",\"owner_uid\":"+PQgetvalue(r,i,10)+",\"rev\":"+PQgetvalue(r,i,11)+",\"params\":"+PQgetvalue(r,i,12)+"}";
 };
 auto PJson=[](auto* r,int i) {
  return string("{\"id\":")+PQgetvalue(r,i,0)+",\"space_id\":"+PQgetvalue(r,i,1)+",\"kind\":\""+FlatJson::Escape(PQgetvalue(r,i,2))+"\",\"template_id\":"+PQgetvalue(r,i,3)+",\"rel_x_mm\":"+PQgetvalue(r,i,4)+",\"rel_y_mm\":"+PQgetvalue(r,i,5)+",\"rel_z_mm\":"+PQgetvalue(r,i,6)+",\"yaw_mdeg\":"+PQgetvalue(r,i,7)+",\"scale_permille\":"+PQgetvalue(r,i,8)+",\"owner_uid\":"+PQgetvalue(r,i,9)+",\"rev\":"+PQgetvalue(r,i,10)+",\"params\":"+PQgetvalue(r,i,11)+"}";
 };
 const char* kSCols="id,parent_type,parent_id,kind,template_id,rel_x_mm,rel_y_mm,rel_z_mm,yaw_mdeg,scale_permille,owner_uid,rev,params::text";
 const char* kPCols="id,space_id,kind,template_id,rel_x_mm,rel_y_mm,rel_z_mm,yaw_mdeg,scale_permille,owner_uid,rev,params::text";
 http.RouteSuffix("GET","/api/buildings/","/interior",[&db,SJson,PJson,kSCols,kPCols](int fd,const auto& r) {
  i64 bid=0,mid=0;
  if (!ParseI64(r.path.substr(15,r.path.size()-24),1,kM,bid)||!QInt(r.query,"map_id",-1000000,1000000,0,mid)) return Err(fd,400,"bad_building");
  auto* m=db.Connected()?db.Router().Route(DbRole::Meta):nullptr; if (!m) return Err(fd,503,"meta_off");
  ULock g(m->Mutex());
  PGresult* b=m->Query("SELECT id,template_id,anchor_x_mm,anchor_y_mm,anchor_z_mm,yaw_mdeg,scale_permille FROM buildings WHERE id=$1 AND map_id=$2 AND deleted_at IS NULL",{S(bid),S(mid)});
  if (!b||PQntuples(b)!=1) { if (b) PQclear(b); g.unlock(); return Err(fd,404,"building_not_found"); }
  string o="{\"building\":{\"id\":"+string(PQgetvalue(b,0,0))+",\"template_id\":"+PQgetvalue(b,0,1)+",\"anchor_x_mm\":"+PQgetvalue(b,0,2)+",\"anchor_y_mm\":"+PQgetvalue(b,0,3)+",\"anchor_z_mm\":"+PQgetvalue(b,0,4)+",\"yaw_mdeg\":"+PQgetvalue(b,0,5)+",\"scale_permille\":"+PQgetvalue(b,0,6)+"},\"spaces\":[";
  PQclear(b);
  // 子空间经 parent_space_id 或未删 prop 所属 space 接入，prop→space→space 深层不丢
  PGresult* sp=m->Query((string("WITH RECURSIVE t AS (SELECT ")+kSCols+",1 AS depth FROM interior_spaces WHERE root_building_id=$1 AND map_id=$2 AND parent_type='building' AND deleted_at IS NULL UNION ALL SELECT s.id,s.parent_type,s.parent_id,s.kind,s.template_id,s.rel_x_mm,s.rel_y_mm,s.rel_z_mm,s.yaw_mdeg,s.scale_permille,s.owner_uid,s.rev,s.params::text,t.depth+1 FROM interior_spaces s JOIN t ON s.parent_space_id=t.id OR (s.parent_type='prop' AND EXISTS(SELECT 1 FROM interior_props pr WHERE pr.id=s.parent_id AND pr.space_id=t.id AND pr.deleted_at IS NULL)) WHERE s.root_building_id=$1 AND s.map_id=$2 AND s.deleted_at IS NULL AND t.depth<64) SELECT * FROM t ORDER BY depth,id LIMIT 2000").c_str(),{S(bid),S(mid)});
  if (!sp) { g.unlock(); return Err(fd,500,"db_err"); }
  string ids="0";for (int i=0;i<PQntuples(sp);++i) { if (i) o+=','; ids+=",";ids+=PQgetvalue(sp,i,0); string sj=SJson(sp,i); sj.pop_back(); o+=sj+",\"depth\":"+PQgetvalue(sp,i,13)+"}"; }
  PQclear(sp);
  o+="],\"props\":[";
  PGresult* pr=m->Query((string("SELECT p.id,p.space_id,p.kind,p.template_id,p.rel_x_mm,p.rel_y_mm,p.rel_z_mm,p.yaw_mdeg,p.scale_permille,p.owner_uid,p.rev,p.params::text FROM interior_props p WHERE p.space_id=ANY(string_to_array($2,',')::bigint[]) AND p.map_id=$1 AND p.deleted_at IS NULL ORDER BY p.space_id,p.id LIMIT 5000").c_str()),{S(mid),ids});
  if (!pr) { g.unlock(); return Err(fd,500,"db_err"); } for (int i=0;i<PQntuples(pr);++i) { if (i) o+=','; o+=PJson(pr,i); } PQclear(pr);
  g.unlock(); HttpReply(fd,200,kCT,o+"]}");
 },Policy::ReadPull);
 auto InteriorBody=[](const auto& r,i64& eid,i64& mid,i64& tpl,i64& rx,i64& ry,i64& rz,i64& yaw,i64& scale,string& kind,string& params) {
  bool bad=false;
  bool ok=FlatJson::Parse(r.body,[&](auto k,auto v,bool s){
   if (k=="kind"&&s) { kind=FlatJson::Str(v); return; }
   if (k=="params"&&!s) { params=string(v); return; }
   if (s) { bad=true; return; }
   if (k=="id") bad|=!ParseI64(v,0,kM,eid);
   else if (k=="map_id") bad|=!ParseI64(v,-1000000,1000000,mid);
   else if (k=="template_id") bad|=!ParseI64(v,0,2147483647LL,tpl);
   else if (k=="rel_x_mm") bad|=!ParseI64(v,-100000000,100000000,rx);
   else if (k=="rel_y_mm") bad|=!ParseI64(v,-100000000,100000000,ry);
   else if (k=="rel_z_mm") bad|=!ParseI64(v,-100000000,100000000,rz);
   else if (k=="yaw_mdeg") bad|=!ParseI64(v,0,359999,yaw);
   else if (k=="scale_permille") bad|=!ParseI64(v,100,10000,scale);
   else bad=true;
  });
  if (!ok||bad||kind.empty()||kind.size()>32) return false;
  for (char c:kind) if (!((c>='a'&&c<='z')||c=='_')) return false;
  return true;
 };
 auto Admin=[&db](int fd,const auto& r,AccountRecord& me) {
  if (!db.Connected()) return Err(fd,503,"db_off"),false;
  if (int rc=auth::Authenticate(db,r,me)) return Err(fd,rc,rc==403?"acct_off":"unauthorized"),false;
  if (!me.isAdmin) return Err(fd,403,"admin_required"),false;
  return true;
 };
 // params 须 ≤4096B JSON 对象（PG 校验，坏 JSON 回 400，持锁调用）
 auto ParamsOk=[](auto* m,const string& v){ PGresult* r=m->Query("SELECT jsonb_typeof($1::jsonb)='object' AND octet_length($1::text)<=4096",{v}); bool ok=r&&PQntuples(r)&&PQgetvalue(r,0,0)[0]=='t'; if (r) PQclear(r); return ok; };
 // 建/改子空间：父级必已存在且更新不改父级，链天然无环
 auto SpaceWrite=[&db,&clock,SJson,kSCols,InteriorBody,Admin,ParamsOk](int fd,const auto& r,const char* ptype,i64 pid) {
  AccountRecord me; if (!Admin(fd,r,me)) return;
  i64 eid=0,mid=0,tpl=0,rx=0,ry=0,rz=0,yaw=0,scale=1000; string kind,params="{}";
  if (!InteriorBody(r,eid,mid,tpl,rx,ry,rz,yaw,scale,kind,params)) return Err(fd,400,"bad_space");
  if (eid>0&&eid==pid&&string(ptype)=="space") return Err(fd,400,"cycle");
  auto* m=db.Router().Route(DbRole::Meta); if (!m) return Err(fd,503,"meta_off");
  ULock g(m->Mutex());
  if (!ParamsOk(m,params)) { g.unlock(); return Err(fd,400,"bad_params"); }
  i64 root=0;
  PGresult* p=nullptr;
  if (string(ptype)=="building") p=m->Query("SELECT id FROM buildings WHERE id=$1 AND map_id=$2 AND deleted_at IS NULL",{S(pid),S(mid)});
  else if (string(ptype)=="space") p=m->Query("SELECT s.root_building_id FROM interior_spaces s JOIN buildings b ON b.id=s.root_building_id AND b.deleted_at IS NULL WHERE s.id=$1 AND s.map_id=$2 AND s.deleted_at IS NULL",{S(pid),S(mid)});
  else p=m->Query("SELECT s.root_building_id FROM interior_props pr JOIN interior_spaces s ON s.id=pr.space_id JOIN buildings b ON b.id=s.root_building_id AND b.deleted_at IS NULL WHERE pr.id=$1 AND pr.map_id=$2 AND pr.deleted_at IS NULL AND s.deleted_at IS NULL",{S(pid),S(mid)});
  bool pok=p&&PQntuples(p)==1; if (pok) root=atoll(PQgetvalue(p,0,0)); if (p) PQclear(p);
  if (!pok) { g.unlock(); return Err(fd,404,"parent_not_found"); }
  string sql; vector<string> args;
  if (eid>0) {
   sql=string("UPDATE interior_spaces SET kind=$5,template_id=$6,rel_x_mm=$7,rel_y_mm=$8,rel_z_mm=$9,yaw_mdeg=$10,scale_permille=$11,params=$12::jsonb,rev=rev+1,updated_tick=$13 WHERE id=$1 AND map_id=$2 AND parent_type=$3 AND parent_id=$4 AND deleted_at IS NULL RETURNING ")+kSCols;
   args={S(eid),S(mid),ptype,S(pid),kind,S(tpl),S(rx),S(ry),S(rz),S(yaw),S(scale),params,S(clock.NowTick())};
  } else {
   sql=string("INSERT INTO interior_spaces(map_id,root_building_id,parent_type,parent_id,parent_space_id,kind,template_id,rel_x_mm,rel_y_mm,rel_z_mm,yaw_mdeg,scale_permille,params,owner_uid,updated_tick) VALUES($1,$2,$3,$4,NULLIF($5,0),$6,$7,$8,$9,$10,$11,$12,$13::jsonb,$14,$15) RETURNING ")+kSCols;
   args={S(mid),S(root),ptype,S(pid),string(ptype)=="space"?S(pid):string("0"),kind,S(tpl),S(rx),S(ry),S(rz),S(yaw),S(scale),params,S(me.uid),S(clock.NowTick())};
  }
  PGresult* res=m->Query(sql.c_str(),args);
  if (!res||PQntuples(res)!=1) { if (res) PQclear(res); g.unlock(); return Err(fd,!res?500:404,!res?"db_err":"not_found"); }
  string o=SJson(res,0); PQclear(res);
  g.unlock(); HttpReply(fd,200,kCT,o);
 };
 http.RouteSuffix("POST","/api/buildings/","/spaces",[SpaceWrite](int fd,const auto& r){
  i64 id=0; if (!ParseI64(r.path.substr(15,r.path.size()-22),1,kM,id)) return Err(fd,400,"bad_building");
  SpaceWrite(fd,r,"building",id);
 },Policy::RateLimit);
 http.RouteSuffix("POST","/api/spaces/","/spaces",[SpaceWrite](int fd,const auto& r){
  i64 id=0; if (!ParseI64(r.path.substr(12,r.path.size()-19),1,kM,id)) return Err(fd,400,"bad_space");
  SpaceWrite(fd,r,"space",id);
 },Policy::RateLimit);
 http.RouteSuffix("POST","/api/props/","/spaces",[SpaceWrite](int fd,const auto& r){
  i64 id=0; if (!ParseI64(r.path.substr(11,r.path.size()-18),1,kM,id)) return Err(fd,400,"bad_prop");
  SpaceWrite(fd,r,"prop",id);
 },Policy::RateLimit);
 http.RouteSuffix("POST","/api/spaces/","/props",[&db,&clock,PJson,kPCols,InteriorBody,Admin,ParamsOk](int fd,const auto& r){
  i64 sid=0; if (!ParseI64(r.path.substr(12,r.path.size()-18),1,kM,sid)) return Err(fd,400,"bad_space");
  AccountRecord me; if (!Admin(fd,r,me)) return;
  i64 eid=0,mid=0,tpl=0,rx=0,ry=0,rz=0,yaw=0,scale=1000; string kind,params="{}";
  if (!InteriorBody(r,eid,mid,tpl,rx,ry,rz,yaw,scale,kind,params)) return Err(fd,400,"bad_prop");
  auto* m=db.Router().Route(DbRole::Meta); if (!m) return Err(fd,503,"meta_off");
  ULock g(m->Mutex());
  if (!ParamsOk(m,params)) { g.unlock(); return Err(fd,400,"bad_params"); }
  PGresult* p=m->Query("SELECT 1 FROM interior_spaces s JOIN buildings b ON b.id=s.root_building_id AND b.deleted_at IS NULL WHERE s.id=$1 AND s.map_id=$2 AND s.deleted_at IS NULL",{S(sid),S(mid)});
  bool pok=p&&PQntuples(p)==1; if (p) PQclear(p);
  if (!pok) { g.unlock(); return Err(fd,404,"parent_not_found"); }
  string sql; vector<string> args;
  if (eid>0) {
   sql=string("UPDATE interior_props SET kind=$4,template_id=$5,rel_x_mm=$6,rel_y_mm=$7,rel_z_mm=$8,yaw_mdeg=$9,scale_permille=$10,params=$11::jsonb,rev=rev+1,updated_tick=$12 WHERE id=$1 AND map_id=$2 AND space_id=$3 AND deleted_at IS NULL RETURNING ")+kPCols;
   args={S(eid),S(mid),S(sid),kind,S(tpl),S(rx),S(ry),S(rz),S(yaw),S(scale),params,S(clock.NowTick())};
  } else {
   sql=string("INSERT INTO interior_props(map_id,space_id,kind,template_id,rel_x_mm,rel_y_mm,rel_z_mm,yaw_mdeg,scale_permille,params,owner_uid,updated_tick) VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9,$10::jsonb,$11,$12) RETURNING ")+kPCols;
   args={S(mid),S(sid),kind,S(tpl),S(rx),S(ry),S(rz),S(yaw),S(scale),params,S(me.uid),S(clock.NowTick())};
  }
  PGresult* res=m->Query(sql.c_str(),args);
  if (!res||PQntuples(res)!=1) { if (res) PQclear(res); g.unlock(); return Err(fd,!res?500:404,!res?"db_err":"not_found"); }
  string o=PJson(res,0); PQclear(res);
  g.unlock(); HttpReply(fd,200,kCT,o);
 },Policy::RateLimit);
 // 软删：DELETE /api/{spaces|props}/{id}（管理员，锁外发包）
 auto Del=[&db,Admin](int fd,const auto& r,const char* tbl,size_t off){
  i64 id=0; if (!ParseI64(r.path.substr(off),1,kM,id)) return Err(fd,400,"bad_id");
  AccountRecord me; if (!Admin(fd,r,me)) return;
  auto* m=db.Router().Route(DbRole::Meta); if (!m) return Err(fd,503,"meta_off");
  int code=200; { Lock g(m->Mutex());
   PGresult* res=m->Query((string("UPDATE ")+tbl+" SET deleted_at=now(),rev=rev+1 WHERE id=$1 AND deleted_at IS NULL RETURNING id").c_str(),{S(id)});
   if (!res||!PQntuples(res)) code=res?404:500;
   if (res) PQclear(res); }
  if (code!=200) return Err(fd,code,code==404?"not_found":"db_err");
  HttpReply(fd,200,kCT,"{\"ok\":true,\"id\":"+S(id)+"}"); };
 http.Route("DELETE","/api/spaces/",true,[Del](int fd,const auto& r){ Del(fd,r,"interior_spaces",12); },Policy::RateLimit);
 http.Route("DELETE","/api/props/",true,[Del](int fd,const auto& r){ Del(fd,r,"interior_props",11); },Policy::RateLimit);
}
