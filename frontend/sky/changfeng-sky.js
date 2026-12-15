/**
 * Changfeng Volumetric Sky World (Script-Mapped Sky Zone, Zero Model Assets)
 * Mounted dynamically by preview/index via GET /api/script-zones?map_id=0
 * Export contract: mountSkyZone({ THREE, scene, cam, ren, ctl, zone, mobile, onStatus })
 */

const HERO_PRESETS = {
  changfeng_white: {
    name: '长风 · 霜白金纹',
    hull: 0xf4f2ec,
    trim: 0xdba948,
    dark: 0x263142,
    silk: 0x3ecae0,
    jet: 0x5be8ff
  },
  qingya_jade: {
    name: '青崖 · 碧玉青瓷',
    hull: 0xd8ebe5,
    trim: 0xe2be6b,
    dark: 0x1f3a3c,
    silk: 0x48d9a4,
    jet: 0x7effd4
  },
  xuantie_dark: {
    name: '玄铁 · 暗夜钛黑',
    hull: 0x2f3848,
    trim: 0xe69f3c,
    dark: 0x141a24,
    silk: 0x4aa8ff,
    jet: 0x6dc8ff
  }
};

function makePrng(seed) {
  let s = seed >>> 0;
  return () => {
    s = (Math.imul(s, 1664525) + 1013904223) >>> 0;
    return s / 4294967296;
  };
}

// Fast deterministic 3D tileable Perlin-Worley + FBM Data3DTexture (64^3, ~18ms)
function buildVolumetricCloudTexture(THREE, size = 64) {
  const data = new Uint8Array(size * size * size * 4);
  const hash3 = (x, y, z, period) => {
    const px = ((x % period) + period) % period;
    const py = ((y % period) + period) % period;
    const pz = ((z % period) + period) % period;
    let h = Math.imul(px, 374761393) + Math.imul(py, 668265263) + Math.imul(pz, 2147483647);
    h = (h ^ (h >>> 13)) >>> 0;
    h = Math.imul(h, 1274126177) >>> 0;
    return ((h ^ (h >>> 16)) >>> 0) / 4294967296;
  };
  const fade = t => t * t * (3 - 2 * t);
  const lerp = (a, b, t) => a + (b - a) * t;

  const valueNoise3 = (x, y, z, period) => {
    const fx = x * period, fy = y * period, fz = z * period;
    const ix = Math.floor(fx), iy = Math.floor(fy), iz = Math.floor(fz);
    const tx = fade(fx - ix), ty = fade(fy - iy), tz = fade(fz - iz);
    const c000 = hash3(ix, iy, iz, period);
    const c100 = hash3(ix + 1, iy, iz, period);
    const c010 = hash3(ix, iy + 1, iz, period);
    const c110 = hash3(ix + 1, iy + 1, iz, period);
    const c001 = hash3(ix, iy, iz + 1, period);
    const c101 = hash3(ix + 1, iy, iz + 1, period);
    const c011 = hash3(ix, iy + 1, iz + 1, period);
    const c111 = hash3(ix + 1, iy + 1, iz + 1, period);
    const x00 = lerp(c000, c100, tx);
    const x10 = lerp(c010, c110, tx);
    const x01 = lerp(c001, c101, tx);
    const x11 = lerp(c011, c111, tx);
    return lerp(lerp(x00, x10, ty), lerp(x01, x11, ty), tz);
  };

  const worley3 = (x, y, z, cells) => {
    const fx = x * cells, fy = y * cells, fz = z * cells;
    const ix = Math.floor(fx), iy = Math.floor(fy), iz = Math.floor(fz);
    let minD = 9.0;
    for (let dz = -1; dz <= 1; dz++) {
      for (let dy = -1; dy <= 1; dy++) {
        for (let dx = -1; dx <= 1; dx++) {
          const cx = ix + dx, cy = iy + dy, cz = iz + dz;
          const ox = hash3(cx, cy, cz, cells);
          const oy = hash3(cx + 17, cy + 31, cz + 11, cells);
          const oz = hash3(cx + 53, cy + 7, cz + 29, cells);
          const ddx = (cx + ox) - fx;
          const ddy = (cy + oy) - fy;
          const ddz = (cz + oz) - fz;
          const d = ddx * ddx + ddy * ddy + ddz * ddz;
          if (d < minD) minD = d;
        }
      }
    }
    return 1.0 - Math.min(1.0, Math.sqrt(minD));
  };

  let ptr = 0;
  for (let z = 0; z < size; z++) {
    const nz = z / size;
    for (let y = 0; y < size; y++) {
      const ny = y / size;
      for (let x = 0; x < size; x++) {
        const nx = x / size;
        const pfbm =
          valueNoise3(nx, ny, nz, 4) * 0.56 +
          valueNoise3(nx, ny, nz, 8) * 0.28 +
          valueNoise3(nx, ny, nz, 16) * 0.16;
        const w1 = worley3(nx, ny, nz, 4);
        const w2 = worley3(nx, ny, nz, 8);
        const w3 = worley3(nx, ny, nz, 16);
        const baseShape = Math.min(1, Math.max(0, pfbm * 0.62 + w1 * 0.38));
        data[ptr++] = Math.round(baseShape * 255);
        data[ptr++] = Math.round(w1 * 255);
        data[ptr++] = Math.round(w2 * 255);
        data[ptr++] = Math.round(w3 * 255);
      }
    }
  }
  const tex = new THREE.Data3DTexture(data, size, size, size);
  tex.format = THREE.RGBAFormat;
  tex.type = THREE.UnsignedByteType;
  tex.minFilter = THREE.LinearFilter;
  tex.magFilter = THREE.LinearFilter;
  tex.wrapS = THREE.RepeatWrapping;
  tex.wrapT = THREE.RepeatWrapping;
  tex.wrapR = THREE.RepeatWrapping;
  tex.unpackAlignment = 1;
  tex.needsUpdate = true;
  return tex;
}

