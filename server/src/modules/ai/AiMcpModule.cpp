#include "modules/ai/AiMcpModule.h"
#include <libpq-fe.h>
#include <sodium.h>
#include "modules/AuthHelper.h"
#include "util/Json.h"

namespace {
using S=std::string;using SV=std::string_view;using VS=std::vector<S>;using FJ=FlatJson;
constexpr SV kW="|world_objects|meta|tick_rate_epochs|daily_tick_checkpoints|buildings|model_templates|model_assets|chunk_quotas|chunk_approvals|world_slots|slot_op_dedup|world_entities|repair_recipes|road_segments|interior_spaces|interior_props|terrain_zones|script_zones|character_models|living_models|building_models|vehicle_object_models|model_generators|generation_events|model_instances|model_events|model_ledger|animation_library|model_animation_mounts|world_geo_anchors|world_regions|scene_model_placements|building_damage_snapshots|";
constexpr SV kD="accounts|sessions|third_party_bindings|account_deletion_outbox|saves|player_characters|account_character_unlocks|cultivation_state|pets|economic_audit_log|pass_hash|password|pg_|information_schema|copy |\\copy|alter role|create role|drop role|set role|create extension|grant |revoke |lo_import|lo_export|dblink|drop database|drop schema|do $|do '";
constexpr SV kT[]={"schema_inspect","model_registry_query","world_mutate","batch_import","migration_exec","snapshot_rollback"};
S Ts(int64_t v){return std::to_string(v);}
bool Id(SV s){
 if(s.empty()||s.size()>63||(!(s[0]>='a'&&s[0]<='z')&&s[0]!='_'))return false;
 for(char c:s)if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'))return false;
 return true;
}
bool AllowW(SV t){return Id(t)&&kW.find("|"+S(t)+"|")!=SV::npos;}
bool Deny(SV sql){
 S lo(sql.size(),0);for(size_t i=0;i<sql.size();++i)lo[i]=(char)std::tolower((uint8_t)sql[i]);
 for(size_t i=0;i<kD.size();){size_t e=kD.find('|',i);if(e==SV::npos)e=kD.size();if(lo.find(kD.substr(i,e-i))!=S::npos)return true;i=e+1;}
 return false;
}
void J(int f,int c,const S&b){HttpReply(f,c,"application/json",b);}
void JE(int f,int c,const char*e){J(f,c,S("{\"ok\":false,\"error\":\"")+e+"\"}");}
bool AuthOk(int fd,const Request&r){
 const char*e=std::getenv("XYZT_AI_MCP_TOKEN");if(!e||!e[0]){JE(fd,503,"disabled");return false;}
 SV x(e);S g=auth::BearerToken(r);if(g.empty())g=r.Header("X-AI-MCP-Token");
 if(g.size()==x.size()&&sodium_memcmp(g.data(),x.data(),x.size())==0)return true;
 JE(fd,401,"unauth");return false;
}
bool InitT(PgConnSlot*s){
 return s&&s->EnsureConn()&&s->ExecRaw(
  "CREATE TABLE IF NOT EXISTS ai_mcp_snap(id BIGSERIAL PRIMARY KEY,tbl TEXT,op TEXT,rows JSONB,ts TIMESTAMPTZ DEFAULT NOW());"
  "CREATE TABLE IF NOT EXISTS ai_mcp_audit(id BIGSERIAL PRIMARY KEY,tool TEXT,tbl TEXT,ip TEXT,code INT,sid BIGINT,det TEXT,ts TIMESTAMPTZ DEFAULT NOW());");
}
void Aud(PgConnSlot*s,SV tl,const S&tb,const S&ip,int c,int64_t sid,const S&d){
 s->ExecOk("INSERT INTO ai_mcp_audit(tool,tbl,ip,code,sid,det)VALUES($1,$2,$3,$4,$5,$6)",{S(tl),tb,ip,Ts(c),Ts(sid),d.substr(0,512)});
}
bool Q1(PgConnSlot*s,const S&q,const VS&vs,S& out){
 PGresult* r=s->Query(q.c_str(),vs);
 bool ok=r&&PQresultStatus(r)==PGRES_TUPLES_OK&&PQntuples(r)>0&&!PQgetisnull(r,0,0);
 if(ok){out=PQgetvalue(r,0,0);}
 if(r)PQclear(r);
 return ok;
}
S Agg(const S&x){return "COALESCE(jsonb_agg("+x+"),'[]'::jsonb)";}
S Pop(const S&tb,bool set){return "INSERT INTO "+tb+" SELECT * FROM jsonb_populate_record"+S(set?"set":"")+"(NULL::"+tb+",$1::jsonb)";}
}

