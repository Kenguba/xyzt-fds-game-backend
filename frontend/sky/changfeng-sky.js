/**
 * 长风 · 云海飞行 Script-Zone 官方入口模块 (/sky/changfeng-sky.js)
 * 1:1 挂载云海飞仙（长风）WebGL2 / WebGPU 体积云、浮空群山与光翼机甲世界，
 * 支持 ground <-> flight 双模式无缝联动，飞行俯视时通过透明云隙1:1透出下方三维城市。
 */
import { createChangfengEngine } from './changfeng-engine.js';

export const SKY_ZONE_KEY = 'sky_changfeng_cloudsea';
export const SKY_Y_OFFSET_M = 420; // 将长风最低岩根(-313m)整体抬升至地表+107m之上

const GLYPH_SVG = `<svg aria-hidden="true" id="glyphs" xmlns="http://www.w3.org/2000/svg">
 <symbol viewBox="0 0 56 46" id="wind">
  <path fill="currentColor" stroke="none" d="m1 6 24 8 3 7 3-7 24-8-11 9-12 3-4 9-4-9-12-3Zm6 9 15 5 6 10 6-10 15-5-11 9-5 1-5 12-5-12-5-1Z"/>
  <path d="m28 2 3 6-3 6-3-6ZM28 38l1.6 3-1.6 3-1.6-3Z" fill="#ffdf91" stroke="none"/>
  <path d="m2 2 20 7m32-7L34 9" opacity=".89"/>
 </symbol>
 <symbol viewBox="0 0 24 24" id="ic-rig"><path d="m2 5 6.4 4.2L12 4l3.6 5.2L22 5l-4 6.2v5.3L12 21l-6-4.5v-5.3L2 5ZM6 11l6 2.5 6-2.5m-8 6 2-3.5 2 3.5M12 4v5"/></symbol>
 <symbol viewBox="0 0 24 24" id="ic-reset"><path d="M3 5v5h5M3 10a9 9 0 1 1 1.4 7"/></symbol>
 <symbol viewBox="0 0 24 24" id="ic-orbit"><path d="M13 18c5.5-.4 9-2.1 9-5S17.6 8 12 8 2 10.1 2 13c0 2 1.8 3.6 5.5 4.5m-2-3.4L8 17.6 4.8 20M12 4v8"/></symbol>
 <symbol viewBox="0 0 24 24" id="ic-chart"><path d="M3 5.8 9 3l6 3 6-2.8v15L15 21l-6-3-6 2.8ZM9 3v15m6-12v15"/></symbol>
 <symbol viewBox="0 0 24 24" id="ic-view"><path d="M3 7.4h4L9.1 4h5.8L17 7.4h4v12H3Z"/><circle r="4" cx="12" cy="13"/></symbol>
 <symbol viewBox="0 0 24 24" id="ic-sound"><path d="M3 9h4l5-4v14l-5-4H3Z"/><path class="waves" d="M15.4 8.6q3.3 3.4 0 6.8M18.5 5.6q6.5 6.4 0 12.8"/><path class="muted" d="m16 9 5.5 6m-5.5 0 5.5-6"/></symbol>
 <symbol viewBox="0 0 24 24" id="ic-help"><circle cx="12" cy="12" r="9.3"/><path d="M9.2 9.2c.2-3.5 5.9-3.6 5.9 0 0 2.5-3.1 2.4-3.1 4.5m0 3v.2"/></symbol>
 <symbol viewBox="0 0 24 24" id="ic-photo"><path d="M4 9V4h5m6 0h5v5m0 6v5h-5m-6 0H4v-5"/><path d="M10 9v6m4-6v6"/></symbol>
 <symbol viewBox="0 0 24 24" id="ic-close"><path d="m6 6 12 12m0-12L6 18"/></symbol>
 <symbol viewBox="0 0 24 24" id="ic-tour"><path d="m3 12 18-9-9 18-1.5-7.5Z M10.5 13.5 21 3"/></symbol>
 <symbol viewBox="0 0 24 24" id="ic-up"><path d="m4 17 8-7 8 7M4 10l8-7 8 7"/></symbol>
</svg>`;