// Procedural Winged Mecha Protagonist (Zero GLB Models)
function buildWingedMecha(THREE, presetKey, track) {
  const pal = HERO_PRESETS[presetKey] || HERO_PRESETS.changfeng_white;
  const root = new THREE.Group();
  root.name = 'changfeng-protagonist';

  const hullMat = track(new THREE.MeshStandardMaterial({ color: pal.hull, roughness: 0.26, metalness: 0.18 }));
  const trimMat = track(new THREE.MeshStandardMaterial({ color: pal.trim, roughness: 0.24, metalness: 0.78, emissive: pal.trim, emissiveIntensity: 0.12 }));
  const darkMat = track(new THREE.MeshStandardMaterial({ color: pal.dark, roughness: 0.55, metalness: 0.45 }));
  const silkMat = track(new THREE.MeshStandardMaterial({ color: pal.silk, roughness: 0.25, metalness: 0.1, emissive: pal.silk, emissiveIntensity: 0.48, side: THREE.DoubleSide, transparent: true, opacity: 0.88 }));
  const jetMat = track(new THREE.MeshBasicMaterial({ color: pal.jet, transparent: true, opacity: 0.85, blending: THREE.AdditiveBlending, depthWrite: false }));

  // Sleek fuselage torso + chest plate + waist
  const torso = new THREE.Mesh(track(new THREE.CapsuleGeometry(0.68, 1.45, 8, 14)), hullMat);
  torso.position.set(0, 2.35, 0);
  root.add(torso);

  const chest = new THREE.Mesh(track(new THREE.BoxGeometry(1.42, 0.95, 0.92)), hullMat);
  chest.position.set(0, 2.72, 0.08);
  root.add(chest);

  const chestCrest = new THREE.Mesh(track(new THREE.OctahedronGeometry(0.28, 0)), trimMat);
  chestCrest.scale.set(1.1, 1.4, 0.45);
  chestCrest.position.set(0, 2.75, 0.55);
  root.add(chestCrest);

  // Sculpted mecha helm + glowing cyan visor + golden crest
  const head = new THREE.Mesh(track(new THREE.SphereGeometry(0.46, 14, 12)), hullMat);
  head.scale.set(0.92, 1.05, 1.08);
  head.position.set(0, 3.62, 0.04);
  root.add(head);

  const visor = new THREE.Mesh(track(new THREE.BoxGeometry(0.68, 0.18, 0.34)), silkMat);
  visor.position.set(0, 3.62, 0.32);
  root.add(visor);

  const vFin = new THREE.Mesh(track(new THREE.ConeGeometry(0.14, 0.72, 4)), trimMat);
  vFin.position.set(0, 4.02, 0.24);
  vFin.rotation.x = -0.35;
  root.add(vFin);

  // Shoulders + Arms + Legs (streamlined flight pose)
  for (const s of [-1, 1]) {
    const pauldron = new THREE.Mesh(track(new THREE.ConeGeometry(0.56, 1.05, 6)), hullMat);
    pauldron.position.set(s * 1.08, 3.02, 0);
    pauldron.rotation.z = -s * 0.72;
    root.add(pauldron);

    const trimRing = new THREE.Mesh(track(new THREE.TorusGeometry(0.38, 0.06, 6, 14)), trimMat);
    trimRing.position.set(s * 0.98, 2.95, 0);
    trimRing.rotation.y = Math.PI / 2;
    root.add(trimRing);

    const arm = new THREE.Mesh(track(new THREE.CapsuleGeometry(0.22, 1.05, 6, 10)), darkMat);
    arm.position.set(s * 1.18, 2.15, 0.08);
    arm.rotation.z = s * 0.14;
    root.add(arm);

    const leg = new THREE.Mesh(track(new THREE.CapsuleGeometry(0.28, 1.35, 6, 10)), hullMat);
    leg.position.set(s * 0.42, 0.95, -0.05);
    root.add(leg);

    const greave = new THREE.Mesh(track(new THREE.ConeGeometry(0.32, 0.85, 6)), trimMat);
    greave.position.set(s * 0.44, 0.42, 0.02);
    greave.rotation.x = Math.PI;
    root.add(greave);
  }

  // Sweeping aerodynamic wings (left & right pivot for dynamic banking/flapping)
  const wingL = new THREE.Group();
  wingL.position.set(-0.62, 2.85, -0.42);
  const wingR = new THREE.Group();
  wingR.position.set(0.62, 2.85, -0.42);
  root.add(wingL, wingR);

  for (const [side, grp] of [[-1, wingL], [1, wingR]]) {
    const mainBlade = new THREE.Mesh(track(new THREE.BoxGeometry(4.6, 0.14, 1.15)), hullMat);
    mainBlade.position.set(side * 2.35, 0.25, -0.35);
    mainBlade.rotation.y = -side * 0.24;
    mainBlade.rotation.z = side * 0.14;
    grp.add(mainBlade);

    const goldEdge = new THREE.Mesh(track(new THREE.BoxGeometry(4.75, 0.1, 0.22)), trimMat);
    goldEdge.position.set(side * 2.4, 0.28, 0.24);
    goldEdge.rotation.y = -side * 0.24;
    goldEdge.rotation.z = side * 0.14;
    grp.add(goldEdge);

    // 4 layered energy feathers per wing
    for (let f = 0; f < 4; f++) {
      const len = 3.6 - f * 0.55;
      const feather = new THREE.Mesh(track(new THREE.PlaneGeometry(len, 0.55)), silkMat);
      feather.position.set(side * (1.25 + f * 0.88), -0.05 - f * 0.12, -0.78 - f * 0.16);
      feather.rotation.x = -Math.PI / 2 + 0.18;
      feather.rotation.z = -side * (0.28 + f * 0.08);
      grp.add(feather);
    }
  }

  // Dorsal thruster pods + animated plasma plumes
  const plumes = [];
  for (const s of [-1, 1]) {
    const pod = new THREE.Mesh(track(new THREE.CylinderGeometry(0.22, 0.32, 1.05, 10)), darkMat);
    pod.position.set(s * 0.46, 2.55, -0.58);
    pod.rotation.x = 0.22;
    root.add(pod);

    const plume = new THREE.Mesh(track(new THREE.ConeGeometry(0.24, 2.2, 10, 1, true)), jetMat);
    plume.position.set(s * 0.46, 1.35, -0.82);
    plume.rotation.x = Math.PI + 0.22;
    root.add(plume);
    plumes.push(plume);
  }

  // Flowing energy silk ribbons trailing behind shoulders
  const ribbons = [];
  for (const s of [-1, 1]) {
    const rGeo = track(new THREE.PlaneGeometry(0.32, 4.4, 1, 10));
    const ribbon = new THREE.Mesh(rGeo, silkMat);
    ribbon.position.set(s * 0.92, 2.65, -2.55);
    ribbon.rotation.x = Math.PI / 2;
    root.add(ribbon);
    ribbons.push({ mesh: ribbon, geo: rGeo, side: s });
  }

  // Scale hero cleanly so it is clearly readable from both ground city and sky chase camera
  root.scale.setScalar(2.4);

  function setPreset(key) {
    const p = HERO_PRESETS[key] || HERO_PRESETS.changfeng_white;
    hullMat.color.setHex(p.hull);
    trimMat.color.setHex(p.trim);
    trimMat.emissive.setHex(p.trim);
    darkMat.color.setHex(p.dark);
    silkMat.color.setHex(p.silk);
    silkMat.emissive.setHex(p.silk);
    jetMat.color.setHex(p.jet);
  }

  function animate(t, speedRatio, flying) {
    const flap = flying ? Math.sin(t * 3.8) * 0.08 + speedRatio * 0.14 : Math.sin(t * 1.8) * 0.03;
    wingL.rotation.z = flap;
    wingR.rotation.z = -flap;
    const plumeScale = flying ? 0.75 + speedRatio * 1.15 + Math.sin(t * 24) * 0.12 : 0.18;
    for (const pl of plumes) {
      pl.scale.set(1, plumeScale, 1);
      pl.visible = flying || plumeScale > 0.12;
    }
    for (const rb of ribbons) {
      const pos = rb.geo.attributes.position;
      for (let i = 0; i < pos.count; i++) {
        const y = pos.getY(i);
        const factor = (2.2 - y) / 4.4;
        pos.setZ(i, Math.sin(t * (flying ? 6.5 : 2.5) - factor * 4.5 + rb.side) * 0.28 * factor);
      }
      pos.needsUpdate = true;
    }
  }

  return { root, setPreset, animate };
}

