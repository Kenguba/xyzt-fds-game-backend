#include "modules/asset/AssetModule.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include "db/Database.h"
#include "modules/AuthHelper.h"
#include "net/HttpServer.h"
#include "util/Crypto.h"
#include "util/Json.h"

namespace fs=std::filesystem;
namespace{
using SV=std::string_view;using S=std::string;using FJ=FlatJson;using std::vector;
constexpr const char*kJ="application/json; charset=utf-8";
S I(int64_t x){return std::to_string(x);}
void E(int fd,int c,const char*m){HttpReply(fd,c,kJ,S("{\"error\":\"")+m+"\"}");}
bool In(SV s,int64_t lo,int64_t hi,int64_t&o){return FJ::StrictInt64(s,o)&&o>=lo&&o<=hi;}
S QV(const S&q,SV k){
 for(size_t p=0,e;p<q.size();p=e+1){e=q.find('&',p);if(e==S::npos)e=q.size();
  if(e-p>k.size()&&!q.compare(p,k.size(),k)&&q[p+k.size()]=='=')return q.substr(p+k.size()+1,e-p-k.size()-1);}
 return{};
}
bool RoleOk(SV s)noexcept{
 if(s.empty()||s.size()>32)return false;
 for(char c:s)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return false;
 return true;
}
S Url(SV c,SV h,SV f){S u(c);if(!u.empty()&&u.back()=='/')u.pop_back();return u+"/api/assets/blob/"+S(h)+'.'+S(f);}
S Env(const char*k,const char*d){const char*v=std::getenv(k);return(v&&*v)?v:d;}
}