const CHANGFENG_MARKUP = `<canvas id="game" aria-label="长风，机甲自由飞行"></canvas>
${GLYPH_SVG}
<div id="hud">
 <div id="insignia"><svg><use href="#wind"/></svg><strong>长风</strong><div><span id="district">青崖天门</span><span id="visited"></span></div><button data-language-switch>EN</button></div>
 <button data-do="hangar" id="hangarKey" aria-label="机库 0" aria-haspopup="dialog"><svg><use href="#ic-rig"/></svg>机库<kbd>0</kbd></button>
 <div id="course"><canvas id="compass"></canvas><span id="bearing">000</span><span id="pointer"></span>
  <button data-do="chart" id="waypoint" aria-label="航图"><i></i><span id="goal"></span><b id="range"></b></button>
 </div>
 <nav id="tools" aria-label="飞行工具">
  <button data-do="tour" aria-label="自动巡航 G" aria-pressed="false"><svg><use href="#ic-tour"/></svg></button>
  <button data-do="chart" aria-label="航图 Tab"><svg><use href="#ic-chart"/></svg></button>
  <button data-do="view" aria-label="切换视角 C"><svg><use href="#ic-view"/></svg></button>
  <button data-do="sound" aria-label="声音 M" aria-pressed="true"><svg><use href="#ic-sound"/></svg></button>
  <button data-do="help" aria-label="操作与设置 H"><svg><use href="#ic-help"/></svg></button>
 </nav>
 <div id="guidePin" hidden><i></i><span></span></div>
 <div id="trial" hidden><b></b><span></span><button data-do="trial">退出</button></div>
 <div id="velocity" hidden><i></i></div>
 <div id="readout" class="gauge">
  <div class="tag"><i></i><span id="mode">悬停</span><span class="trim"></span></div>
  <div class="numeral"><em id="speed">0</em><small>KM/H</small></div>
  <div class="rail"><span id="throttle"></span></div>
  <div id="reserve"><i></i></div>
 </div>
 <div id="height" class="gauge">
  <div class="tag"><span class="trim"></span>海拔<i></i></div>
  <div class="numeral"><em id="alt">3,558</em><small>M</small></div>
  <div class="route"><svg viewBox="0 0 32 16"><path d="M1 14 11 4l5 5 3-2 7 7M12 10l8-8 11 12"/></svg><span id="mileage">0.00</span> KM</div>
 </div>
 <div id="hints"><span><kbd>W</kbd><kbd>S</kbd> 油门</span><span class="mouseTip"><b>单击画面转向</b><b>Alt / Esc 释放鼠标</b><b>按住左键拖动转向</b></span><span><kbd>E</kbd><kbd>Q</kbd> 升降</span><span><kbd>F</kbd> 着陆</span><span><kbd>G</kbd> 巡航</span><span><kbd>H</kbd> 操作</span></div>
 <div id="assist" hidden><i></i><span>自动巡航</span><button data-do="tour">接管</button></div>
 <div id="toast" aria-live="polite"><b></b><span></span></div>
 <div id="touch">
  <div id="turnPad"><i></i></div><button data-do="land" id="touchLand">着陆</button><button data-hold="Space">悬停</button>
  <button data-hold="KeyS">−</button><button data-hold="KeyW">＋</button>
  <button data-hold="ShiftLeft" aria-label="加力"><svg><use href="#ic-up"/></svg></button>
 </div>
</div>
<div id="stick" hidden><i></i></div>
<div id="photo" hidden>
 <button data-do="photo"><svg><use href="#ic-tour"/></svg>继续飞行</button>
 <span>拖动环绕 · 滚轮变焦 · V 隐藏界面</span>
 <button data-do="format" aria-label="切换取景比例">原幅</button>
 <button data-do="save"><svg><use href="#ic-view"/></svg><b>保存画面</b></button>
</div>
<button id="reveal" data-do="hud" aria-label="显示界面">◈</button>
<dialog id="hangar" aria-labelledby="hangarTitle">
 <div id="stage" tabindex="0" aria-label="拖动旋转机甲，滚轮缩放">
  <div class="bayLogo"><svg><use href="#wind"/></svg><h1 id="hangarTitle">机库</h1></div>
  <div class="bayPlate"><small id="serial"></small><strong id="airName"></strong></div>
  <div class="stageTools">
   <span class="mouseHelp">拖动旋转 · 滚轮缩放</span>
   <button id="reverseRig" aria-label="查看背面" title="正面或背面"><svg><use href="#ic-orbit"/></svg></button>
   <button id="zoomOut" aria-label="缩小">−</button><button id="zoomIn" aria-label="放大">＋</button>
   <button id="homeRig" aria-label="视角复位" title="视角复位"><svg><use href="#ic-reset"/></svg></button>
  </div>
 </div>
 <section id="outfit">
  <div id="bench">
   <div class="rackLabel"><h2>机体</h2><button id="leaveHangar" aria-label="取消并返回" title="取消并返回"><svg><use href="#ic-close"/></svg></button></div>
   <div id="models" class="bayOptions" role="group" aria-label="机体"></div>
   <div class="rackLabel"><h2>涂装</h2><button id="factory"><svg><use href="#ic-reset"/></svg>恢复预设</button></div>
   <div id="paints"></div>
   <div class="rackLabel"><h2>装甲材质</h2></div>
   <div id="finishes" class="bayOptions" role="group" aria-label="装甲材质"></div>
  </div>
  <div id="bayActions">
   <button id="discard">取消</button>
   <button id="equip"><svg><use href="#wind"/></svg>装配并返回</button>
  </div>
 </section>
</dialog>
<dialog id="panel">
 <button data-do="back" aria-label="关闭" id="close"><svg><use href="#ic-close"/></svg></button>
 <div id="chart">
  <section id="navigator">
   <canvas id="map"></canvas><div id="pins"></div>
  </section>
  <section id="ports">
   <header><div class="line"><svg><use href="#wind"/></svg><small>云 海 航 图</small></div>
    <h1>四境巡游</h1><p id="record"></p></header>
   <div id="destinations"></div>
   <div class="row"><button id="aim" data-do="aim">标记航向</button><button class="primary" id="relocate" data-do="go">前往起点</button></div>
   <div id="chartActions"><button class="textLink" data-do="navigate"><svg><use href="#ic-tour"/></svg>自动飞往</button>
   <button class="textLink" data-do="explore"><svg><use href="#ic-up"/></svg><span>逐风远航</span></button>
   <button class="textLink" data-do="trial"><svg viewBox="0 0 24 24"><circle cx="12" cy="14" r="8"/><path d="M10 2h4m-2 0v4m0 8 3-4m3-2 2-2"/></svg><span>穿云计时</span></button></div>
  </section>
 </div>
 <div id="manual">
  <header><div class="line"><svg><use href="#wind"/></svg><small>长 风</small></div><section id="languages" aria-label="语言"><button data-lang="auto" title="跟随浏览器">自动</button><button data-lang="zh" lang="zh-CN">中文</button><button data-lang="en" lang="en">English</button></section><h1>飞行手册</h1></header>
  <p class="simple">单击飞行画面锁定鼠标，按 Alt 或 Esc 释放。按 W 给油，<span data-climb>上推</span>鼠标爬升。按 F 自动着陆，或在平地上方悬停后按住 Q 缓降。</p>
  <div class="guide">
   <section>
    <h2>操纵</h2>
    <p>加速 · 减速 <span><kbd>W</kbd><kbd>S</kbd></span></p>
    <p>倾斜转弯 <span><kbd>A</kbd><kbd>D</kbd></span></p>
    <p>抬头 · 俯冲 <span><kbd>↑</kbd><kbd>↓</kbd></span></p>
    <p>垂直升降 <span><kbd>E</kbd><kbd>Q</kbd></span></p>
    <p>加力 · 空刹 <span><kbd>Shift</kbd><kbd>空格</kbd></span></p>
    <p>横滚 · 翻身折返 <span><kbd>Z</kbd><kbd>X</kbd> · <kbd>U</kbd></span></p>
    <p>自动着陆 · 起飞 <span><kbd>F</kbd></span></p>
    <p>穿云计时 · 逐风远航 <span><kbd>L</kbd><kbd>N</kbd></span></p>
   </section>
   <section>
    <h2>探索</h2>
    <p>航图 · 自动巡航 <span><kbd>Tab</kbd><kbd>G</kbd></span></p>
    <p>切换空域 · 复位 <span><kbd>1–4</kbd><kbd>R</kbd></span></p>
    <p>换镜头 · 回望 <span><kbd>C</kbd><kbd>B</kbd></span></p>
    <p>环绕 · 变焦 <span>右键拖动 · 滚轮</span></p>
    <p>定格 · 隐藏仪表 <span><kbd>P</kbd><kbd>V</kbd></span></p>
    <p>声音 · 全屏 <span><kbd>M</kbd><kbd>Y</kbd></span></p>
    <p>改平 · 重置镜头 <span><kbd>T</kbd></span></p>
    <p>反转纵轴 <span><button id="invert" data-do="invert" aria-pressed="false" aria-label="反转纵轴"></button><kbd>I</kbd></span></p>
   </section>
  </div>
  <p id="mobileGuide">按住 ＋ 或 − 调节油门，按双箭头加力。左侧拖动转向，<span data-climb>上推</span>爬升。右侧拖动环绕，双指缩放。轻点着陆可自动进近，再点起飞。轻点纸飞机自动巡航，移动摇杆即可接管。<button data-do="invert" aria-pressed="false">反转纵轴</button></p>
  <section class="quality"><span>画质<small id="renderer"></small><small id="renderStats" title="打开手册前约三秒的渲染帧率"></small></span><div><button data-quality="-1">自动</button><button data-quality="0">流畅</button><button data-quality="1">均衡</button><button data-quality="2">精细</button><button data-quality="3">电影</button><button data-quality="4" aria-describedby="gpuNote">极致 · WebGPU</button></div>
   <aside id="gpuOptions"><small id="gpuNote" role="status"></small><button id="gpuLock" type="button" aria-pressed="false" title="固定极致档的完整输出尺寸，可能降低帧率" hidden>锁定最高分辨率</button></aside>
  </section>
  <div class="row"><button data-do="hangar" aria-label="机库 0">机库 <kbd>0</kbd></button><button data-do="photo">定格取景</button><button data-do="chart">航图</button><button class="primary" data-do="back">返回飞行</button></div>
 </div>
</dialog>
<div id="fade"></div>
<div id="loading"><button data-language-switch hidden>EN</button><svg><use href="#wind"/></svg><strong>长 风</strong><span></span></div>`;