// Build Procedural Floating Mountain with bottom strictly at baseY (80m for main peak)
function buildFloatingIsland(THREE, { x, baseY, z, radius, height, isMain, seed }, mats, track) {
  const grp = new THREE.Group();
  const rnd = makePrng(seed);

  // Displaced inverted rocky peak whose lowest vertex sits at y = 0 in local space -> world y = baseY
  const coneGeo = track(new THREE.ConeGeometry(radius * 0.86, height, isMain ? 24 : 14, isMain ? 10 : 6));
  coneGeo.rotateX(Math.PI);
  coneGeo.translate(0, height * 0.5, 0);
  const pa = coneGeo.attributes.position;
  const cols = [];
  const cShadow = new THREE.Color(0x4b5159);
  const cMid = new THREE.Color(0x7d7466);
  const cWarm = new THREE.Color(0xb4a287);
  const cMoss = new THREE.Color(0x617c5d);
  const tc = new THREE.Color();

  for (let i = 0; i < pa.count; i++) {
    let vx = pa.getX(i), vy = pa.getY(i), vz = pa.getZ(i);
    const yn = Math.max(0, Math.min(1, vy / height));
    const ang = Math.atan2(vz, vx);
    // Keep bottom tip strictly >= 0 so bottom is NEVER below baseY
    if (yn > 0.04) {
      const ridge = 1.0 + 0.16 * Math.sin(ang * 5 + seed) + 0.09 * Math.cos(ang * 9 - yn * 7);
      vx *= ridge;
      vz *= ridge;
      pa.setXYZ(i, vx, vy, vz);
    } else {
      pa.setY(i, 0);
    }
    const strata = 0.5 + 0.5 * Math.sin(yn * 26 + ang * 2.5);
    tc.copy(cShadow).lerp(strata > 0.65 ? cWarm : cMid, strata);
    if (yn > 0.84) tc.lerp(cMoss, (yn - 0.84) / 0.16);
    cols.push(tc.r, tc.g, tc.b);
  }
  coneGeo.setAttribute('color', new THREE.Float32BufferAttribute(cols, 3));
  coneGeo.computeVertexNormals();
  const rock = new THREE.Mesh(coneGeo, mats.rock);
  grp.add(rock);

  // Verdant plateau cap
  const capH = isMain ? 22 : 14;
  const cap = new THREE.Mesh(track(new THREE.CylinderGeometry(radius * 0.94, radius * 0.84, capH, isMain ? 22 : 14)), mats.grass);
  cap.position.y = height + capH * 0.35;
  grp.add(cap);

  // Stylized plateau pines
  const treeCount = isMain ? 16 : 7;
  for (let k = 0; k < treeCount; k++) {
    const a = (k / treeCount) * Math.PI * 2 + rnd() * 0.5;
    const r = radius * (0.28 + rnd() * 0.54);
    const th = (isMain ? 24 : 18) + rnd() * 14;
    const tree = new THREE.Mesh(track(new THREE.ConeGeometry(th * 0.28, th, 7)), mats.pine);
    tree.position.set(Math.cos(a) * r, height + capH * 0.8 + th * 0.42, Math.sin(a) * r);
    grp.add(tree);
  }

  // Main peak 青崖天门 landmarks: ancient stone archway + cascading waterfall ribbons
  const waterfalls = [];
  if (isMain) {
    const topY = height + capH * 0.82;
    const pillarL = new THREE.Mesh(track(new THREE.BoxGeometry(10, 48, 12)), mats.stone);
    const pillarR = new THREE.Mesh(track(new THREE.BoxGeometry(10, 48, 12)), mats.stone);
    pillarL.position.set(-22, topY + 24, 0);
    pillarR.position.set(22, topY + 24, 0);
    const lintel = new THREE.Mesh(track(new THREE.BoxGeometry(66, 9, 16)), mats.stone);
    lintel.position.set(0, topY + 50, 0);
    const roofCap = new THREE.Mesh(track(new THREE.BoxGeometry(74, 5, 19)), mats.gold);
    roofCap.position.set(0, topY + 57, 0);
    grp.add(pillarL, pillarR, lintel, roofCap);

    // 2 cascading waterfalls plunging from plateau toward baseY
    for (const wa of [0.4, 2.3]) {
      const wf = new THREE.Mesh(track(new THREE.PlaneGeometry(14, height * 0.88)), mats.water);
      wf.position.set(Math.cos(wa) * radius * 0.84, height * 0.54, Math.sin(wa) * radius * 0.84);
      wf.lookAt(Math.cos(wa) * radius * 2, height * 0.54, Math.sin(wa) * radius * 2);
      grp.add(wf);
      waterfalls.push(wf);
    }
  }

  grp.position.set(x, baseY, z);
  return { group: grp, waterfalls, minY: baseY, maxY: baseY + height + capH + (isMain ? 62 : 34) };
}

