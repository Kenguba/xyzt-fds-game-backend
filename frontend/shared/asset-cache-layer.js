// L1-L4 Asset Cache & Manifest Reconciliation
const P=[2,3,5,7,11,13,17,19,23,29,31,37,41,43,47,53,59,61,67,71,73,79,83,89,97,101,103,107,109,113,127,131,137,139,149,151,157,163,167,173,179,181,191,193,197,199,211,223,227,229,233,239,241,251,257,263,269,271,277,281,283,293,307,311];
const K=Uint32Array.from(P,p=>((Math.cbrt(p)%1)*4294967296)|0), H0=Uint32Array.from(P.slice(0,8),p=>((Math.sqrt(p)%1)*4294967296)|0);
const ror=(v,n)=>(v>>>n)|(v<<(32-n));
export async function sha256Hex(buf,forceJs=false){
  const b=buf instanceof ArrayBuffer?new Uint8Array(buf):ArrayBuffer.isView(buf)?new Uint8Array(buf.buffer,buf.byteOffset,buf.byteLength):new TextEncoder().encode(String(buf));
  if(!forceJs&&globalThis.crypto?.subtle)return Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',b)),x=>x.toString(16).padStart(2,'0')).join('');
  const l=b.length,pd=new Uint8Array(((l+72)>>6)<<6);pd.set(b);pd[l]=128;const dv=new DataView(pd.buffer);dv.setUint32(pd.length-8,Math.floor(l/536870912));dv.setUint32(pd.length-4,(l*8)>>>0);
  const H=new Uint32Array(H0),W=new Uint32Array(64);
  for(let o=0;o<pd.length;o+=64){
    for(let i=0;i<16;i++)W[i]=dv.getUint32(o+i*4);
    for(let i=16;i<64;i++)W[i]=(W[i-16]+(ror(W[i-15],7)^ror(W[i-15],18)^(W[i-15]>>>3))+W[i-7]+(ror(W[i-2],17)^ror(W[i-2],19)^(W[i-2]>>>10)))|0;
    let[a,q,c,d,e,f,g,h]=H;
    for(let i=0;i<64;i++){const t1=(h+(ror(e,6)^ror(e,11)^ror(e,25))+((e&f)^(~e&g))+K[i]+W[i])|0,t2=((ror(a,2)^ror(a,13)^ror(a,22))+((a&q)^(a&c)^(q&c)))|0;h=g;g=f;f=e;e=(d+t1)|0;d=c;c=q;q=a;a=(t1+t2)|0;}
    H[0]+=a;H[1]+=q;H[2]+=c;H[3]+=d;H[4]+=e;H[5]+=f;H[6]+=g;H[7]+=h;
  }
  return Array.from(H,x=>(x>>>0).toString(16).padStart(8,'0')).join('');
}
export function createAssetCacheLayer(opts={}){
  const MC=(opts.memCapMB||128)*1048576,MM=opts.maxMem||160,IC=(opts.idbCapMB||200)*1048576,CS='fdsgame-static-v1';
  const mem=new Map(),mf=new Map(),inflight=new Map(),st={memHits:0,idbHits:0,csHits:0,misses:0,csWrites:0,bytesCached:0,unchanged:0,missing:0,changed:0,hashFailKeepOld:0};
  let mb=0,idbP=null,etag='',legacyPurged=0;
  try{for(const k of Object.keys(localStorage))if(k.startsWith('fds_ac_')){localStorage.removeItem(k);legacyPurged++;}}catch{}
  const reqP=r=>new Promise((s,j)=>{r.onsuccess=()=>s(r.result);r.onerror=()=>j(r.error);});
  const idb=()=>idbP||(idbP=new Promise(s=>{if(!globalThis.indexedDB)return s(null);const r=indexedDB.open('fdsgame_model_idb_v1',1);r.onupgradeneeded=()=>{if(!r.result.objectStoreNames.contains('models'))r.result.createObjectStore('models',{keyPath:'code'});};r.onsuccess=()=>s(r.result);r.onerror=()=>s(null);}));
  const getMem=k=>{if(!mem.has(k))return null;const e=mem.get(k);mem.delete(k);mem.set(k,e);st.memHits++;return e.v;};
  const delMem=k=>{if(mem.has(k)){mb-=mem.get(k).b;mem.delete(k);}};
  const putMem=(k,v,b=0)=>{delMem(k);const sz=b||v?.byteLength||1024;mem.set(k,{v,b:sz});mb+=sz;while(mem.size>MM||mb>MC)delMem(mem.keys().next().value);};
  const getIDB=async code=>{const db=await idb();if(!db)return null;try{const r=await reqP(db.transaction('models','readonly').objectStore('models').get(code));if(r)st.idbHits++;return r||null;}catch{return null;}};
  async function commitAtomic(rec,expHash){
    if(expHash&&rec.payload){const got=await sha256Hex(rec.payload);if(got!==expHash){st.hashFailKeepOld++;return{ok:false,reason:'hash_mismatch',got};}}
    const db=await idb();if(!db)return{ok:false,reason:'no_idb'};
    const rb=rec.bytes||rec.payload?.byteLength||JSON.stringify(rec.payload||'').length;
    const all=await new Promise(res=>{const arr=[];try{const req=db.transaction('models','readonly').objectStore('models').openCursor();req.onsuccess=()=>{const cur=req.result;if(!cur)return res(arr);const v=cur.value;arr.push({code:v.code,bytes:v.bytes||0,lastAccess:v.lastAccess||0});cur.continue();};req.onerror=()=>res(arr);}catch{res(arr);}});all.sort((a,b)=>a.lastAccess-b.lastAccess);
    let tot=all.reduce((s,x)=>s+(x.bytes||0),0)+rb;
    const tx=db.transaction('models','readwrite'),store=tx.objectStore('models');
    for(const o of all){if(tot<=IC)break;if(o.code!==rec.code){store.delete(o.code);tot-=(o.bytes||0);}}
    store.put({...rec,bytes:rb,lastAccess:Date.now()});await new Promise((s,j)=>{tx.oncomplete=s;tx.onerror=j;});return{ok:true,bytes:rb};
  }
  const toAbs=u=>!/^https?:\/\//i.test(u)&&globalThis.location?new URL(u,location.href).href:u,csOk=()=>typeof caches!=='undefined'&&(location?.protocol==='https:'||/^(localhost|127\.0\.0\.1)$/.test(location?.hostname||''));
  const _mk=u=>(u.split('/').pop()||'').replace(/\.[^.?#]+.*$/,'');
  const _recMeta=(abs,bytes,hk,buf=null)=>{const c=hk||_mk(abs),it=mf.get(c);if(!c)return;const rec={code:c,url:abs,version:it?.model_version||1,hash:it?.content_hash||'',bytes};if(buf instanceof ArrayBuffer&&bytes<=16*1048576)rec.payload=buf.slice(0);commitAtomic(rec).catch(()=>{});};
  async function getOrFetchStatic(url,fn,hk=''){
    const abs=toAbs(url),mh=getMem(abs);if(mh)return mh;
    if(inflight.has(abs))return inflight.get(abs);
    const p=(async()=>{
      const c=hk||_mk(abs),idbRec=c?await getIDB(c):null;
      if(idbRec?.payload instanceof ArrayBuffer&&idbRec.payload.byteLength){const b=idbRec.payload;st.bytesCached+=b.byteLength;putMem(abs,b,b.byteLength);return b;}
      const ok=csOk();
      if(ok)try{const m=await(await caches.open(CS)).match(abs);if(m){const b=await m.arrayBuffer();st.csHits++;st.bytesCached+=b.byteLength;putMem(abs,b,b.byteLength);_recMeta(abs,b.byteLength,hk,b);return b;}}catch{}
      st.misses++;const res=fn?await fn(url):await fetch(abs).then(r=>{if(!r.ok)throw Error(r.status);return r.arrayBuffer();});
      if(res?.byteLength){st.bytesCached+=res.byteLength;putMem(abs,res,res.byteLength);if(ok&&res instanceof ArrayBuffer)try{await(await caches.open(CS)).put(abs,new Response(res.slice(0)));st.csWrites++;}catch{}_recMeta(abs,res.byteLength,hk,res instanceof ArrayBuffer?res:null);}
      return res;
    })();
    inflight.set(abs,p);
    try{return await p;}finally{inflight.delete(abs);}
  }
  async function getOrFetchText(url,fn){
    const abs=toAbs(url),mh=getMem(abs);if(mh)return mh;const ok=csOk();
    if(ok)try{const m=await(await caches.open(CS)).match(abs);if(m){const t=await m.text();st.csHits++;st.bytesCached+=t.length;putMem(abs,t,t.length*2);return t;}}catch{}
    st.misses++;const t=fn?await fn(url):await fetch(abs).then(r=>{if(!r.ok)throw Error(r.status);return r.text();});
    if(typeof t==='string'){st.bytesCached+=t.length;putMem(abs,t,t.length*2);if(ok)try{await(await caches.open(CS)).put(abs,new Response(t));st.csWrites++;}catch{}}
    return t;
  }
  async function reconcileManifest(base=''){
    try{
      if(!etag){const sv=await getIDB('__mf__');if(sv?.etag){etag=sv.etag;(sv.items||[]).forEach(x=>mf.set(x.model_code,x));}}
      const r=await fetch((base||'')+'/api/models/manifest',{headers:etag?{'If-None-Match':etag}:{}});
      if(r.status===304)return{ok:true,status:304,manifestSize:mf.size};if(!r.ok)return{ok:false,status:r.status};
      etag=r.headers.get('etag')||etag;const j=await r.json();st.unchanged=st.missing=st.changed=0;
      const db=await idb(),by=new Map((db?await reqP(db.transaction('models','readonly').objectStore('models').getAll()).catch(()=>[]):[]).map(x=>[x.code,x]));
      const cs=csOk()?await caches.open(CS).catch(()=>null):null;
      for(const it of j.items||[]){mf.set(it.model_code,it);const cur=by.get(it.model_code);if(!cur)st.missing++;else if(!cur.hash||!it.content_hash||(cur.hash===it.content_hash&&cur.version===it.model_version))st.unchanged++;else{st.changed++;const u=it.asset_url||it.url;if(u){const a=toAbs(u);delMem(a);cs?.delete(a);}}}
      commitAtomic({code:'__mf__',etag,items:j.items||[],bytes:JSON.stringify(j.items||[]).length}).catch(()=>{});
      return{ok:true,status:200,count:mf.size,unchanged:st.unchanged,missing:st.missing,changed:st.changed};
    }catch(e){return{ok:false,error:String(e)};}
  }
  return{getMem,putMem,getIDB,commitAtomic,getOrFetchStatic,getOrFetchText,reconcileManifest,getPhysics:c=>mf.get(c)?.physics||null,getManifest:c=>mf.get(c)||null,stats:()=>({...st,memEntries:mem.size,memMB:+(mb/1048576).toFixed(2),idbCapMB:200,csName:CS,legacyPurged,manifestCount:mf.size})};
}