export async function mountSkyZone(ctx = {}) {
  const zone = ctx.zone || {};
  const params = typeof zone.params === 'string' ? JSON.parse(zone.params || '{}') : (zone.params || {});
  const yOffset = Number.isFinite(params.sky_y_offset_mm) ? params.sky_y_offset_mm / 1000 : SKY_Y_OFFSET_M;

  let root = document.getElementById('cf-sky-root');
  if (!root) {
    root = document.createElement('div');
    root.id = 'cf-sky-root';
    root.className = 'cf-ground';
    document.body.prepend(root);
  }
  root.innerHTML = CHANGFENG_MARKUP;

  const engine = createChangfengEngine(root, {
    standalone: !!ctx.standalone,
    start: ctx.start ?? 0,
    automatic: !!ctx.automatic,
    clean: ctx.clean ?? false,
    camera: ctx.camera ?? 0,
  });
  const stage = engine.boot({
    start: ctx.start ?? 0,
    automatic: !!ctx.automatic,
    clean: ctx.clean ?? false,
    camera: ctx.camera ?? 0,
  });

  let mode = ctx.initialMode === 'flight' ? 'flight' : 'ground';
  let loaded = true;
  let disposed = false;
  let cityLanding = false;
  let useMecha = true;
  const flightQuality = Math.max(0, stage.P?.quality ?? 2);
  let _groundFrame = 0;
  let _prevQx = 0, _prevQy = 0, _prevQz = 0, _prevQw = 1;
  if (ctx.unifiedPad) root.classList.add('cf-unified-pad');
  if (typeof ctx.getGroundY === 'function') {
    stage.setCityGround?.(ctx.getGroundY, yOffset);
  }

  function setCityLanding(flag) {
    const next = !!flag;
    if (cityLanding === next) return;
    cityLanding = next;
    ctx.onLandingState?.(cityLanding);
  }

  function computeSkyVis() {
    const wy = stage.s.p.y + yOffset;
    const t = Math.max(0, Math.min(1, (wy - 55) / (220 - 55)));
    return t * t * (3 - 2 * t);
  }

  function getPilotWorld() {
    const p = stage.s.p;
    const wy = p.y + yOffset;
    const gy = typeof ctx.getGroundY === 'function' ? ctx.getGroundY(p.x, p.z, wy + 1.5) : 0;
    return { x: p.x, y: wy, z: p.z, yaw: stage.s.yaw, pitch: stage.s.pitch || 0, bank: stage.s.bank || 0, speed: stage.s.speed || 0, groundY: gy };
  }

  function setHeroVisual(flag) {
    useMecha = flag !== false;
    // 前景主场景(#app canvas, z-index:2)统一渲染建筑与飞行主角，背景天空画布(z-index:1)只绘远景云海与山体，避免后景山体遮挡前景建筑
    stage.setPilotVisible?.(false);
    root.classList.toggle('cf-hero-flight', mode === 'flight');
    if (stage.P?.u?.bay?.value) {
      stage.P.u.bay.value.x = 0;
      stage.P.u.bay.value.y = mode === 'flight' ? computeSkyVis() : 0;
    }
  }

  function applyModeClass() {
    root.classList.toggle('cf-flight', mode === 'flight');
    root.classList.toggle('cf-ground', mode !== 'flight');
    root.classList.toggle('cf-hero-flight', mode === 'flight');
    engine.setInputActive(mode === 'flight');
    stage.setPilotVisible?.(false);
    stage.setGroundMode(mode !== 'flight');
    if (stage.P?.u?.bay?.value) {
      stage.P.u.bay.value.x = 0;
    }
    stage.P?.resize?.(mode === 'flight' ? flightQuality : 0);
    stage.P?.clearHistory?.();
  }
  applyModeClass();

  let _takeoffBlend = 0;
  let _takeoffFromCam = null;
  function enterFlight(opts = null) {
    if (disposed || mode === 'flight') return mode;
    setCityLanding(false);
    if (opts && typeof opts.useMecha === 'boolean') useMecha = opts.useMecha;
    if (opts && Number.isFinite(opts.x) && Number.isFinite(opts.z)) {
      const startY = Number.isFinite(opts.y) ? opts.y : 0;
      stage.auto?.stop?.();
      // 原地连续起飞：严格保持当前街道坐标与朝向，不瞬移不跳高，由静止柔和离地渐升
      stage.s.p.set(opts.x, startY - yOffset + 0.05, opts.z);
      stage.s.v.set(0, 3.2, 0);
      if (Number.isFinite(opts.yaw)) { stage.s.yaw = opts.yaw; stage.s.stableYaw = opts.yaw; }
      stage.s.pitch = 0;
      stage.s.throttle = 0;
      stage.s.forward = 0;
      stage.s.takeoff = 0.85;
      stage.s.landed = false;
      stage.s.approach = null;
      stage.s.braking = false;
      _takeoffBlend = 1.0;
      _takeoffFromCam = opts.camPos ? {
        x: opts.camPos.x, y: opts.camPos.y, z: opts.camPos.z,
        fov: Number.isFinite(opts.camFov) ? opts.camFov : 56
      } : null;
      stage.cameraCtl?.home?.();
      stage.cameraCtl?.snap?.();
    }
    mode = 'flight';
    applyModeClass();
    try { stage.update(0); } catch {}
    ctx.onModeChange?.('flight');
    return mode;
  }

  function exitFlight() {
    if (disposed || mode === 'ground') return mode;
    setCityLanding(false);
    const landing = getPilotWorld();
    if (document.pointerLockElement) {
      try { document.exitPointerLock(); } catch {}
    }
    if (stage.hangar?.active) {
      try { document.getElementById('discard')?.click?.(); } catch {}
    }
    if (stage.ui?.page) {
      try { stage.ui.close?.(); } catch {}
    }
    mode = 'ground';
    applyModeClass();
    ctx.onCityTouchdown?.({ x: landing.x, y: landing.groundY, z: landing.z, yaw: landing.yaw });
    ctx.onModeChange?.('ground');
    return mode;
  }

  function requestCityLanding() {
    if (disposed || mode !== 'flight') return false;
    const pw = getPilotWorld();
    if (pw.y <= pw.groundY + 4.0) {
      exitFlight();
      return false;
    }
    stage.auto?.stop?.();
    setCityLanding(!cityLanding);
    return cityLanding;
  }

  function update(dt, extCam = null, extInput = null) {
    if (disposed || !loaded) return null;
    if (mode === 'flight') {
      const bayActive = !!stage.hangar?.active;
      const skyVis = computeSkyVis();
      const skyCanvasOp = bayActive ? 1 : skyVis;
      const cfGameCv = root.querySelector('#game');
      if (cfGameCv) cfGameCv.style.opacity = skyCanvasOp.toFixed(3);
      if (stage.P?.u?.bay?.value) {
        stage.P.u.bay.value.x = (bayActive || !useMecha) ? 0 : 1;
        if (!bayActive) stage.P.u.bay.value.y = skyVis;
      }
      if (cityLanding && extInput && (Math.abs(extInput.turn || 0) > 0.25 || (extInput.gas || 0) > 0.25 || (extInput.lift || 0) > 0.1 || extInput.boost)) {
        setCityLanding(false);
      }
      const effInput = cityLanding
        ? { turn: extInput?.turn || 0, gas: -0.35, pitch: -0.22, lift: -1, brake: false, boost: false }
        : (extInput || null);
      stage.setExternalInput?.(effInput);
      const stepDt = Math.min(0.125, Math.max(0, dt || 0));
      if (_takeoffBlend > 0) _takeoffBlend = Math.max(0, _takeoffBlend - stepDt / 0.85);
      stage.update(stepDt);
      // 无油门输入时平滑阻尼悬停，防止起飞/松手后自动巡航漂移出城
      const hasGas = Math.abs(effInput?.gas || 0) > 0.05 || !!effInput?.boost;
      if (!bayActive && !stage.auto?.active && !cityLanding && !hasGas && stepDt > 0) {
        const dT = Math.exp(-stepDt * 3.6), dV = Math.exp(-stepDt * 2.5);
        stage.s.throttle *= dT;
        if (stage.s.throttle < 0.005) stage.s.throttle = 0;
        stage.s.v.x *= dV; stage.s.v.z *= dV; stage.s.forward *= dV;
        if (Math.abs(effInput?.lift || 0) < 0.05 && stage.s.takeoff <= 0) stage.s.v.y *= Math.exp(-stepDt * 3.0);
        stage.s.speed = Math.hypot(stage.s.v.x, stage.s.v.y, stage.s.v.z);
      }
      // 城市与昆仑空域柔边界，防止飞离城区落入白虚空回不来
      if (!bayActive) {
        if (stage.s.p.x < -220) { stage.s.p.x = -220; if (stage.s.v.x < 0) stage.s.v.x = 0; }
        else if (stage.s.p.x > 240) { stage.s.p.x = 240; if (stage.s.v.x > 0) stage.s.v.x = 0; }
        if (stage.s.p.z < -220) { stage.s.p.z = -220; if (stage.s.v.z < 0) stage.s.v.z = 0; }
        else if (stage.s.p.z > 330) { stage.s.p.z = 330; if (stage.s.v.z > 0) stage.s.v.z = 0; }
      }
      // 低空建筑与屋顶防穿模（复用主场景统一碰撞体积）
      if (typeof ctx.resolveFlightCollision === 'function' && !bayActive) {
        const pw0 = getPilotWorld();
        if (pw0.y < 95) {
          const r = useMecha ? 0.95 : 0.45;
          const fixed = ctx.resolveFlightCollision(pw0.x, pw0.y, pw0.z, r);
          if (fixed) {
            stage.s.p.x = fixed.x;
            stage.s.p.z = fixed.z;
            if (Number.isFinite(fixed.y) && fixed.y > pw0.y) {
              stage.s.p.y = fixed.y - yOffset;
              if (stage.s.v.y < 0) stage.s.v.y = 0;
            }
          }
        }
      }
      if (typeof ctx.getGroundY === 'function' && !bayActive) {
        const pw = getPilotWorld();
        if (stage.s.takeoff <= 0 && pw.y <= pw.groundY + 1.85 && (stage.s.v.y <= 0.8 || cityLanding)) {
          exitFlight();
          return { mode: 'ground', landed: true, pilotWorld: pw };
        }
      }
      stage.draw();
      const eye = stage.P.eye;
      const ox = stage.origin?.x || 0;
      const oy = stage.origin?.y || 0;
      const oz = stage.origin?.z || 0;
      const pw = getPilotWorld();
      let camX = eye.position.x + ox, camY = eye.position.y + yOffset + oy, camZ = eye.position.z + oz, camFov = eye.fov;
      if (_takeoffBlend > 0 && _takeoffFromCam) {
        const b = _takeoffBlend * _takeoffBlend * (3 - 2 * _takeoffBlend);
        camX = camX * (1 - b) + _takeoffFromCam.x * b;
        camY = camY * (1 - b) + _takeoffFromCam.y * b;
        camZ = camZ * (1 - b) + _takeoffFromCam.z * b;
        camFov = camFov * (1 - b) + _takeoffFromCam.fov * b;
      }
      return {
        mode: 'flight',
        hangarActive: bayActive,
        cityLanding,
        skyVis: skyCanvasOp,
        takeoffBlend: _takeoffBlend,
        pilotWorld: pw,
        cameraWorld: { x: camX, y: camY, z: camZ },
        quaternion: eye.quaternion,
        fov: camFov,
        near: eye.near,
        far: eye.far,
      };
    }

    // Ground mode: progressive sky stays hidden & paused (0 GPU draw, 0 flight audio on ground)
    if (stage.P?.u?.bay?.value) { stage.P.u.bay.value.x = 0; stage.P.u.bay.value.y = 0; }
    return { mode: 'ground', hangarActive: false, skyHidden: true };
  }

  function dispose() {
    if (disposed) return;
    disposed = true;
    loaded = false;
    try { engine.dispose(); } catch {}
    try { root.remove(); } catch {}
  }

  return {
    zone,
    stage,
    yOffset,
    get mode() { return mode; },
    get loaded() { return loaded; },
    get autopilot() { return !!stage.auto?.active; },
    get rootEl() { return root; },
    get stats() { return stage.P?.stats || null; },
    enterFlight,
    exitFlight,
    setHeroVisual,
    cloneMechaToScene: (T, h) => stage.cloneMechaToScene?.(T, h) || null,
    getSkyVis: computeSkyVis,
    get audioPaused() { return !!stage.audioPaused; },
    setMasterVolume: (vol, dur = 0.25) => stage.setMasterVolume?.(vol, dur),
    requestCityLanding,
    get cityLanding() { return cityLanding; },
    getPilotWorld,
    update,
    dispose,
    action: (name, ...args) => stage.action(name, ...args),
    setQuality: (q) => stage.P?.resize?.(q),
    getTelemetry() {
      const s = stage.P?.stats || {};
      const eye = stage.P?.eye;
      return {
        zoneKey: zone.zone_key || SKY_ZONE_KEY,
        mode,
        renderer: stage.P?.native ? 'WebGPU' : 'WebGL2',
        quality: stage.P?.quality,
        drawCalls: s.calls ?? null,
        triangles: s.triangles ?? null,
        eyeWorldY: eye ? Number((eye.position.y + (stage.origin?.y || 0) + yOffset).toFixed(2)) : null,
      };
    },
  };
}

export default mountSkyZone;
