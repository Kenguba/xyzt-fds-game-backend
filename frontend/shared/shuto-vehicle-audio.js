// 仪表+引擎声直接取自原版 SHUTO (index.html L6545-6573 镂空表盘, L700-709 specs, L879-905 rpm/load, L982-1241 makeMotor)
const SPECS={
  shuto_akari:{label:'AKARI R',car:0,final:3.73,radius:.346,gears:[3.16,3.24,2.22,1.63,1.29,1.04,.87,.74],idle:990,shift:8100,limit:8400,shiftTime:.096},
  shuto_kai:{label:'KAI GT',car:1,final:3.83,radius:.335,gears:[3.3,3.13,2.11,1.55,1.21,.97,.806],idle:895,shift:7370,limit:7700,shiftTime:.151},
  sports_cyber:{label:'CYBER',car:1,final:3.73,radius:.34,gears:[3.16,3.24,2.22,1.63,1.29,1.04,.87],idle:960,shift:8100,limit:8400,shiftTime:.096},
  sports:{label:'SPORTS',car:0,final:3.73,radius:.34,gears:[3.16,3.24,2.22,1.63,1.29,1.04,.87],idle:950,shift:7900,limit:8400,shiftTime:.10},
  sedan:{label:'SEDAN',car:1,final:3.65,radius:.35,gears:[3.2,3.1,2.05,1.48,1.15,.92,.78],idle:820,shift:6600,limit:7000,shiftTime:.16},
  heavy:{label:'HEAVY',car:0,final:4.10,radius:.45,gears:[3.5,3.4,2.2,1.55,1.18,.94,.79],idle:700,shift:4800,limit:5200,shiftTime:.22},
  two_wheel:{label:'MOTO',car:0,final:3.40,radius:.31,gears:[3.0,2.9,2.0,1.5,1.2,.98,.84],idle:1150,shift:9000,limit:9500,shiftTime:.09}
};
export function resolveVehicleAudioProfile(v){if(!v)return'sedan';const m=String(v.model||'').toLowerCase();if(m.includes('akari'))return'shuto_akari';if(m.includes('kai'))return'shuto_kai';if(m.includes('cyber'))return'sports_cyber';if(v.kind==='bike'||v.kind==='moped')return'two_wheel';if(/truck|bus|van|cargo|coach/.test(m))return'heavy';if(/sport|race|gt|coupe/.test(m))return'sports';return'sedan'}
function makeMotor(rate) {
  const tau=Math.PI*2,dt=1/rate,poles=f=>1-Math.exp(-tau*f*dt),decay=t=>Math.exp(-dt/t),clip=a=>a/(1+Math.abs(a)),sat=x=>Math.max(0,Math.min(1,x));
  function wave(p){const x=2*(p-Math.floor(p+.5)),a=4*x*(1-Math.abs(x));return a*(.775+.225*Math.abs(a));}
  let seed=1310033;function noise(){seed=(Math.imul(1664525,seed)+1013904223)|0;return seed*(1/2147483648);}
  function mode(hz,Q){const p=tau*hz*dt,a=Math.sin(p)/(2*Q),b0=a/(1+a),k1=2*Math.cos(p)/(1+a),k2=(a-1)/(1+a);let z1=0,z2=0;return x=>{const v=x*b0,y=v+z1;z1=k1*y+z2;z2=k2*y-v;return y;};}
  function tube(ms,cut,fb){const d=new Float32Array(Math.round(rate*ms/1000)),c=poles(cut);let h=0,t=0;return x=>{const y=d[h];t+=c*(y-t);d[h++]=x+fb*t;if(h===d.length)h=0;return t;};}
  const pipeL=tube(4.26,2400,-.48),pipeR=tube(5.07,2100,-.415),wallL=tube(39.2,3540,.38),wallR=tube(66.7,2880,.31);
  const low=mode(108,1.6),mid=mode(235,1.1),growl=mode(527,1.44),airbox=mode(1135,1.32),rasp=mode(1580,1.8),turbine=mode(3410,4.2);
  const skidL=mode(835,7),skidR=mode(1090,9),rub=mode(475,2.4),thud=mode(74,1.32),crunch=mode(486,2.04),metal=mode(2740,6.32);
  const chest=mode(156,.92),intakeAir=mode(743,1.05),gearbox=mode(2600,.81),collector=mode(305,1.9),longHeader=mode(831,2.38),tail=mode(133,1.3);
  const revSmooth=poles(10),smooth=poles(6),slow=poles(.57),air=poles(350),pDecay=decay(.00103),pRise=poles(2100),dBlast=decay(.042),dChirp=decay(.129);
  const dHit=decay(.10),dKnock=decay(.021),muffle=poles(3400),rumble=poles(16),road=poles(2490),wobble=poles(26),shiftRelease=decay(.048),shake=decay(.026);
  let rpm=900,load=0,slip=0,wet=0,speed=0,boost=0,car=0,crank=0,cylinder=0,spikeL=0,spikeR=0,pressureL=0,pressureR=0,growlL=0,growlR=0,hum=0,airL=0,airR=0;
  let flutter=0,exhaustPop=0,impact=0,knock=0,impactPhase=0,skidPhase=0,hiss=0,dcL=0,dcR=0,turbinePhase=0,flutterPhase=0,tireCycle=0,burst=0,burstTimer=0;
  let nearL=0,nearR=0,nearHz=110,nearPhase=0,fuel=1,variation=0,idle=0,vacuum=0,valve=0,shiftCut=0,skidPitch=0;
  let command={rpm:900,load:0,slip:0,wet:0,speed:0,car:0,impact:0,gear:1};
  const seq=[.77,1.155,1.11,.816,1.09,1.01];
  function set(next){
    if(next.impact>command.impact+.09){impact=Math.max(impact,next.impact);knock=Math.max(knock,next.impact);impactPhase=0;}
    if(next.gear!==command.gear&&rpm>2400&&speed>.12){if(load>.38&&boost>.24)burstTimer=Math.round(rate*(.066+noise()*.013));shiftCut=.82*load;exhaustPop=Math.max(exhaustPop,.096+(.71+noise()*.105)*load);flutter=Math.max(flutter,.45*boost);}
    if(next.load<command.load-.23&&boost>.22&&rpm>3300){flutter=boost;burstTimer=Math.round(rate*.082);exhaustPop=Math.max(exhaustPop,.44*boost);flutterPhase=0;}
    if(next.boostPulse){boost=Math.max(boost,.75);exhaustPop=Math.max(exhaustPop,.55);}
    command=next;
  }
  function render(left,right){
    const c=command,targetSpeed=Math.min(1.35,Math.abs(c.speed)/64),squeal=c.slip*sat(Math.abs(c.speed)/8);
    for(let i=0;i<left.length;i++){
      rpm+=revSmooth*(c.rpm-rpm);load+=smooth*(c.load-load);slip+=smooth*(squeal-slip);car+=smooth*(c.car-car);speed+=smooth*(targetSpeed-speed);wet+=smooth*(c.wet-wet);
      const rev=sat((rpm-850)/7500);boost+=slow*(load*(.21+.79*rev)-boost);
      const nl=noise(),nr=noise(),n=(nl+nr)*.5;idle+=wobble*(n-idle);vacuum+=slow*(n-vacuum);
      crank+=rpm*(1+variation+idle*(.31-.21*load)+vacuum*(4.5-3.9*rev))*dt/20;
      if(crank>=1){crank-=1;cylinder=(cylinder+1)%6;variation=noise()*(.006+.026*(1-load));fuel=(.73+.42*load+.17*rev)*seq[cylinder]*(1+noise()*(.183-.092*load));if(cylinder&1)spikeL+=fuel;else spikeR+=fuel;if(load<.075&&rev>.52&&noise()>.985)exhaustPop+=.135;}
      spikeL*=pDecay;spikeR*=pDecay;pressureL+=pRise*(spikeL-pressureL);pressureR+=pRise*(spikeR-pressureR);
      const rawL=pressureL*(1+nl*.51),rawR=pressureR*(1+nr*.54),backL=pipeL(rawL),backR=pipeR(rawR),manifolds=rawL+rawR-.55*(backL+backR),banks=rawL-rawR+.59*(backL-backR),charge=manifolds+(.52-car*.46)*banks,co=(cylinder+crank)/3;
      const body=(low(charge)*1.18+mid(charge)*.83+growl(charge)*.68)*(1-car)+(tail(charge)*.81+collector(charge)*1.21+longHeader(charge)*1.08)*car;
      const intake=airbox(manifolds*(.41+.99*load)),upper=rasp(charge)*(.21+.29*rev+.16*car),torque=(.153+.346*load+.106*boost+.057*rev)*(1-shiftCut);
      shiftCut*=shiftRelease;
      const mech=(.032+car*.013)*wave(co)+.021*wave(co*2)+(.012-.01*car)*wave((cylinder+crank)*.5)+(.008+car*.012)*wave(co*4);
      hum+=air*(n-hum);
      const ind=chest(n)*2.18+intakeAir(n)*1.31+gearbox(n)*.27,dry=clip((body+intake*.45+upper+.19*charge)*2.28)*torque+mech*(.62+.63*rev)+(ind+hum*.59)*(.057+torque*(.39+.47*charge)),sp=.115*torque;
      growlL+=muffle*(dry+sp*(backL-backR+banks*.38)-growlL);growlR+=muffle*(dry+sp*(backR-backL-banks*.38)-growlR);
      turbinePhase+=(730+boost*1755+rev*420)*dt;flutterPhase+=(9+flutter*12)*dt;valve+=road*(n-valve);hiss+=air*(n-hiss);
      const whistle=.012*wave(turbinePhase)*boost+turbine(n)*boost*.128,blowOff=(n-valve)*flutter*(.205+.154*wave(flutterPhase));
      if(burstTimer>0&&--burstTimer===0)burst=.37+.11*noise();
      const crackle=(exhaustPop+burst)*((hiss*1.91+n*.31)+.211*wave(co*.5));burst*=shake;exhaustPop*=dBlast;flutter*=dChirp;
      skidPitch+=wobble*(nr-skidPitch);skidPhase+=dt*(595+290*slip+260*speed+1650*skidPitch);
      const skid=slip*slip*(1-.29*wet),scrub=rub(n)*.398*slip+(.153*(wave(skidPhase)+.33*wave(1.84*skidPhase))+.029*n)*skid;
      const rubberL=skidL(nl)*1.12*skid,rubberR=skidR(nr)*1.16*skid;
      airL+=air*(nl-airL);airR+=air*(nr-airR);tireCycle+=speed*29.55*dt;
      const wind=speed*(.07+.06*speed),tread=speed*.013*(wave(tireCycle*2)+.66*wave(tireCycle*5));
      const wL=airL*wind,wR=airR*wind;
      nearL+=smooth*((c.passL||0)-nearL);nearR+=smooth*((c.passR||0)-nearR);nearHz+=smooth*((c.passHz||110)-nearHz);nearPhase+=nearHz*dt;
      const passing=.135*wave(nearPhase)+.079*wave(nearPhase*2)+.037*wave(nearPhase*3)+.37*ind+.48*hum;
      impactPhase+=(55+89*impact)*dt;const crash=(thud(n)*5.14+crunch(n)*2.26+metal(n)*1.32+.60*wave(impactPhase))*impact+knock*1.06*n;impact*=dHit;knock*=dKnock;
      const center=whistle+blowOff+crackle+scrub+crash+tread,oL=growlL+center+rubberL+wL+nearL*passing,oR=growlR+center+rubberR+wR+nearR*passing;
      const lf=oL+.27*wallL(oR),rf=oR+.24*wallR(oL);dcL+=rumble*(lf-dcL);dcR+=rumble*(rf-dcR);
      left[i]=clip(1.64*(lf-dcL));right[i]=clip(1.64*(rf-dcR));
    }
  }
  return{set,render};
}
const WORKLET_SRC=`${makeMotor.toString()}\nclass Motor extends AudioWorkletProcessor{constructor(){super();this.m=makeMotor(sampleRate);this.port.onmessage=({data:d})=>{if(d?.w){WebAssembly.instantiate(d.w,{env:Math}).then(r=>{const x=r.instance.exports,b=x.memory.buffer,F=Float32Array;x.init(sampleRate);this.w=[x,b,new F(b,x.outL(),2048),new F(b,x.outR(),2048)];this.port.postMessage(1)}).catch(()=>{});return}this.w?this.w[0].set(d.rpm||900,d.load||0,d.slip||0,d.wet||0,d.speed||0,d.car||0,d.impact||0,d.gear||1,+!!d.boostPulse,d.passL||0,d.passR||0,d.passHz||110):this.m.set(d)}}process(i,o){const[L,R=L]=o[0],w=this.w;if(w){const x=w[0],nb=x.memory.buffer,F=Float32Array;if(nb!==w[1]){w[1]=nb;w[2]=new F(nb,x.outL(),2048);w[3]=new F(nb,x.outR(),2048);}const n=L.length;x.render(n);L.set(w[2].subarray(0,n));if(R!==L)R.set(w[3].subarray(0,n))}else this.m.render(L,R);return true}}\nregisterProcessor('shuto-motor',Motor);`;
const unit=x=>Math.max(0,Math.min(1,x)),damp=(a,b,k,dt)=>a+(b-a)*(1-Math.exp(-k*dt));