namespace asset{
S AssetDir(){return Env("XYZTD_ASSET_DIR","data/assets");}
S AssetCdnBase(){return Env("XYZTD_ASSET_CDN_BASE","");}
bool IsHex64Lower(SV s)noexcept{
 if(s.size()!=64)return false;
 for(char c:s)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
 return true;
}
bool IsAllowedFormat(SV f)noexcept{return f=="glb"||f=="gltf"||f=="ktx2"||f=="png"||f=="webp"||f=="bin"||f=="json";}
const char*ContentTypeOf(SV f)noexcept{
 return f=="glb"?"model/gltf-binary":(f=="gltf"||f=="json")?"application/json":
  f=="png"?"image/png":f=="webp"?"image/webp":"application/octet-stream";
}
S BlobFilePath(SV d,SV h,SV f){S p(d);if(!p.empty()&&p.back()!='/')p+='/';return p.append(h.data(),2)+'/'+S(h)+'.'+S(f);}
bool VerifyFileSha256(const S&p,SV h,uint64_t&sz){
 if(!IsHex64Lower(h))return false;
 std::ifstream f(p,std::ios::binary);if(!f)return false;
 crypto::Sha256 x;char b[65536];uint64_t t=0;
 while(f){f.read(b,sizeof(b));auto g=f.gcount();if(g>0){if((t+=(uint64_t)g)>kMaxAssetBytes)return false;x.Update((const uint8_t*)b,(size_t)g);}}
 if(!t)return false;
 uint8_t d[32];x.Final(d);sz=t;return crypto::Hex(d,32)==h;
}
bool ValidateDepsJson(SV raw,SV d,SV c,S&o){
 o="[";size_t n=0;
 bool ok=FJ::ForEachObjectInArray(raw,[&](SV obj){
  if(n>=kMaxAssetDeps)return false;
  S r,h,f;int64_t sz=0;bool bad=false;
  if(!FJ::Parse(obj,[&](SV k,SV v,bool st){
   if(k=="role"&&st)r=FJ::Str(v);else if(k=="sha256"&&st)h=FJ::Str(v);else if(k=="format"&&st)f=FJ::Str(v);
   else if(k=="size_bytes"&&!st){if(!In(v,1,(int64_t)kMaxAssetBytes,sz))bad=true;}else if(k!="url")bad=true;
  })||bad)return false;
  uint64_t a=0;
  if(!RoleOk(r)||!IsHex64Lower(h)||!IsAllowedFormat(f)||!sz||!VerifyFileSha256(BlobFilePath(d,h,f),h,a)||(int64_t)a!=sz)return false;
  if(n++)o+=',';
  o+="{\"role\":\""+r+"\",\"sha256\":\""+h+"\",\"size_bytes\":"+I((int64_t)a)+",\"format\":\""+f+"\",\"url\":\""+Url(c,h,f)+"\"}";
  return true;
 });
 o+=']';return ok;
}
void BuildManifestJson(const vector<ModelAssetRecord>&rows,SV d,SV c,S&oj,S&oe){
 S a="[";size_t n=0;
 for(const auto&x:rows){
  std::error_code ec;
  if(n>=kMaxManifestItems||!IsHex64Lower(x.sha256)||!IsAllowedFormat(x.format)||
     !fs::is_regular_file(BlobFilePath(d,x.sha256,x.format),ec))continue;
  S dj="[";size_t dn=0;
  bool dok=FJ::ForEachObjectInArray(x.depsJson.empty()?"[]":x.depsJson,[&](SV obj){
   S r,h,f;int64_t sz=0;bool bad=false;
   if(!FJ::Parse(obj,[&](SV k,SV v,bool st){
    if(k=="role"&&st)r=FJ::Str(v);else if(k=="sha256"&&st)h=FJ::Str(v);else if(k=="format"&&st)f=FJ::Str(v);
    else if(k=="size_bytes"&&!st){if(!In(v,1,(int64_t)kMaxAssetBytes,sz))bad=true;}else if(k!="url")bad=true;
   })||bad||dn>=kMaxAssetDeps||!RoleOk(r)||!IsHex64Lower(h)||!IsAllowedFormat(f)||
     !fs::is_regular_file(BlobFilePath(d,h,f),ec))return false;
   if(dn++)dj+=',';
   dj+="{\"role\":\""+r+"\",\"sha256\":\""+h+"\",\"size_bytes\":"+I(sz)+",\"format\":\""+f+"\",\"url\":\""+Url(c,h,f)+"\"}";
   return true;
  });
  if(!dok)continue;
  dj+=']';
  if(n++)a+=',';
  a+="{\"template_id\":"+I(x.templateId)+",\"version\":"+I(x.version)+",\"sha256\":\""+x.sha256+
     "\",\"size_bytes\":"+I(x.sizeBytes)+",\"format\":\""+x.format+"\",\"lod\":"+I(x.lod)+
     ",\"url\":\""+Url(c,x.sha256,x.format)+"\",\"deps\":"+dj+"}";
 }
 a+=']';oe=crypto::Sha256Hex(a);oj="{\"manifest_etag\":\""+oe+"\",\"assets\":"+a+"}";
}
bool EtagMatches(SV i,SV e)noexcept{
 if(i.size()>=2&&i[0]=='"'&&i.back()=='"')i=i.substr(1,i.size()-2);
 return !e.empty()&&i==e;
}
}

