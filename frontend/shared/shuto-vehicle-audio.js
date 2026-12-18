// 仪表+引擎声直接取自原版 SHUTO (shuto-edenfall index.html): instruments() L6545-6573 镂空表盘, makeMotor() L982-1241 六缸合成(去水/轨/飞环境声)
const PROFILES={shuto_akari:{label:'AKARI R',car:0,limit:8400},shuto_kai:{label:'KAI GT',car:1,limit:7700},sports_cyber:{label:'CYBER',car:1,limit:8400},sports:{label:'SPORTS',car:0,limit:8400},sedan:{label:'SEDAN',car:1,limit:7000},heavy:{label:'HEAVY',car:0,limit:5200},two_wheel:{label:'MOTO',car:0,limit:9500}};
export function resolveVehicleAudioProfile(v){if(!v)return'sedan';const m=String(v.model||'').toLowerCase();if(m.includes('akari'))return'shuto_akari';if(m.includes('kai'))return'shuto_kai';if(m.includes('cyber'))return'sports_cyber';if(v.kind==='bike'||v.kind==='moped')return'two_wheel';if(/truck|bus|van|cargo|coach/.test(m))return'heavy';if(/sport|race|gt|coupe/.test(m))return'sports';return'sedan'}
const MOTOR_SRC=`  function makeMotor(rate) {
    const tau = Math.PI * 2;
    const dt = 1/rate;
    const poles = f => 1 - Math.exp(-tau*f*dt);
    const decay = t => Math.exp(-dt/t);
    const clip = a => a / (1 + Math.abs(a));
    const saturate = x => Math.max(0, Math.min(1, x));
    // Low-cost phase-continuous oscillator in cycles.
    function wave(phase) {
      const x = 2*(phase-Math.floor(phase+.5));
      const a = 4*x*(1-Math.abs(x));
      return a*(.775+.225*Math.abs(a));
    }
    let seed = 1310033;
    function noise() {
      seed = (Math.imul(1664525,seed)+1013904223) | 0;
      return seed * (1/2147483648);
    }
    function mode(hz,Q) {
      const phase = tau * hz * dt, a = Math.sin(phase)/(2*Q);
      const b0 = a/(1+a), k1 = 2*Math.cos(phase)/(1+a), k2=(a-1)/(1+a);
      let z1 = 0, z2 = 0;
      return x => {
        const v = x*b0;
        const y = v + z1;
        z1 = k1*y + z2;
        z2 = k2*y - v;
        return y;
      };
    }
    function tube(ms,cutoff,feedback) {
      const data = new Float32Array(Math.round(rate*ms/1000));
      let head = 0, tone = 0;
      const c = poles(cutoff);
      return x => {
        const y = data[head];
        tone += c*(y-tone);
        data[head++] = x + feedback*tone;
        if (head === data.length) head = 0;
        return tone;
      };
    }
    const pipeL = tube(4.26,2400,-.48), pipeR = tube(5.07,2100,-.415);
    const wallL = tube(39.2,3540,.38), wallR = tube(66.7,2880,.31);
    const low = mode(108,1.6), mid = mode(235,1.1), growl = mode(527,1.44);
    const airbox = mode(1135,1.32), rasp = mode(1580,1.8), turbine = mode(3410,4.2);
    const skidL = mode(835,7), skidR = mode(1090,9), rub = mode(475,2.4);
    const thud = mode(74,1.32), crunch = mode(486,2.04), metal = mode(2740,6.32);
    const dropsL = mode(3530,2.2), dropsR = mode(4170,2.4);
    const revSmooth = poles(10), smooth=poles(6), slow=poles(.57), air=poles(350);
    const pDecay=decay(.00103), pRise=poles(2100), dBlast=decay(.042), dChirp=decay(.129);
    const dHit=decay(.10), dKnock=decay(.021), dGrain=decay(.0052);
    const muffle = poles(3400), rumble = poles(16), road=poles(2490), wobble=poles(26);
    let rpm=900, load=0, slip=0, wet=0, speed=0, boost=0, car=0;
    let crank=0, cylinder=0, spikeL=0, spikeR=0, pressureL=0, pressureR=0;
    let growlL=0,growlR=0, hum=0, airL=0, airR=0, roadL=0, roadR=0;
    let flutter=0, exhaustPop=0, impact=0, knock=0, impactPhase=0;
    let skidPhase=0, skidPitch=0, hiss=0, grainL=0, grainR=0, dcL=0, dcR=0;
    let turbinePhase=0, flutterPhase=0, tireCycle=0, burst=0, burstTimer=0;
    let nearL=0, nearR=0, nearHz=110, nearPhase=0;
    let fuel=1, variation=0, idle=0, vacuum=0, valve=0, shiftCut=0;
    const chest=mode(156,.92), intakeAir=mode(743,1.05), gearbox=mode(2600,.81);
    const collector=mode(305,1.9), longHeader=mode(831,2.38), tail=mode(133,1.3);
    const shiftRelease=decay(.048), shake=decay(.026);
    let command = {rpm:900,load:0,slip:0,wet:0,speed:0,car:0,impact:0,gear:1};
    const sequence = [.77,1.155,1.11,.816,1.09,1.01];
    function set(next) {
      if (next.impact > command.impact+.09) {
        impact = Math.max(impact,next.impact);
        knock = Math.max(knock,next.impact);
        impactPhase = 0;
      }
      if (next.gear !== command.gear && rpm>2400 && speed>.12) {
        if(load>.38 && boost>.24)burstTimer = Math.round(rate*(.066+noise()*.013));
        shiftCut = .82*load;
        exhaustPop = Math.max(exhaustPop,.096 + (.71+noise()*.105)*load);
        flutter = Math.max(flutter,.45*boost);
      }
      if (next.load<command.load-.23 && boost>.22 && rpm>3300) {
        flutter = boost;
        burstTimer=Math.round(rate*.082);
        exhaustPop = Math.max(exhaustPop, .44*boost);
        flutterPhase=0;
      }
      command = next;
    }
    function render(left,right) {
      const c=command;
      const targetSpeed = Math.min(1.35,Math.abs(c.speed)/64);
      const squeal = c.slip * saturate(Math.abs(c.speed)/8);
      for (let i=0;i<left.length;i++) {
        rpm += revSmooth*(c.rpm-rpm);
        load += smooth*(c.load-load);
        slip += smooth*(squeal-slip);
        car += smooth*(c.car-car);
        speed += smooth*(targetSpeed-speed);
        wet += smooth*(c.wet-wet);
        const rev=saturate((rpm-850)/7500);
        boost += slow*(load*(.21 + .79*rev)-boost);
        const nl=noise(), nr=noise();
        const n=(nl+nr)*.5;
        idle += wobble*(n-idle);
        vacuum += slow*(n-vacuum);
        // Every 120 degrees of crank rotation a cylinder charges its primary.
        // Alternating banks, unequal header lengths and changing gas velocity
        // produce the exhaust note without prerecorded samples.
        crank += rpm*(1+variation + idle*(.31-.21*load) + vacuum*(4.5-3.9*rev))*dt/20;
        if (crank >= 1) {
          crank -= 1;
          cylinder = (cylinder+1)%6;
          variation = noise()*(.006 + .026*(1-load));
          fuel = (.73 + .42*load + .17*rev)*sequence[cylinder]*(1+noise()*(.183-.092*load));
          if (cylinder & 1) spikeL += fuel; else spikeR += fuel;
          if (load < .075 && rev>.52 && noise() > .985) exhaustPop += .135;
        }
        spikeL *= pDecay; spikeR *= pDecay;
        pressureL += pRise*(spikeL-pressureL);
        pressureR += pRise*(spikeR-pressureR);
        const rawL=pressureL*(1+nl*.51), rawR=pressureR*(1+nr*.54);
        const backL = pipeL(rawL), backR = pipeR(rawR);
        const manifolds = rawL+rawR - .55*(backL+backR);
        const banks = rawL-rawR + .59*(backL-backR);
        const charge = manifolds + (.52-car*.46)*banks;
        const crankOrder = (cylinder + crank)/3;
        const v6 = low(charge)*1.18 + mid(charge)*.83 + growl(charge)*.68;
        const straightSix = tail(charge)*.81 + collector(charge)*1.21 + longHeader(charge)*1.08;
        const body = v6+(straightSix-v6)*car;
        const intake = airbox(manifolds*(.41+.99*load));
        const upper = rasp(charge)*(.21+.29*rev+.16*car);
        // Combustion transient plus reflected pulses. Independent crank orders
        // avoid a pure constant-pitch whine at wide open throttle.
        const torque = (.153 + .346*load + .106*boost + .057*rev)*(1-shiftCut);
        shiftCut*=shiftRelease;
        const mechanical = (.032+car*.013)*wave(crankOrder) + .021*wave(crankOrder*2)
          + (.012-.01*car)*wave((cylinder+crank)*.5) + (.008+car*.012)*wave(crankOrder*4);
        hum += air*(n-hum);
        const induction = chest(n)*2.18 + intakeAir(n)*1.31 + gearbox(n)*.27;
        const dry = clip((body + intake*.45 + upper + .19*charge)*2.28)*torque
          + mechanical*(.62+.63*rev)
          + (induction + hum*.59)*(.057 + torque*(.39+.47*charge));
        const spread=.115*torque;
        growlL += muffle*(dry + spread*(backL-backR + banks*.38)-growlL);
        growlR += muffle*(dry + spread*(backR-backL - banks*.38)-growlR);
        // Turbo spool, blow-off valve and the short overrun pop on an upshift.
        turbinePhase += (730+boost*1755+rev*420)*dt;
        flutterPhase += (9+flutter*12)*dt;
        const hissBand = turbine(n);
        valve += road*(n-valve);
        const whistle = .012*wave(turbinePhase)*boost + hissBand*boost*.128;
        const blowOff = (n-valve)*flutter*(.205+.154*wave(flutterPhase));
        hiss += air*(n-hiss);
        if(burstTimer > 0 && --burstTimer===0) burst=.37+.11*noise();
        const crackle = (exhaustPop + burst)*((hiss*1.91+n*.31) + .211*wave(crankOrder*.5));
        burst*=shake;
        exhaustPop *= dBlast;
        flutter *= dChirp;
        // Rubber and road. The two shoulder bands run at slightly different
        // resonances and the continuous squeal is frequency-modulated by slip.
        skidPitch += wobble*(nr-skidPitch);
        skidPhase += dt*(595+290*slip + 260*speed + 1650*skidPitch);
        const squeak=wave(skidPhase)+.33*wave(1.84*skidPhase);
        const skid = slip*slip * (1-.29*wet);
        const scrub = rub(n)*.398*slip + (.153*squeak + .029*n)*skid;
        const rubberL = skidL(nl)*1.12*skid, rubberR=skidR(nr)*1.16*skid;
        airL += air*(nl-airL); airR += air*(nr-airR);
        roadL += road*(nl-roadL); roadR += road*(nr-roadR);
        tireCycle += speed*29.55*dt;
        const wind = speed*(.21+.19*speed);
        const spray = Math.sqrt(speed)*(.065+.118*wet);
        const tread = speed*.013*(wave(tireCycle*2)+.66*wave(tireCycle*5));
        // Discrete resonant drops above diffuse rain.
        if (nl > .998) grainL = wet*nr*nr;
        if (nr > .998) grainR = wet*nl*nl;
        grainL *= dGrain; grainR *= dGrain;
        const drizzleL=dropsL(nl)*(.043*wet+.168*grainL) + .059*wet*roadL;
        const drizzleR=dropsR(nr)*(.043*wet+.168*grainR) + .059*wet*roadR;
        const weatherL = airL*wind+roadL*spray+drizzleL;
        const weatherR = airR*wind+roadR*spray+drizzleR;
        nearL += smooth*((c.passL||0)-nearL);
        nearR += smooth*((c.passR||0)-nearR);
        nearHz += smooth*((c.passHz||110)-nearHz);
        nearPhase += nearHz*dt;
        const passing=.135*wave(nearPhase)+.079*wave(nearPhase*2)
          +.037*wave(nearPhase*3)+.37*induction+.48*hum+.11*wet*valve;
        impactPhase += (55 + 89*impact)*dt;
        const crash = (thud(n)*5.14 + crunch(n)*2.26 + metal(n)*1.32
          + .60*wave(impactPhase))*impact + knock*1.06*n;
        impact *= dHit; knock *= dKnock;
        const center=whistle+blowOff+crackle+scrub+crash+tread;
        let outL=growlL+center+rubberL+weatherL+nearL*passing;
        let outR=growlR+center+rubberR+weatherR+nearR*passing;
        const lf=outL+.27*wallL(outR);
        const rf=outR+.24*wallR(outL);
        dcL += rumble*(lf-dcL);
        dcR += rumble*(rf-dcR);
        left[i]=clip(1.64*(lf-dcL));
        right[i]=clip(1.64*(rf-dcR));
      }
    }
    return {set,render};
  }
class Motor extends AudioWorkletProcessor{constructor(){super();this.motor=makeMotor(sampleRate);this.port.onmessage=e=>this.motor.set(e.data)}process(i,o){this.motor.render(o[0][0],o[0][1]||o[0][0]);return true}}
registerProcessor('shuto-motor',Motor);`;
export function createShutoVehicleCluster(){
 let ctx=null,node=null,gain=null,activeVehicle=null,activeProfile='sedan',muted=true,lastCmd='',lastDraw='',lastDrawTs=0;
 const cv=document.createElement('canvas');cv.id='shutoDriveHud';
 cv.style.cssText='position:fixed;right:16px;bottom:16px;width:min(46vw,250px);height:auto;aspect-ratio:250/210;z-index:38;display:none;pointer-events:none;background:transparent';
 document.body.appendChild(cv);const g=cv.getContext('2d');
 function draw(kmh,rpm,gear,label,limit){
  const dpr=Math.min(2,devicePixelRatio||1),W=cv.clientWidth||250,H=cv.clientHeight||210;
  const pw=Math.round(W*dpr),ph=Math.round(H*dpr);if(cv.width!==pw||cv.height!==ph){cv.width=pw;cv.height=ph}
  const s=W/250;g.setTransform(dpr*s,0,0,dpr*s,0,0);g.clearRect(0,0,250,210);
  const white='#f4f8ff',amber='#ffb02e',dim='#b9c9dc',dark='#10161f',rad=Math.PI/180;
  const text=(t,x,y,sz,b=700,col=white,al='center',it=false,tr=0)=>{g.font=(it?'italic ':'')+b+' '+sz+'px Arial,sans-serif';g.textBaseline='middle';g.textAlign=al;g.fillStyle=col;if('letterSpacing'in g)g.letterSpacing=tr+'px';g.fillText(t,x,y);if('letterSpacing'in g)g.letterSpacing='0px'};
  const arc=(x,y,r,a,b2,col,w)=>{g.beginPath();g.arc(x,y,r,a*rad,b2*rad);g.strokeStyle=col;g.lineWidth=w;g.stroke()};
  const line=(x1,y1,x2,y2,col,w)=>{g.beginPath();g.moveTo(x1,y1);g.lineTo(x2,y2);g.strokeStyle=col;g.lineWidth=w;g.stroke()};
  g.save();g.translate(125,108);
  // 原版 shade(): 仅径向暗影衬托,无背景板
  g.save();g.scale(118,100);const k=g.createRadialGradient(0,0,0,0,0,1);
  k.addColorStop(0,'rgba(4,10,18,.62)');k.addColorStop(.58,'rgba(4,10,18,.34)');k.addColorStop(1,'rgba(4,10,18,0)');
  g.fillStyle=k;g.fillRect(-1,-1,2,2);g.restore();
  const charge=Math.min(1,rpm/limit),red=charge>.93?'#ff664d':amber,a=158,b=392;
  arc(0,0,104,a,b,'#e2f0ff58',1.1);arc(0,0,97,a,b,'#0d172782',8);
  for(let j=0;j<54;j++){const f=j/54;arc(0,0,97,a+f*(b-a),a+(f+.0144)*(b-a),f<charge?red:f>=.87?'#fa574b':'#ebf2ff65',7.8)}
  for(let i=0;i<=9;i++){const an=(a+(b-a)*i/9)*rad,xx=Math.cos(an),yy=Math.sin(an);
   line(85*xx,85*yy,90*xx,90*yy,i>=8?'#ff6452':white,1.6);
   text(i+'',77*xx,77*yy,10,800,i>=8?'#ff8876':'#ddeaf7','center',true)}
  const u=(a+(b-a)*charge)*rad;
  line(Math.cos(u)*87,Math.sin(u)*87,Math.cos(u)*110,Math.sin(u)*110,white,2.9);
  g.save();g.transform(1,0,-.17,1,0,0);
  const disp=String(kmh).padStart(3,'0');
  for(let i=0;i<3;i++)text(disp[i],-38+i*38,0,67,900,i<3-String(kmh).length?'#ffffff38':white,'center',false,-2);
  g.restore();
  text('KM/H',-16,43,12,800,dim,'center',true,1.4);
  g.beginPath();g.moveTo(15,30);g.lineTo(47,30);g.lineTo(41,56);g.lineTo(9,56);g.closePath();g.fillStyle=red;g.fill();
  text(String(gear),28,44,20,900,dark,'center',true);
  text(label,-1,79,12,800,white,'center',true,2.1);
  g.restore();
 }
 async function ensureAudio(){
  if(ctx)return true;const AC=window.AudioContext||window.webkitAudioContext;if(!AC||!window.AudioWorkletNode)return false;
  try{ctx=new AC();await ctx.audioWorklet.addModule(URL.createObjectURL(new Blob([MOTOR_SRC],{type:'text/javascript'})));
   node=new AudioWorkletNode(ctx,'shuto-motor',{outputChannelCount:[2]});
   gain=ctx.createGain();gain.gain.value=0;node.connect(gain);gain.connect(ctx.destination);return true}
  catch(_){ctx=null;return false}
 }
 function setDriving(v){
  activeVehicle=v||null;
  if(activeVehicle){activeProfile=resolveVehicleAudioProfile(activeVehicle);muted=false;lastDraw='';lastDrawTs=0;cv.style.display='block';
   ensureAudio().then(ok=>{if(ok&&activeVehicle){ctx.resume();gain.gain.setTargetAtTime(.9,ctx.currentTime,.08)}})}
  else{muted=true;cv.style.display='none';lastCmd='';lastDraw='';
   if(ctx&&gain)gain.gain.setTargetAtTime(0,ctx.currentTime,.05)}
 }
 function update(dt,state={}){
  if(!activeVehicle)return;
  const p=PROFILES[activeProfile],spd=state.speed||0,speedMs=Math.abs(spd);
  const kmh=Math.round(speedMs*3.6),maxSpd=Math.max(10,state.maxSpeed||22),norm=Math.min(1,speedMs/maxSpd);
  const gear=speedMs<.3?'N':spd<-.2?'R':Math.min(6,1+Math.floor(norm*5.8));
  const frac=Math.min(1,.1+((norm*5.2)%1)*.68+norm*.3+(state.drifting?.12:0)+(state.boostLeft>0?.15:0));
  const rpm=900+frac*(p.limit-900);
  const now=performance.now(),dKey=kmh+','+(rpm/60|0)+','+gear+','+p.label;if(dKey!==lastDraw&&(now-lastDrawTs>=50||lastDraw==='')){lastDraw=dKey;lastDrawTs=now;draw(kmh,rpm,gear,p.label,p.limit)}
  if(node){const cmd={rpm,gear:gear==='R'?-1:gear==='N'?0:gear,load:Math.min(1,.25+norm*.75+(state.boostLeft>0?.3:0)),
    slip:state.drifting?Math.min(1,.45+Math.abs(state.latVel||0)*.12):0,wet:0,car:p.car,speed:spd,impact:0};
   const key=[cmd.rpm|0,cmd.gear,cmd.load.toFixed(2),cmd.slip.toFixed(2)].join(',');
   if(key!==lastCmd){lastCmd=key;node.port.postMessage(cmd)}}
 }
 return{profiles:Object.keys(PROFILES),setDriving,update,triggerBoost(){},isMuted:()=>muted,
  getState:()=>({active:!!activeVehicle,profile:activeProfile,muted,segments:54})};
}
