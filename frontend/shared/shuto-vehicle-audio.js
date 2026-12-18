// Shuto Vehicle Audio (7 vehicle profiles, strictly muted when not driving) + Bottom-Right 54-Segment Tachometer/Speedometer HUD
const PROFILES = {
  shuto_akari: { label: 'AKARI R · V10', baseHz: 74, maxHz: 315, type: 'sawtooth', subHz: 37, grit: 0.26, maxKmh: 280 },
  shuto_kai:   { label: 'KAI GT · TWIN-T', baseHz: 62, maxHz: 268, type: 'sawtooth', subHz: 31, grit: 0.22, maxKmh: 260 },
  sports_cyber:{ label: 'CYBER EV · DUAL', baseHz: 110, maxHz: 520, type: 'triangle', subHz: 55, grit: 0.14, maxKmh: 310 },
  sports:      { label: 'SPORTS · V8', baseHz: 66, maxHz: 280, type: 'sawtooth', subHz: 33, grit: 0.24, maxKmh: 250 },
  sedan:       { label: 'SEDAN · I4', baseHz: 52, maxHz: 195, type: 'triangle', subHz: 26, grit: 0.12, maxKmh: 185 },
  heavy:       { label: 'HEAVY · DIESEL', baseHz: 38, maxHz: 128, type: 'square', subHz: 22, grit: 0.30, maxKmh: 130 },
  two_wheel:   { label: 'MOTO · 2T', baseHz: 88, maxHz: 360, type: 'sawtooth', subHz: 44, grit: 0.18, maxKmh: 145 }
};

export function resolveVehicleAudioProfile(v) {
  if (!v) return 'sedan';
  const m = String(v.model || '').toLowerCase();
  if (m.includes('akari')) return 'shuto_akari';
  if (m.includes('kai')) return 'shuto_kai';
  if (m.includes('cyber')) return 'sports_cyber';
  if (v.kind === 'bike' || v.kind === 'moped') return 'two_wheel';
  if (/truck|bus|van|cargo|coach/.test(m)) return 'heavy';
  if (/sport|race|gt|coupe/.test(m)) return 'sports';
  return 'sedan';
}