// Build Procedural Golden Ring Tower (金色环塔) inside sky zone
function buildGoldenRingTower(THREE, pos, mats, track) {
  const grp = new THREE.Group();
  grp.position.copy(pos);

  const spire = new THREE.Mesh(track(new THREE.CylinderGeometry(8, 22, 340, 12)), mats.gold);
  spire.position.y = 0;
  grp.add(spire);

  const ringOuter = new THREE.Mesh(track(new THREE.TorusGeometry(155, 7.5, 12, 72)), mats.gold);
  ringOuter.position.y = 75;
  ringOuter.rotation.y = 0.42;
  grp.add(ringOuter);

  const ringMid = new THREE.Mesh(track(new THREE.TorusGeometry(108, 5.5, 10, 64)), mats.gold);
  ringMid.position.y = 75;
  ringMid.rotation.x = 0.55;
  grp.add(ringMid);

  const core = new THREE.Mesh(track(new THREE.OctahedronGeometry(26, 1)), mats.aura);
  core.position.y = 75;
  grp.add(core);

  const beam = new THREE.Mesh(track(new THREE.CylinderGeometry(10, 16, 420, 12, 1, true)), mats.beam);
  beam.position.y = 95;
  grp.add(beam);

  return { group: grp, ringOuter, ringMid, core };
}