void RegisterAssetModule(HttpServer&http,Database&db){
 using namespace asset;
 auto rl=Policy::RateLimit,rp=Policy::ReadPull;
 http.Route("GET","/api/assets/manifest",false,[&db](int fd,const Request&r){
  if(!db.Connected())return E(fd,503,"db_down");
  int64_t lod=0;S sl=QV(r.query,"lod");if(!sl.empty()&&!In(sl,0,3,lod))return E(fd,400,"bad_lod");
  vector<int>tids;S csv=QV(r.query,"template_ids");
  if(!csv.empty()){
   std::set<int>u;
   for(size_t p=0,e;p<csv.size();p=e+1){e=csv.find(',',p);if(e==S::npos)e=csv.size();int64_t v=0;
    if(!In({csv.data()+p,e-p},1,0x7fffffffLL,v)||u.size()>=kMaxManifestItems)return E(fd,400,"bad_tids");
    u.insert((int)v);}
   tids.assign(u.begin(),u.end());
  }else{
   int64_t m=1,x=0,z=0;S sm=QV(r.query,"map_id"),sx=QV(r.query,"px"),sz=QV(r.query,"pz");
   if((!sm.empty()&&!In(sm,0,1000000,m))||(!sx.empty()&&!In(sx,-4096,4095,x))||(!sz.empty()&&!In(sz,-4096,4095,z)))return E(fd,400,"bad_parcel");
   if(!db.ListParcelTemplateIds((int)m,x*512000LL,(x+1)*512000LL-1,z*512000LL,(z+1)*512000LL-1,tids))return E(fd,500,"db_err");
  }
  vector<ModelAssetRecord>rows;if(!db.ListModelAssets(tids,(int)lod,rows))return E(fd,500,"db_err");
  S j,et;BuildManifestJson(rows,AssetDir(),AssetCdnBase(),j,et);
  S h="ETag: \""+et+"\"\r\nCache-Control: no-cache\r\n";
  bool m=EtagMatches(r.Header("If-None-Match"),et);HttpReplyEx(fd,m?304:200,kJ,m?"":j,h);
 },rp);

 http.Route("GET","/api/assets/blob/",true,[](int fd,const Request&r){
  SV p=r.path,t=p.size()>82?p.substr(17):SV{};
  if(t.size()<=65||t[64]!='.'||t.find('/')!=SV::npos||t.find("..")!=SV::npos||!IsHex64Lower(t.substr(0,64))||!IsAllowedFormat(t.substr(65)))return E(fd,400,"bad_blob");
  SV sh=t.substr(0,64),fm=t.substr(65);
  const char*ct=ContentTypeOf(fm);
  S h="ETag: \""+S(sh)+"\"\r\nCache-Control: public, max-age=31536000, immutable\r\n";
  if(EtagMatches(r.Header("If-None-Match"),sh))return HttpReplyEx(fd,304,ct,"",h);
  if(!HttpStreamFile(fd,BlobFilePath(AssetDir(),sh,fm),ct,h,kMaxAssetBytes))return E(fd,404,"not_found");
 },rp);

 http.Route("POST","/api/assets/register",false,[&db](int fd,const Request&r){
  if(!db.Connected())return E(fd,503,"db_down");
  AccountRecord me;if(int rc=auth::Authenticate(db,r,me);rc!=0)return E(fd,rc,"unauthorized");
  if(!me.isAdmin)return E(fd,403,"admin_required");
  int64_t tid=0,lod=0,ver=1;S sh,fm,dr;bool bad=false;
  if(!FJ::Parse(r.body,[&](SV k,SV v,bool st){
   if(k=="template_id"&&!st){if(!In(v,1,0x7fffffffLL,tid))bad=true;}
   else if(k=="lod"&&!st){if(!In(v,0,3,lod))bad=true;}
   else if(k=="version"&&!st){if(!In(v,1,0x7fffffffLL,ver))bad=true;}
   else if(k=="sha256"&&st)sh=FJ::Str(v);else if(k=="format"&&st)fm=FJ::Str(v);
   else if(k=="deps"&&!st)dr=S(v);else bad=true;
  })||bad||!tid||!IsHex64Lower(sh)||!IsAllowedFormat(fm))return E(fd,400,"bad_body");
  S d=AssetDir(),c=AssetCdnBase(),dn="[]";uint64_t a=0;
  if(!VerifyFileSha256(BlobFilePath(d,sh,fm),sh,a))return E(fd,400,"hash_err");
  if(!dr.empty()&&!ValidateDepsJson(dr,d,c,dn))return E(fd,400,"bad_deps");
  if(!db.UpsertModelAsset({(int)tid,(int)lod,(int)ver,sh,fm,"/api/assets/blob/"+sh+'.'+fm,dn,(long long)a}))return E(fd,500,"db_err");
  HttpReply(fd,200,kJ,"{\"template_id\":"+I(tid)+",\"lod\":"+I(lod)+",\"version\":"+I(ver)+",\"sha256\":\""+sh+"\",\"size_bytes\":"+I((int64_t)a)+"}");
 },rl);
}