void RegisterAiMcpModule(HttpServer& http,Database& db){
 http.Route("GET","/api/ai/mcp/tools",false,[](int fd,const Request&r){
  if(!AuthOk(fd,r))return;
  S t;for(int i=0;i<6;++i){if(i)t+=',';t+='"'+S(kT[i])+'"';}
  J(fd,200,"{\"ok\":true,\"batch_limit\":500,\"excluded\":[\"accounts\",\"passwords\"],\"tools\":["+t+"]}");
 },Policy::RateLimit);

 http.Route("POST","/api/ai/mcp/call",false,[&db](int fd,const Request&r){
  if(!AuthOk(fd,r))return;
  S tl,ar="{}";
  if(!FJ::Parse(r.body,[&](SV k,SV v,bool st){if((k=="tool"||k=="name")&&st)tl=FJ::Str(v);else if(k=="args"||k=="arguments")ar=S(v);})||tl.empty())return JE(fd,400,"bad_req");
  int tid=-1;for(int i=0;i<6;++i)if(tl==kT[i])tid=i;
  std::map<S,S> m;FJ::Parse(ar,[&](SV k,SV v,bool st){m[S(k)]=st?FJ::Str(v):S(v);});
  S ip=ClientIpOf(r),&tb=m["table"],&op=m["op"],&pkC=m["pk_col"],&pkV=m["pk_val"],&wC=m["where_col"],&cC=m["conflict_col"],&sql=m["sql"];
  int64_t lim=50,sidA=0;FJ::StrictInt64(m["limit"],lim);FJ::StrictInt64(m["snapshot_id"],sidA);
  auto f=[&](int c,const char*e){
   if(db.Connected())if(auto* u=db.Router().Route(DbRole::Audit)){std::lock_guard g(u->Mutex());if(InitT(u))Aud(u,tl,tb,ip,c,0,e);}
   JE(fd,c,e);
  };
  size_t bCnt=0;
  if(tid<0)return f(404,"unknown");
  if(tid==1&&tb.empty())tb="model_assets";
  if((tid>=1&&tid<=3&&!AllowW(tb))||((tid==0||tid==4)&&!tb.empty()&&!AllowW(tb)))return f(403,"forbid");
  if(tid==1){if(tb.find("model")==S::npos&&tb.find("animation")==S::npos)return f(403,"forbid");if(!wC.empty()&&!Id(wC))return f(400,"bad_col");lim=lim<1?1:(lim>200?200:lim);}
  if(tid==2){if(op!="insert"&&op!="update"&&op!="delete")return f(400,"bad_op");if(op!="insert"&&(!Id(pkC)||pkV.empty()))return f(400,"no_pk");}
  if(tid==3){if(!cC.empty()&&!Id(cC))return f(400,"bad_col");bool ok=FJ::ForEachObjectInArray(m["items"],[&](SV){return ++bCnt<=500;});if(bCnt>500)return f(400,"cap_500");if(!ok||!bCnt)return f(400,"bad_items");}
  if(tid==4){if(sql.empty()||sql.size()>16384)return f(400,"bad_sql");if(Deny(sql))return f(403,"sql_forbid");}
  if(tid==5&&sidA<=0)return f(400,"bad_sid");
  PgConnSlot*s=db.Connected()?db.Router().Route(DbRole::Meta):nullptr;
  if(!s)return JE(fd,503,"no_db");
  std::lock_guard g(s->Mutex());if(!InitT(s))return JE(fd,503,"db_err");
  auto tx=[&](const S&t,const S&det,bool sn,auto fn){
   if(!s->BeginTx())return JE(fd,500,"tx_err");
   S sv;int64_t sid=sn&&AllowW(t)&&Q1(s,"INSERT INTO ai_mcp_snap(tbl,op,rows)SELECT $1,$2,"+Agg("to_jsonb(t)")+" FROM "+t+" t RETURNING id",{t,tl+":"+det},sv)?std::stoll(sv):sidA;
   int rc=s->EndTx(fn()?0:-1);Aud(s,tl,t,ip,rc?500:200,sid,det);
   rc?JE(fd,500,"exec_err"):J(fd,200,"{\"ok\":true,\"tbl\":\""+t+"\",\"sid\":"+Ts(sid)+"}");
  };
  if(tid<=1){
   if(tid==0&&tb.empty())return J(fd,200,"{\"ok\":true,\"tables\":\""+S(kW.substr(1,kW.size()-2))+"\"}");
   S q="SELECT "+Agg(tid?"to_jsonb(q)":"jsonb_build_object('c',column_name,'t',data_type)ORDER BY ordinal_position")+"::text FROM"+(tid?"(SELECT * FROM "+tb+(wC.empty()?"":" WHERE "+wC+"=$1")+" LIMIT "+Ts(lim)+")q":" information_schema.columns WHERE table_schema='public' AND table_name=$1"),res;
   return Q1(s,q,tid==0?VS{tb}:(wC.empty()?VS{}:VS{m["where_val"]}),res)?J(fd,200,"{\"ok\":true,\"tbl\":\""+tb+"\",\"data\":"+res+"}"):JE(fd,500,"q_err");
  }
  if(tid==2){
   if(op!="update")return tx(tb,op,true,[&]{return op=="insert"?s->ExecOk(Pop(tb,false).c_str(),{m["data"]}):s->ExecOk(("DELETE FROM "+tb+" WHERE "+pkC+"=$1").c_str(),{pkV});});
   S st;VS vs;bool ok=true;
   if(!FJ::Parse(m["data"],[&](SV k,SV v,bool b){if(!Id(k)){ok=false;return;}if(!st.empty())st+=',';st+=S(k)+"=$"+Ts(vs.size()+1);vs.push_back(b?FJ::Str(v):S(v));})||!ok||vs.empty())return JE(fd,400,"bad_data");
   vs.push_back(pkV);return tx(tb,op,true,[&]{return s->ExecOk(("UPDATE "+tb+" SET "+st+" WHERE "+pkC+"=$"+Ts(vs.size())).c_str(),vs);});
  }
  if(tid==3)return tx(tb,Ts(bCnt),true,[&]{return s->ExecOk((Pop(tb,true)+(cC.empty()?"":" ON CONFLICT("+cC+")DO NOTHING")).c_str(),{m["items"]});});
  if(tid==4)return tx(tb,sql.substr(0,200),!tb.empty(),[&]{return s->ExecRaw(sql.c_str());});
  S rec;if(!Q1(s,"SELECT tbl||E'\\n'||rows::text FROM ai_mcp_snap WHERE id=$1",{Ts(sidA)},rec))return JE(fd,404,"not_found");
  size_t nl=rec.find('\n');S st=rec.substr(0,nl),sj=rec.substr(nl+1);
  if(!AllowW(st))return JE(fd,403,"forbid");
  tx(st,"rollback",false,[&]{return s->ExecRaw(("DELETE FROM "+st).c_str())&&s->ExecOk(Pop(st,true).c_str(),{sj});});
 },Policy::RateLimit);
}