export function mountSkyZone({ THREE, scene, cam, ren, ctl, zone, mobile = false, onStatus } = {}) {
  const params = zone?.params || {};
  const minX = (zone?.min_x_mm ?? -2360000) / 1000;
  const maxX = (zone?.max_x_mm ?? 2440000) / 1000;
  const minY = (zone?.min_y_mm ?? 80000) / 1000;
  const maxY = (zone?.max_y_mm ?? 1280000) / 1000;
  const minZ = (zone?.min_z_mm ?? -2408000) / 1000;
  const maxZ = (zone?.max_z_mm ?? 2392000) / 1000;
  const center = new THREE.Vector3(
    (zone?.center_x_mm ?? 40000) / 1000,
    (zone?.center_y_mm ?? 320000) / 1000,
    (zone?.center_z_mm ?? -8000) / 1000
  );
  const groundCenter = new THREE.Vector3(center.x, 0, center.z);
  const mainBaseY = (params.main_mountain_base_y_mm ?? 80000) / 1000;
  const cloudBaseY = (params.cloud_base_y_mm ?? 110000) / 1000;
  const cloudTopY = (params.cloud_top_y_mm ?? 420000) / 1000;
  const cruiseAlt = (params.cruise_alt_mm ?? 360000) / 1000;
  const loadDist = (zone?.load_dist_mm ?? 3200000) / 1000;
  const unloadDist = (zone?.unload_dist_mm ?? 3800000) / 1000;
  const loadMinY = (zone?.load_min_y_mm ?? 0) / 1000;
  const unloadMinY = (zone?.unload_min_y_mm ?? -1000000) / 1000;
  const heroSpawnArr = params.hero_spawn_ground_mm || [40000, 0, 120000];
  const heroSpawnGround = new THREE.Vector3(heroSpawnArr[0] / 1000, heroSpawnArr[1] / 1000, heroSpawnArr[2] / 1000);
  const towerOff = params.golden_tower_offset_mm || [1120000, 340000, -720000];
  const presetList = Array.isArray(params.hero_presets) && params.hero_presets.length
    ? params.hero_presets
    : Object.keys(HERO_PRESETS);

  const skyGroup = new THREE.Group();
  skyGroup.name = `script-zone:${zone?.zone_key || 'sky_changfeng_cloudsea'}`;
  scene.add(skyGroup);

  const disposables = [];
  const track = x => { disposables.push(x); return x; };

  // 1. Atmospheric Sky Gradient Dome (always visible above ground city & sky zone)
  const sunDir = new THREE.Vector3(0.46, 0.58, -0.67).normalize();
  const domeMat = track(new THREE.ShaderMaterial({
    side: THREE.BackSide,
    depthWrite: false,
    fog: false,
    uniforms: {
      uSunDir: { value: sunDir },
      uZenith: { value: new THREE.Color(0x21528c) },
      uHorizon: { value: new THREE.Color(0xc8dcf0) },
      uGlow: { value: new THREE.Color(0xffe7bd) }
    },
    vertexShader: `
      varying vec3 vDir;
      void main() {
        vDir = normalize(position);
        gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.0);
      }
    `,
    fragmentShader: `
      varying vec3 vDir;
      uniform vec3 uSunDir, uZenith, uHorizon, uGlow;
      void main() {
        float h = clamp(vDir.y, -0.2, 1.0);
        vec3 col = mix(uHorizon, uZenith, smoothstep(-0.04, 0.72, h));
        float sunAmt = max(dot(normalize(vDir), uSunDir), 0.0);
        col += uGlow * (pow(sunAmt, 10.0) * 0.34 + pow(sunAmt, 160.0) * 0.9);
        gl_FragColor = vec4(col, 1.0);
      }
    `
  }));
  const dome = new THREE.Mesh(track(new THREE.SphereGeometry(5400, 28, 16)), domeMat);
  dome.position.copy(groundCenter);
  dome.frustumCulled = false;
  dome.renderOrder = 0;
  skyGroup.add(dome);

  // 2. True WebGL2 3D Volumetric Cloud Sea Raymarcher (Perlin-Worley + FBM + IGN + HG + Powder)
  const cloudTex3D = track(buildVolumetricCloudTexture(THREE, 64));
  const boxW = maxX - minX;
  const boxH = cloudTopY - cloudBaseY;
  const boxD = maxZ - minZ;
  const cloudMin = new THREE.Vector3(minX, cloudBaseY, minZ);
  const cloudMax = new THREE.Vector3(maxX, cloudTopY, maxZ);

  const cloudMat = track(new THREE.ShaderMaterial({
    glslVersion: THREE.GLSL3,
    transparent: true,
    depthWrite: false,
    depthTest: true,
    side: THREE.BackSide,
    uniforms: {
      uNoise3D: { value: cloudTex3D },
      uBoxMin: { value: cloudMin },
      uBoxMax: { value: cloudMax },
      uCenter: { value: groundCenter },
      uSunDir: { value: sunDir },
      uTime: { value: 0 },
      uSteps: { value: mobile ? 18 : 26 },
      uWarm: { value: new THREE.Color(0xfff5e4) },
      uCool: { value: new THREE.Color(0x88a5c8) },
      uDeep: { value: new THREE.Color(0x5d7aa0) }
    },
    vertexShader: `
      out vec3 vWorldPos;
      void main() {
        vec4 wp = modelMatrix * vec4(position, 1.0);
        vWorldPos = wp.xyz;
        gl_Position = projectionMatrix * viewMatrix * wp;
      }
    `,
    fragmentShader: `
      precision highp float;
      precision highp sampler3D;
      in vec3 vWorldPos;
      out vec4 fragColor;

      uniform sampler3D uNoise3D;
      uniform vec3 uBoxMin, uBoxMax, uCenter, uSunDir;
      uniform float uTime, uSteps;
      uniform vec3 uWarm, uCool, uDeep;

      vec2 intersectBox(vec3 ro, vec3 rd, vec3 bmin, vec3 bmax) {
        vec3 inv = 1.0 / (rd + vec3(1e-6));
        vec3 t0 = (bmin - ro) * inv;
        vec3 t1 = (bmax - ro) * inv;
        vec3 tmin = min(t0, t1);
        vec3 tmax = max(t0, t1);
        float nearT = max(max(tmin.x, tmin.y), tmin.z);
        float farT = min(min(tmax.x, tmax.y), tmax.z);
        return vec2(max(nearT, 0.0), farT);
      }

      float ign(vec2 p) {
        return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
      }

      float hg(float cosTheta, float g) {
        float g2 = g * g;
        return (1.0 - g2) / (4.0 * 3.14159265 * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 0.01), 1.5));
      }

      float sampleCloud(vec3 p) {
        float h = clamp((p.y - uBoxMin.y) / max(uBoxMax.y - uBoxMin.y, 1.0), 0.0, 1.0);
        float hGrad = smoothstep(0.0, 0.16, h) * smoothstep(1.0, 0.56, h);

        vec3 wind = vec3(uTime * 11.0, 0.0, uTime * 4.5);
        vec3 uvw = (p + wind) * vec3(0.00052, 0.00145, 0.00052);
        vec4 n = texture(uNoise3D, uvw);
        float fbm = n.g * 0.55 + n.b * 0.30 + n.a * 0.15;
        float base = mix(n.r, fbm, 0.48);
        // Sculpt billowing cumulus billows with sharp tops and soft undersides
        float detail = n.a * 0.22;
        float shape = clamp(base - detail * (1.0 - h * 0.5), 0.0, 1.0);

        // Soft thinning window over ground city core so ground city remains clearly visible
        float distCore = length(p.xz - uCenter.xz);
        float cityClear = mix(0.76, 1.0, smoothstep(140.0, 520.0, distCore));
        float edgeFade =
          smoothstep(uBoxMin.x, uBoxMin.x + 320.0, p.x) *
          smoothstep(uBoxMax.x, uBoxMax.x - 320.0, p.x) *
          smoothstep(uBoxMin.z, uBoxMin.z + 320.0, p.z) *
          smoothstep(uBoxMax.z, uBoxMax.z - 320.0, p.z);

        float d = (shape * hGrad * cityClear - 0.17) * 4.2;
        return max(d, 0.0) * edgeFade;
      }

      void main() {
        vec3 ro = cameraPosition;
        vec3 rd = normalize(vWorldPos - ro);
        vec2 hit = intersectBox(ro, rd, uBoxMin, uBoxMax);
        if (hit.y <= hit.x) discard;

        float maxMarch = min(hit.y - hit.x, 3600.0);
        float stepSize = maxMarch / uSteps;
        float t = hit.x + stepSize * ign(gl_FragCoord.xy);

        float cosTheta = dot(rd, uSunDir);
        float phase = mix(hg(cosTheta, 0.62), hg(cosTheta, -0.18), 0.35);

        vec3 accum = vec3(0.0);
        float trans = 1.0;

        for (int i = 0; i < 28; i++) {
          if (float(i) >= uSteps || trans < 0.03) break;
          vec3 pos = ro + rd * t;
          float dens = sampleCloud(pos);
          if (dens > 0.006) {
            // Directional light march (2 taps) + height ambient for fast, crisp self-shadowing
            float shadow = sampleCloud(pos + uSunDir * 48.0) * 0.65
                         + sampleCloud(pos + uSunDir * 135.0) * 0.45;

            float beer = exp(-shadow * 1.65);
            float powder = 1.0 - exp(-dens * 2.4);
            float lightEnergy = mix(0.28, 1.0, beer * (0.48 + 0.52 * powder));
            float hNorm = clamp((pos.y - uBoxMin.y) / max(uBoxMax.y - uBoxMin.y, 1.0), 0.0, 1.0);

            vec3 baseCol = mix(uDeep, uCool, smoothstep(0.05, 0.52, hNorm));
            vec3 litCol = mix(baseCol, uWarm, clamp(lightEnergy * (0.72 + phase * 0.85), 0.0, 1.0));

            float alpha = 1.0 - exp(-dens * stepSize * 0.026);
            accum += trans * litCol * alpha;
            trans *= (1.0 - alpha);
          }
          t += stepSize;
        }

        float finalAlpha = clamp(1.0 - trans, 0.0, 0.94);
        if (finalAlpha < 0.01) discard;
        fragColor = vec4(accum / max(finalAlpha, 0.001), finalAlpha);
      }
    `
  }));

  const cloudVolume = new THREE.Mesh(track(new THREE.BoxGeometry(boxW, boxH, boxD)), cloudMat);
  cloudVolume.position.set((minX + maxX) * 0.5, (cloudBaseY + cloudTopY) * 0.5, (minZ + maxZ) * 0.5);
  cloudVolume.frustumCulled = false;
  cloudVolume.renderOrder = 5;
  skyGroup.add(cloudVolume);

  // 3. Procedural Floating Mountains & Golden Ring Tower (All strictly within sky zone bounds)
  const sharedMats = {
    rock: track(new THREE.MeshStandardMaterial({ vertexColors: true, roughness: 0.94, flatShading: true })),
    grass: track(new THREE.MeshStandardMaterial({ color: 0x678a61, roughness: 0.92, flatShading: true })),
    pine: track(new THREE.MeshStandardMaterial({ color: 0x3b6344, roughness: 0.9, flatShading: true })),
    stone: track(new THREE.MeshStandardMaterial({ color: 0xcdc4b2, roughness: 0.82 })),
    gold: track(new THREE.MeshStandardMaterial({ color: 0xdfa942, metalness: 0.78, roughness: 0.24, emissive: 0x422600 })),
    aura: track(new THREE.MeshStandardMaterial({ color: 0x62f0ff, emissive: 0x2ec7e6, emissiveIntensity: 0.85, roughness: 0.15 })),
    beam: track(new THREE.MeshBasicMaterial({ color: 0xffe09a, transparent: true, opacity: 0.22, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide })),
    water: track(new THREE.MeshBasicMaterial({ color: 0xc2ecff, transparent: true, opacity: 0.62, side: THREE.DoubleSide, depthWrite: false }))
  };

  const islandSpecs = [
    // Main Floating Mountain (青崖天门) — bottom STRICTLY at mainBaseY = 80m
    { name: '青崖天门(主山)', x: center.x + 260, baseY: mainBaseY, z: center.z - 420, radius: 138, height: 196, isMain: true, seed: 101 },
    { name: '雪岭天井', x: center.x - 760, baseY: 135, z: center.z - 640, radius: 108, height: 158, isMain: false, seed: 202 },
    { name: '扶摇云舟', x: center.x + 860, baseY: 150, z: center.z + 240, radius: 98, height: 146, isMain: false, seed: 303 },
    { name: '雷池悬峰', x: center.x - 920, baseY: 175, z: center.z + 480, radius: 94, height: 138, isMain: false, seed: 404 },
    { name: '镜台云峰', x: center.x + 180, baseY: 165, z: center.z + 860, radius: 102, height: 142, isMain: false, seed: 505 },
    { name: '双璧西峰', x: center.x - 520, baseY: 120, z: center.z + 180, radius: 84, height: 126, isMain: false, seed: 606 },
    { name: '双璧东峰', x: center.x + 680, baseY: 190, z: center.z - 940, radius: 90, height: 132, isMain: false, seed: 707 }
  ];

  const builtIslands = [];
  for (const spec of islandSpecs) {
    // Clamp coordinates strictly inside sky zone AABB
    spec.x = Math.max(minX + spec.radius + 40, Math.min(maxX - spec.radius - 40, spec.x));
    spec.z = Math.max(minZ + spec.radius + 40, Math.min(maxZ - spec.radius - 40, spec.z));
    spec.baseY = Math.max(minY, spec.baseY);
    const built = buildFloatingIsland(THREE, spec, sharedMats, track);
    skyGroup.add(built.group);
    builtIslands.push({ ...spec, ...built });
  }

  // Golden Ring Tower (金色环塔) inside sky zone
  const towerPos = new THREE.Vector3(
    Math.max(minX + 200, Math.min(maxX - 200, center.x + towerOff[0] / 1000)),
    Math.max(minY + 180, Math.min(maxY - 260, towerOff[1] / 1000)),
    Math.max(minZ + 200, Math.min(maxZ - 200, center.z + towerOff[2] / 1000))
  );
  const goldenTower = buildGoldenRingTower(THREE, towerPos, sharedMats, track);
  skyGroup.add(goldenTower.group);

  // 4. Selectable Flying Protagonist (Same entity on ground city & sky cruise)
  let presetIndex = 0;
  const hero = buildWingedMecha(THREE, presetList[presetIndex], track);
  hero.root.position.copy(heroSpawnGround);
  scene.add(hero.root);

  // State machine: mode = 'ground' | 'takeoff' | 'flight' | 'landing'
  let mode = 'ground';
  let autopilot = false;
  let loaded = true;
  let simTime = 0;
  let orbitAngle = 0.65;
  let yaw = 0.4;
  let pitch = 0;
  let roll = 0;
  let speed = 0;

  const keys = Object.create(null);
  const touchInput = { x: 0, y: 0, climb: 0, boost: false };

  const savedView = {
    pos: cam.position.clone(),
    target: ctl ? ctl.target.clone() : groundCenter.clone(),
    fog: scene.fog,
    far: cam.far
  };

  // Ensure camera far plane covers the entire sky zone without clipping
  cam.far = Math.max(cam.far, 7800);
  cam.updateProjectionMatrix();
  scene.background = null;
  scene.fog = new THREE.Fog(0xb8d4eb, 1400, 5600);

  // 5. Build HUD Controls (起飞/降落, 天空巡航, 主角切换, 移动端操控)
  const hud = document.createElement('div');
  hud.className = 'cf-sky-hud';
  hud.innerHTML = `
    <div class="cf-sky-row">
      <button class="cf-btn" id="cfFlightBtn">起飞升空</button>
      <button class="cf-btn secondary" id="cfAutoBtn">天空巡航</button>
      <button class="cf-btn" id="cfHeroBtn">主角：${HERO_PRESETS[presetList[0]].name}</button>
    </div>
  `;
  document.body.appendChild(hud);

  const badge = document.createElement('div');
  badge.className = 'cf-sky-badge';
  document.body.appendChild(badge);

  const keyHint = document.createElement('div');
  keyHint.className = 'cf-key-hint';
  keyHint.textContent = 'WASD 飞行转向 · Q/E 升降 · Shift 加速 · 拖动自由观景 · 按「降落」返回地面城';
  document.body.appendChild(keyHint);

  const touchPad = document.createElement('div');
  touchPad.className = 'cf-touch-pad';
  touchPad.innerHTML = `
    <div class="cf-stick" id="cfStick"><div class="cf-stick-knob" id="cfKnob"></div></div>
    <div class="cf-alt-col">
      <button class="cf-alt-btn" data-act="up">爬升</button>
      <button class="cf-alt-btn" data-act="boost">加速</button>
      <button class="cf-alt-btn" data-act="down">下降</button>
    </div>
  `;
  document.body.appendChild(touchPad);

  const btnFlight = hud.querySelector('#cfFlightBtn');
  const btnAuto = hud.querySelector('#cfAutoBtn');
  const btnHero = hud.querySelector('#cfHeroBtn');
  const stick = touchPad.querySelector('#cfStick');
  const knob = touchPad.querySelector('#cfKnob');

  function syncBarOffset() {
    const bar = document.getElementById('bar');
    if (bar) document.documentElement.style.setProperty('--cf-bar-h', (bar.offsetHeight + 8) + 'px');
  }
  syncBarOffset();

  function updateHud() {
    syncBarOffset();
    const inAir = mode === 'takeoff' || mode === 'flight';
    const leg = document.getElementById('legend');
    if (leg && mobile) leg.style.display = inAir ? 'none' : 'block';
    btnFlight.textContent = inAir ? '降落回城' : '起飞升空';
    btnFlight.classList.toggle('active', inAir);
    btnAuto.classList.toggle('active', autopilot && inAir);
    btnAuto.textContent = autopilot && inAir ? '手动接管' : '天空巡航';
    btnHero.textContent = `主角：${HERO_PRESETS[presetList[presetIndex]].name}`;
    touchPad.classList.toggle('visible', mobile && inAir && !autopilot);
    keyHint.classList.toggle('visible', !mobile && inAir && !autopilot);

    const p = hero.root.position;
    const alt = Math.max(0, p.y);
    const layerStr = alt >= minY ? '天空脚本区 (Layer 1)' : '地面城 (Layer 0)';
    badge.innerHTML =
      `<b>长风天空脚本区</b> · ${layerStr} · 高度 <b>${alt.toFixed(0)} m</b>` +
      `<span class="cf-sub">主山山底 ${mainBaseY} m · 3D体积云海(${mobile ? '18' : '26'}步) · 零模型脚本映射 · ${loaded ? '已挂载' : '远距待机'}</span>`;
  }

  function startTakeoff(enableAuto = false) {
    if (mode === 'ground' || mode === 'landing') {
      savedView.pos.copy(cam.position);
      if (ctl) savedView.target.copy(ctl.target);
      mode = 'takeoff';
    }
    autopilot = enableAuto;
    if (ctl) ctl.enabled = false;
    updateHud();
    onStatus?.({ mode, autopilot, loaded });
  }

  function startLanding() {
    autopilot = false;
    mode = 'landing';
    if (ctl) ctl.enabled = false;
    updateHud();
    onStatus?.({ mode, autopilot, loaded });
  }

  function setCruise(on) {
    if (on) {
      startTakeoff(true);
    } else if (mode === 'flight' || mode === 'takeoff') {
      autopilot = false;
      updateHud();
    }
  }

  function cyclePreset() {
    presetIndex = (presetIndex + 1) % presetList.length;
    hero.setPreset(presetList[presetIndex]);
    updateHud();
  }

  btnFlight.addEventListener('click', () => {
    if (mode === 'flight' || mode === 'takeoff') startLanding();
    else startTakeoff(false);
  });
  btnAuto.addEventListener('click', () => {
    if (mode === 'flight' || mode === 'takeoff') {
      autopilot = !autopilot;
      updateHud();
    } else {
      startTakeoff(true);
    }
  });
  btnHero.addEventListener('click', cyclePreset);

  const onKeyDown = e => {
    keys[e.code] = true;
    if (e.code === 'KeyF' && !e.repeat) {
      if (mode === 'ground') startTakeoff(false);
      else if (mode === 'flight') startLanding();
    }
  };
  const onKeyUp = e => { keys[e.code] = false; };
  window.addEventListener('keydown', onKeyDown);
  window.addEventListener('keyup', onKeyUp);

  // Mobile touch joystick & altitude buttons
  let stickId = null;
  const stickRect = () => stick.getBoundingClientRect();
  stick.addEventListener('pointerdown', e => {
    stickId = e.pointerId;
    stick.setPointerCapture(stickId);
  });
  stick.addEventListener('pointermove', e => {
    if (e.pointerId !== stickId) return;
    const r = stickRect();
    const dx = Math.max(-34, Math.min(34, e.clientX - (r.left + r.width / 2)));
    const dy = Math.max(-34, Math.min(34, e.clientY - (r.top + r.height / 2)));
    knob.style.transform = `translate(${dx}px, ${dy}px)`;
    touchInput.x = dx / 34;
    touchInput.y = -dy / 34;
  });
  const resetStick = e => {
    if (e.pointerId !== stickId) return;
    stickId = null;
    knob.style.transform = 'translate(0,0)';
    touchInput.x = 0;
    touchInput.y = 0;
  };
  stick.addEventListener('pointerup', resetStick);
  stick.addEventListener('pointercancel', resetStick);

  for (const b of touchPad.querySelectorAll('.cf-alt-btn')) {
    const act = b.dataset.act;
    const setAct = on => {
      b.classList.toggle('pressed', on);
      if (act === 'up') touchInput.climb = on ? 1 : 0;
      else if (act === 'down') touchInput.climb = on ? -1 : 0;
      else if (act === 'boost') touchInput.boost = on;
    };
    b.addEventListener('pointerdown', e => { e.preventDefault(); setAct(true); });
    b.addEventListener('pointerup', () => setAct(false));
    b.addEventListener('pointercancel', () => setAct(false));
  }

  // Telemetry & FPS tracker
  let fpsAccum = 0, fpsFrames = 0, lastFps = 60, lastFrameMs = 16.7;
  const desiredCam = new THREE.Vector3();
  const lookAtPt = new THREE.Vector3();
  const fwd = new THREE.Vector3();

  function update(dtRaw = 0.016) {
    const dt = Math.min(Math.max(dtRaw, 0.001), 0.05);
    simTime += dt;

    fpsAccum += dtRaw;
    fpsFrames++;
    if (fpsAccum >= 0.4) {
      lastFps = Math.round(fpsFrames / fpsAccum);
      lastFrameMs = +(fpsAccum * 1000 / fpsFrames).toFixed(2);
      fpsAccum = 0;
      fpsFrames = 0;
    }

    // Proximity load / unload hysteresis check
    const refPos = mode === 'ground' ? cam.position : hero.root.position;
    const horizDist = Math.hypot(refPos.x - center.x, refPos.z - center.z);
    if (!loaded && horizDist <= loadDist && refPos.y >= loadMinY) {
      loaded = true;
      skyGroup.visible = true;
    } else if (loaded && (horizDist >= unloadDist || refPos.y < unloadMinY)) {
      loaded = false;
      skyGroup.visible = false;
    }

    // Animate volumetric clouds & golden ring tower
    cloudMat.uniforms.uTime.value = simTime;
    goldenTower.ringOuter.rotation.z = simTime * 0.08;
    goldenTower.ringMid.rotation.y = -simTime * 0.14;
    goldenTower.core.rotation.y = simTime * 0.55;

    const hp = hero.root.position;

    if (mode === 'takeoff') {
      const targetY = Math.max(mainBaseY + 180, cruiseAlt - 40);
      hp.y = THREE.MathUtils.lerp(hp.y, targetY, 1 - Math.exp(-dt * 1.8));
      hp.x += Math.sin(yaw) * 42 * dt;
      hp.z += Math.cos(yaw) * 42 * dt;
      pitch = THREE.MathUtils.lerp(pitch, 0.28, 1 - Math.exp(-dt * 4));
      roll = THREE.MathUtils.lerp(roll, 0, 1 - Math.exp(-dt * 4));
      speed = 65;
      if (Math.abs(hp.y - targetY) < 8) {
        mode = 'flight';
        updateHud();
      }
    } else if (mode === 'flight') {
      if (autopilot) {
        orbitAngle += dt * 0.09;
        const rx = 740 + Math.sin(simTime * 0.19) * 140;
        const rz = 580 + Math.cos(simTime * 0.15) * 110;
        const tx = center.x + Math.cos(orbitAngle) * rx;
        const tz = center.z + Math.sin(orbitAngle) * rz;
        const ty = cruiseAlt + Math.sin(simTime * 0.35) * 42;
        const dx = tx - hp.x, dy = ty - hp.y, dz = tz - hp.z;
        hp.x += dx * (1 - Math.exp(-dt * 1.4));
        hp.y += dy * (1 - Math.exp(-dt * 1.4));
        hp.z += dz * (1 - Math.exp(-dt * 1.4));
        yaw = Math.atan2(dx, dz);
        pitch = Math.max(-0.25, Math.min(0.25, dy * 0.008));
        roll = THREE.MathUtils.lerp(roll, -0.22, 1 - Math.exp(-dt * 3));
        speed = 78;
      } else {
        const steer = (keys.KeyA || keys.ArrowLeft ? 1 : 0) - (keys.KeyD || keys.ArrowRight ? 1 : 0) - touchInput.x;
        const throttle = (keys.KeyW || keys.ArrowUp ? 1 : 0) - (keys.KeyS || keys.ArrowDown ? 1 : 0) + touchInput.y;
        const climb = (keys.KeyQ || keys.Space ? 1 : 0) - (keys.KeyE ? 1 : 0) + touchInput.climb;
        const boost = !!(keys.ShiftLeft || keys.ShiftRight || touchInput.boost);
        yaw += steer * 1.45 * dt;
        const targetSpd = (boost ? 145 : 85) * (0.45 + 0.55 * Math.max(0, throttle + 0.45));
        speed = THREE.MathUtils.lerp(speed, targetSpd, 1 - Math.exp(-dt * 3.2));
        hp.x += Math.sin(yaw) * speed * dt;
        hp.z += Math.cos(yaw) * speed * dt;
        hp.y += climb * (boost ? 92 : 58) * dt;
        // Clamp protagonist inside sky zone horizontal bounds & above ground
        hp.x = Math.max(minX + 80, Math.min(maxX - 80, hp.x));
        hp.z = Math.max(minZ + 80, Math.min(maxZ - 80, hp.z));
        hp.y = Math.max(6, Math.min(maxY - 60, hp.y));
        pitch = THREE.MathUtils.lerp(pitch, climb * 0.24, 1 - Math.exp(-dt * 5));
        roll = THREE.MathUtils.lerp(roll, steer * 0.36, 1 - Math.exp(-dt * 5));
      }
    } else if (mode === 'landing') {
      hp.lerp(heroSpawnGround, 1 - Math.exp(-dt * 2.2));
      pitch = THREE.MathUtils.lerp(pitch, -0.12, 1 - Math.exp(-dt * 4));
      roll = THREE.MathUtils.lerp(roll, 0, 1 - Math.exp(-dt * 4));
      speed = 24;
      if (hp.distanceTo(heroSpawnGround) < 4) {
        hp.copy(heroSpawnGround);
        mode = 'ground';
        pitch = 0;
        roll = 0;
        speed = 0;
        cam.position.copy(savedView.pos);
        if (ctl) {
          ctl.target.copy(savedView.target);
          ctl.enabled = true;
          ctl.update();
        }
        updateHud();
      }
    } else {
      // Ground city idle hover at spawn square
      hp.y = heroSpawnGround.y + Math.sin(simTime * 2.1) * 0.45;
      speed = 0;
    }

    hero.root.rotation.order = 'YXZ';
    hero.root.rotation.set(pitch, yaw, roll);
    hero.animate(simTime, Math.min(1, speed / 120), mode !== 'ground');

    // Smooth third-person chase camera while flying / taking off / landing
    if (mode !== 'ground') {
      fwd.set(Math.sin(yaw), 0, Math.cos(yaw));
      const camDist = mobile ? 36 : 32;
      const camLift = mobile ? 14 : 12;
      desiredCam.set(
        hp.x - fwd.x * camDist,
        Math.max(8, hp.y + camLift),
        hp.z - fwd.z * camDist
      );
      cam.position.lerp(desiredCam, 1 - Math.exp(-dt * 4.8));
      lookAtPt.set(hp.x + fwd.x * 46, hp.y + 4, hp.z + fwd.z * 46);
      cam.lookAt(lookAtPt);
    }

    if (Math.floor(simTime * 5) !== Math.floor((simTime - dt) * 5)) {
      updateHud();
    }
  }

  function dispose() {
    window.removeEventListener('keydown', onKeyDown);
    window.removeEventListener('keyup', onKeyUp);
    hud.remove();
    badge.remove();
    keyHint.remove();
    touchPad.remove();
    scene.remove(skyGroup);
    scene.remove(hero.root);
    scene.fog = savedView.fog;
    cam.far = savedView.far;
    cam.updateProjectionMatrix();
    for (const d of disposables) d?.dispose?.();
  }

  updateHud();

  const api = {
    zone,
    skyGroup,
    hero: hero.root,
    startTakeoff,
    startLanding,
    snapToFlight(x, y, z, yawVal = 0.4, auto = false) {
      mode = 'flight';
      autopilot = !!auto;
      if (ctl) ctl.enabled = false;
      hero.root.position.set(x, y, z);
      yaw = yawVal;
      pitch = 0.04;
      roll = -0.1;
      speed = 72;
      const fx = Math.sin(yaw), fz = Math.cos(yaw);
      const cd = mobile ? 36 : 32, cl = mobile ? 14 : 12;
      cam.position.set(x - fx * cd, Math.max(8, y + cl), z - fz * cd);
      cam.lookAt(x + fx * 60, y - 4, z + fz * 60);
      updateHud();
    },
    setCruise,
    cyclePreset,
    update,
    dispose,
    get mode() { return mode; },
    get autopilot() { return autopilot; },
    get loaded() { return loaded; },
    get preset() { return presetList[presetIndex]; },
    get telemetry() {
      return {
        zoneKey: zone?.zone_key || 'sky_changfeng_cloudsea',
        boundsMeters: { minX, maxX, minY, maxY, minZ, maxZ },
        centerMeters: { x: center.x, y: center.y, z: center.z },
        mainMountainBaseY: mainBaseY,
        cloudSlabY: [cloudBaseY, cloudTopY],
        cloudRenderer: 'webgl2_3d_volumetric',
        goldenTowerPos: { x: towerPos.x, y: towerPos.y, z: towerPos.z },
        protagonistPos: {
          x: +hero.root.position.x.toFixed(1),
          y: +hero.root.position.y.toFixed(1),
          z: +hero.root.position.z.toFixed(1)
        },
        mode,
        autopilot,
        loaded,
        preset: presetList[presetIndex],
        fps: lastFps,
        frameTimeMs: lastFrameMs
      };
    }
  };

  window.__skyZone = api;
  return api;
}