export function createShutoVehicleCluster(){
  let ctx=null,node=null,gain=null,push=null,backend='none',activeVehicle=null,activeProfile='sedan',muted=true,lastCmd='',lastDraw='',lastDrawTs=0;
  let pendingImpact=0,pendingBoost=0,impactCount=0,boostCount=0;
  const s={gear:1,rpm:900,load:0,shift:0,shiftHold:0,wheelspin:0};
  const cv=document.createElement('canvas');cv.id='shutoDriveHud';
  cv.style.cssText='position:fixed;right:16px;bottom:16px;width:min(46vw,250px);height:auto;aspect-ratio:250/210;z-index:38;visibility:hidden;pointer-events:none;contain:layout paint;background:transparent';
  document.body.appendChild(cv);const g=cv.getContext('2d');
  let cachedW=250,cachedH=210;
  const syncSize=()=>{cachedW=cv.clientWidth||250;cachedH=cv.clientHeight||Math.round(cachedW*210/250);};
  if(typeof ResizeObserver!=='undefined')new ResizeObserver(syncSize).observe(cv);else addEventListener('resize',syncSize);
  let _bgGrad=null;
  function draw(kmh,rpm,gear,label,limit){
    const dpr=Math.min(2,devicePixelRatio||1),W=cachedW||250,H=cachedH||210,pw=Math.round(W*dpr),ph=Math.round(H*dpr);
    if(cv.width!==pw||cv.height!==ph){cv.width=pw;cv.height=ph;}
    const sc=W/250;g.setTransform(dpr*sc,0,0,dpr*sc,0,0);g.clearRect(0,0,250,210);
    const white='#f4f8ff',amber='#ffb02e',dim='#b9c9dc',dark='#10161f',rad=Math.PI/180;
    const text=(t,x,y,sz,b=700,col=white,al='center',it=false,tr=0)=>{g.font=(it?'italic ':'')+b+' '+sz+'px Arial,sans-serif';g.textBaseline='middle';g.textAlign=al;g.fillStyle=col;if('letterSpacing'in g)g.letterSpacing=tr+'px';g.fillText(t,x,y);if('letterSpacing'in g)g.letterSpacing='0px';};
    const arc=(x,y,r,a,b2,col,w)=>{g.beginPath();g.arc(x,y,r,a*rad,b2*rad);g.strokeStyle=col;g.lineWidth=w;g.stroke();};
    const line=(x1,y1,x2,y2,col,w)=>{g.beginPath();g.moveTo(x1,y1);g.lineTo(x2,y2);g.strokeStyle=col;g.lineWidth=w;g.stroke();};
    g.save();g.translate(125,108);g.save();g.scale(118,100);
    if(!_bgGrad){_bgGrad=g.createRadialGradient(0,0,0,0,0,1);_bgGrad.addColorStop(0,'rgba(4,10,18,.62)');_bgGrad.addColorStop(.58,'rgba(4,10,18,.34)');_bgGrad.addColorStop(1,'rgba(4,10,18,0)');}g.fillStyle=_bgGrad;g.fillRect(-1,-1,2,2);g.restore();
    const charge=Math.min(1,rpm/limit),red=charge>.93?'#ff664d':amber,a=158,b=392;
    arc(0,0,104,a,b,'#e2f0ff58',1.1);arc(0,0,97,a,b,'#0d172782',8);
    for(let j=0;j<54;j++){const f=j/54;arc(0,0,97,a+f*(b-a),a+(f+.0144)*(b-a),f<charge?red:f>=.87?'#fa574b':'#ebf2ff65',7.8);}
    for(let i=0;i<=9;i++){const an=(a+(b-a)*i/9)*rad,xx=Math.cos(an),yy=Math.sin(an);line(85*xx,85*yy,90*xx,90*yy,i>=8?'#ff6452':white,1.6);text(i+'',77*xx,77*yy,10,800,i>=8?'#ff8876':'#ddeaf7','center',true);}
    const u=(a+(b-a)*charge)*rad;line(Math.cos(u)*87,Math.sin(u)*87,Math.cos(u)*110,Math.sin(u)*110,white,2.9);
    g.save();g.transform(1,0,-.17,1,0,0);const disp=String(kmh).padStart(3,'0');for(let i=0;i<3;i++)text(disp[i],-38+i*38,0,67,900,i<3-String(kmh).length?'#ffffff38':white,'center',false,-2);g.restore();
    text('KM/H',-16,43,12,800,dim,'center',true,1.4);g.beginPath();g.moveTo(15,30);g.lineTo(47,30);g.lineTo(41,56);g.lineTo(9,56);g.closePath();g.fillStyle=red;g.fill();
    text(String(gear),28,44,20,900,dark,'center',true);text(label,-1,79,12,800,white,'center',true,2.1);g.restore();
  }
  async function ensureAudio(){
    if(node)return true;const AC=window.AudioContext||window.webkitAudioContext;if(!AC)return false;
    try{
      if(!ctx)ctx=new AC();
      if(ctx.audioWorklet&&window.AudioWorkletNode){
        const local=location?.protocol==='file:',url=local?'data:text/javascript;charset=utf-8,'+encodeURIComponent(WORKLET_SRC):URL.createObjectURL(new Blob([WORKLET_SRC],{type:'text/javascript'}));
        try{await ctx.audioWorklet.addModule(url);node=new AudioWorkletNode(ctx,'shuto-motor',{outputChannelCount:[2]});push=d=>node.port.postMessage(d);backend='worklet';node.port.onmessage=e=>{if(e.data===1)backend='worklet_wasm'};if(!local&&self.WebAssembly)fetch(new URL('./wasm/shuto_motor.wasm',import.meta.url)).then(r=>r.ok&&r.arrayBuffer()).then(w=>w&&node?.port.postMessage({w},[w])).catch(()=>{});}catch(_){}
        finally{if(!local)URL.revokeObjectURL(url);}
      }
      if(!node&&ctx.createScriptProcessor){
        const m=makeMotor(ctx.sampleRate);node=ctx.createScriptProcessor(2048,0,2);
        node.onaudioprocess=e=>m.render(e.outputBuffer.getChannelData(0),e.outputBuffer.getChannelData(1));push=m.set;backend='script_processor';
      }
      if(!node)return false;
      gain=ctx.createGain();gain.gain.value=0;node.connect(gain);gain.connect(ctx.destination);return true;
    }catch(_){ctx=null;node=null;backend='none';return false;}
  }
  function setDriving(v){
    activeVehicle=v||null;
    if(activeVehicle){
      activeProfile=resolveVehicleAudioProfile(activeVehicle);const p=SPECS[activeProfile];s.gear=1;s.rpm=p.idle;s.load=0;s.shift=0;s.shiftHold=0;
      muted=false;lastDraw='';lastDrawTs=0;cv.style.visibility='visible';syncSize();
      ensureAudio().then(ok=>{if(ok&&activeVehicle){ctx.resume?.().catch(()=>{});gain.gain.setTargetAtTime(.9,ctx.currentTime,.08);}});
    }else{muted=true;cv.style.visibility='hidden';lastCmd='';lastDraw='';if(ctx&&gain)gain.gain.setTargetAtTime(0,ctx.currentTime,.05);}
  }
  function update(dt=1/60,state={}){
    if(!activeVehicle)return;
    const p=SPECS[activeProfile],spd=state.speed||0,speedMs=Math.abs(spd),revGear=spd<-.2,h=Math.min(.05,Math.max(.001,dt));
    const throt=state.throttle!==undefined?Math.max(0,state.throttle):(speedMs>.5?.35:0),brk=state.braking?1:0,demand=Math.min(1,throt+(state.boostLeft>0?.45:0));
    const revScale=p.final*60/(2*Math.PI*p.radius);if(s.shift>0)s.shift=Math.max(0,s.shift-h);if(s.shiftHold>0)s.shiftHold=Math.max(0,s.shiftHold-h);
    let ratio=p.gears[Math.max(0,s.gear)];const coupled=speedMs*revScale*ratio;
    if(!revGear&&!s.shiftHold&&speedMs>.3){
      let next=s.gear;
      if(coupled>p.shift*(.69+demand*.31)&&next<p.gears.length-1)next++;
      else if(next>1&&speedMs*revScale*p.gears[next-1]<p.shift*(.47+demand*.285))next--;
      if(next!==s.gear){s.gear=next;ratio=p.gears[next];s.shift=p.shiftTime;s.shiftHold=.26;}
    }else if(speedMs<.3)s.gear=1;
    const rev=Math.max(speedMs*revScale*ratio,p.idle+demand*2440*unit(1-speedMs*.039));
    const power=demand*(s.shift>0?.16:1)*(revGear?.53:1);
    s.rpm=damp(s.rpm,Math.max(p.idle,Math.min(p.limit,rev)),s.shift?23:15,h);
    s.load=damp(s.load,brk?0:power,21,h);
    const gearDisp=speedMs<.08&&demand<.05?'N':revGear?'R':s.gear,kmh=Math.round(speedMs*3.6);
    const now=performance.now(),dKey=kmh+','+(s.rpm/60|0)+','+gearDisp+','+p.label;
    if(dKey!==lastDraw&&(now-lastDrawTs>=50||lastDraw==='')){lastDraw=dKey;lastDrawTs=now;draw(kmh,s.rpm,gearDisp,p.label,p.limit);}
    if(push){
      const cmd={rpm:s.rpm,gear:revGear?-1:gearDisp==='N'?0:s.gear,load:s.load,slip:state.drifting?Math.min(1,.45+Math.abs(state.latVel||0)*.12):0,wet:0,car:p.car,speed:speedMs,impact:pendingImpact,boostPulse:pendingBoost>0};
      pendingImpact=0;pendingBoost=0;
      const key=[cmd.rpm|0,cmd.gear,cmd.load.toFixed(2),cmd.slip.toFixed(2),cmd.speed|0,cmd.wet.toFixed(1),cmd.impact.toFixed(2),cmd.boostPulse?1:0].join(',');
      if(key!==lastCmd){lastCmd=key;push(cmd);}
    }
  }
  return{profiles:Object.keys(SPECS),setDriving,update,triggerBoost(str=1){pendingBoost=Math.max(pendingBoost,str);boostCount++;},triggerImpact(intensity=.5){pendingImpact=Math.max(pendingImpact,Math.min(1,Math.max(.15,intensity)));impactCount++;},isMuted:()=>muted,getState:()=>({active:!!activeVehicle,profile:activeProfile,muted,segments:54,backend,rpm:Math.round(s.rpm),gear:s.gear,load:+s.load.toFixed(2),impactCount,boostCount})};
}