export function createShutoVehicleCluster() {
  let ctx = null, oscMain = null, oscSub = null, masterGain = null, filter = null;
  let driftOsc = null, driftGain = null;
  let activeVehicle = null, activeProfile = 'sedan', muted = true;

  // Build bottom-right 54-segment arc tachometer + speedometer + drift/nitro bar
  const wrap = document.createElement('div');
  wrap.id = 'shutoDriveHud';
  wrap.style.cssText = 'position:fixed;right:18px;bottom:18px;width:230px;padding:12px 14px 10px;border-radius:16px;background:rgba(10,14,24,0.82);border:1px solid rgba(56,189,248,0.34);backdrop-filter:blur(10px);color:#f1f5f9;font-family:system-ui,sans-serif;z-index:38;display:none;pointer-events:none;box-shadow:0 12px 32px rgba(0,0,0,0.45)';

  const svgNS = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(svgNS, 'svg');
  svg.setAttribute('viewBox', '0 0 200 116');
  svg.style.cssText = 'width:100%;height:auto;display:block';

  const segEls = [];
  const N = 54;
  for (let i = 0; i < N; i++) {
    const frac = i / (N - 1);
    const ang = (210 - frac * 240) * Math.PI / 180;
    const r0 = 66, r1 = 80;
    const x1 = 100 + Math.cos(ang) * r0, y1 = 92 - Math.sin(ang) * r0;
    const x2 = 100 + Math.cos(ang) * r1, y2 = 92 - Math.sin(ang) * r1;
    const ln = document.createElementNS(svgNS, 'line');
    ln.setAttribute('x1', x1.toFixed(1)); ln.setAttribute('y1', y1.toFixed(1));
    ln.setAttribute('x2', x2.toFixed(1)); ln.setAttribute('y2', y2.toFixed(1));
    ln.setAttribute('stroke-width', '2.5');
    ln.setAttribute('stroke', 'rgba(148,163,184,0.22)');
    svg.appendChild(ln);
    segEls.push({ el: ln, frac });
  }
  const kmhText = document.createElementNS(svgNS, 'text');
  kmhText.setAttribute('x', '100'); kmhText.setAttribute('y', '82');
  kmhText.setAttribute('text-anchor', 'middle'); kmhText.setAttribute('fill', '#ffffff');
  kmhText.setAttribute('font-size', '32'); kmhText.setAttribute('font-weight', '800');
  kmhText.textContent = '0';
  svg.appendChild(kmhText);

  const unitText = document.createElementNS(svgNS, 'text');
  unitText.setAttribute('x', '100'); unitText.setAttribute('y', '98');
  unitText.setAttribute('text-anchor', 'middle'); unitText.setAttribute('fill', '#94a3b8');
  unitText.setAttribute('font-size', '10'); unitText.textContent = 'KM/H · GEAR N';
  svg.appendChild(unitText);
  wrap.appendChild(svg);

  const metaRow = document.createElement('div');
  metaRow.style.cssText = 'display:flex;justify-content:space-between;align-items:center;font-size:11px;color:#7dd3fc;margin-top:2px';
  const profLabel = document.createElement('span');
  profLabel.textContent = 'SEDAN';
  const driftBadge = document.createElement('span');
  driftBadge.style.cssText = 'color:#f59e0b;font-weight:700';
  driftBadge.textContent = 'SHIFT 漂移';
  metaRow.append(profLabel, driftBadge);
  wrap.appendChild(metaRow);

  const barBg = document.createElement('div');
  barBg.style.cssText = 'margin-top:6px;height:6px;border-radius:999px;background:rgba(148,163,184,0.2);overflow:hidden';
  const barFill = document.createElement('div');
  barFill.style.cssText = 'height:100%;width:0%;background:linear-gradient(90deg,#38bdf8,#f59e0b,#ef4444);transition:width 60ms linear';
  barBg.appendChild(barFill);
  wrap.appendChild(barBg);

  if (typeof document !== 'undefined' && document.body) document.body.appendChild(wrap);

  function ensureAudio() {
    if (ctx) return true;
    const AC = window.AudioContext || window.webkitAudioContext;
    if (!AC) return false;
    try {
      ctx = new AC();
      filter = ctx.createBiquadFilter();
      filter.type = 'lowpass';
      filter.frequency.value = 420;
      masterGain = ctx.createGain();
      masterGain.gain.value = 0.0001;
      oscMain = ctx.createOscillator();
      oscSub = ctx.createOscillator();
      oscMain.connect(filter);
      oscSub.connect(filter);
      filter.connect(masterGain);
      masterGain.connect(ctx.destination);
      oscMain.start();
      oscSub.start();

      driftOsc = ctx.createOscillator();
      driftOsc.type = 'sawtooth';
      driftOsc.frequency.value = 920;
      driftGain = ctx.createGain();
      driftGain.gain.value = 0.0001;
      driftOsc.connect(driftGain);
      driftGain.connect(ctx.destination);
      driftOsc.start();
      return true;
    } catch (_) {
      return false;
    }
  }

  function setDriving(v) {
    activeVehicle = v || null;
    if (activeVehicle) {
      activeProfile = resolveVehicleAudioProfile(activeVehicle);
      muted = false;
      wrap.style.display = 'block';
      profLabel.textContent = PROFILES[activeProfile].label;
      if (ensureAudio() && ctx.state === 'suspended') {
        try { ctx.resume(); } catch (_) {}
      }
      if (oscMain && oscSub) {
        const p = PROFILES[activeProfile];
        oscMain.type = p.type;
        oscSub.type = 'sine';
      }
    } else {
      muted = true;
      wrap.style.display = 'none';
      if (ctx && masterGain && driftGain) {
        const now = ctx.currentTime;
        masterGain.gain.setTargetAtTime(0.0001, now, 0.04);
        driftGain.gain.setTargetAtTime(0.0001, now, 0.03);
      }
    }
  }

  function triggerBoost() {
    if (!activeVehicle || !ensureAudio()) return;
    try {
      const now = ctx.currentTime;
      const o = ctx.createOscillator();
      const g = ctx.createGain();
      o.type = 'sawtooth';
      o.frequency.setValueAtTime(180, now);
      o.frequency.exponentialRampToValueAtTime(640, now + 0.24);
      g.gain.setValueAtTime(0.09, now);
      g.gain.exponentialRampToValueAtTime(0.0001, now + 0.36);
      o.connect(g); g.connect(ctx.destination);
      o.start(now); o.stop(now + 0.38);
    } catch (_) {}
  }

  function update(dt, state = {}) {
    if (!activeVehicle) {
      if (!muted) setDriving(null);
      return;
    }
    const p = PROFILES[activeProfile] || PROFILES.sedan;
    const speedMs = Math.abs(state.speed || 0);
    const kmh = Math.min(p.maxKmh, Math.round(speedMs * 3.6 * 2.2));
    const maxSpd = Math.max(10, state.maxSpeed || 22);
    const norm = Math.min(1, speedMs / maxSpd);
    const gear = speedMs < 0.3 ? 'N' : (state.speed < -0.2 ? 'R' : String(Math.min(6, 1 + Math.floor(norm * 5.8))));
    const rpmFrac = Math.min(1, 0.14 + ((norm * 5.2) % 1) * 0.62 + norm * 0.35 + (state.drifting ? 0.14 : 0) + (state.boostLeft > 0 ? 0.18 : 0));

    kmhText.textContent = String(kmh);
    unitText.textContent = `KM/H · GEAR ${gear}`;
    driftBadge.textContent = state.boostLeft > 0 ? '小喷 BOOST!' : (state.drifting ? 'DRIFTING!' : 'SHIFT 漂移');
    barFill.style.width = `${Math.round(Math.min(1, Math.max(0, state.driftCharge || 0)) * 100)}%`;

    const lit = Math.round(rpmFrac * N);
    for (let i = 0; i < N; i++) {
      const s = segEls[i];
      if (i < lit) {
        s.el.setAttribute('stroke', s.frac > 0.82 ? '#ef4444' : (s.frac > 0.58 ? '#f59e0b' : '#38bdf8'));
      } else {
        s.el.setAttribute('stroke', 'rgba(148,163,184,0.22)');
      }
    }

    if (ctx && masterGain && oscMain && oscSub && filter) {
      const now = ctx.currentTime;
      const hz = p.baseHz + (p.maxHz - p.baseHz) * rpmFrac;
      oscMain.frequency.setTargetAtTime(hz, now, 0.04);
      oscSub.frequency.setTargetAtTime(p.subHz + (p.maxHz * 0.25) * rpmFrac, now, 0.04);
      filter.frequency.setTargetAtTime(320 + rpmFrac * 1800, now, 0.05);
      masterGain.gain.setTargetAtTime(0.032 + rpmFrac * 0.045, now, 0.05);
      if (driftGain && driftOsc) {
        const sc = state.drifting && speedMs > 4.5 ? Math.min(0.055, 0.02 + Math.abs(state.latVel || 0) * 0.008) : 0.0001;
        driftOsc.frequency.setTargetAtTime(840 + Math.min(360, speedMs * 16), now, 0.04);
        driftGain.gain.setTargetAtTime(sc, now, 0.03);
      }
    }
  }

  return {
    profiles: Object.keys(PROFILES),
    setDriving,
    update,
    triggerBoost,
    isMuted: () => muted,
    getState: () => ({ active: !!activeVehicle, profile: activeProfile, muted, segments: N })
  };
}
