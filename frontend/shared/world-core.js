/**
 * Shared canonical world, API, TerrainV1, resource pooling, instanced GLB placement,
 * road/viaduct physics deck, and Script-Zone manager for xyzt-fds-game-backend frontends.
 */

export const DEFAULT_API_BASE = 'https://api.game.jpedu.asia';

export const DEFAULT_SKY_ZONE = {
  id: 1,
  map_id: 0,
  zone_key: 'sky_changfeng_cloudsea',
  zone_type: 'sky',
  title: '长风·云海天空区',
  altitude_layer: 1,
  min_x_mm: -2360000, max_x_mm: 2440000,
  min_y_mm: 80000, max_y_mm: 1280000,
  min_z_mm: -2408000, max_z_mm: 2392000,
  center_x_mm: 40000, center_y_mm: 320000, center_z_mm: -8000,
  script_id: 'changfeng-sky-world',
  script_ver: '2.0.0',
  entry_url: '/sky/changfeng-sky.js',
  css_url: '/sky/changfeng-sky.css',
  entry_export: 'mountSkyZone',
  load_dist_mm: 3200000,
  unload_dist_mm: 3800000,
  load_min_y_mm: 0,
  unload_min_y_mm: -1000000,
  priority: 100,
  params: {
    main_mountain_base_y_mm: 80000,
    sky_y_offset_mm: 420000,
    cloud_base_y_mm: 110000,
    cloud_top_y_mm: 420000,
    cloud_renderer: 'webgl2_3d_volumetric_and_webgpu_1to1',
    golden_tower_offset_mm: [1120000, 340000, -720000],
    cruise_alt_mm: 360000,
    hero_spawn_ground_mm: [40000, 0, 120000],
    hero_presets: ['changfeng_white', 'qingya_jade', 'xuantie_dark'],
  },
};

export function resolveApiBase() {
  try {
    const u = new URLSearchParams(location.search).get('api');
    if (u) return u.replace(/\/+$/, '');
  } catch {}
  if (location.protocol === 'file:') return DEFAULT_API_BASE;
  const host = location.hostname || '';
  if (host === 'localhost' || host === '127.0.0.1' || host.endsWith('.jpedu.asia')) {
    return host === 'game.jpedu.asia' ? DEFAULT_API_BASE : location.origin;
  }
  return DEFAULT_API_BASE;
}

export class TempPool {
  constructor(THREE) {
    this.v0 = new THREE.Vector3();
    this.v1 = new THREE.Vector3();
    this.v2 = new THREE.Vector3();
    this.v3 = new THREE.Vector3();
    this.q0 = new THREE.Quaternion();
    this.q1 = new THREE.Quaternion();
    this.e0 = new THREE.Euler();
    this.m0 = new THREE.Matrix4();
    this.m1 = new THREE.Matrix4();
    this.m2 = new THREE.Matrix4();
    this.c0 = new THREE.Color();
    this.c1 = new THREE.Color();
    this.b0 = new THREE.Box3();
  }
}

export class SharedResourcePool {
  constructor() {
    this.geometries = new Set();
    this.materials = new Set();
    this.textures = new Set();
    this.objects = new Set();
    this._geoMap = new Map();
    this._matMap = new Map();
    this._texMap = new Map();
    this._clipMap = new Map();
    this._hits = { geo: 0, mat: 0, tex: 0, clip: 0 };
    this._misses = { geo: 0, mat: 0, tex: 0, clip: 0 };
  }
  getGeometry(key, factory) {
    if (this._geoMap.has(key)) { this._hits.geo++; return this._geoMap.get(key); }
    this._misses.geo++;
    const g = factory();
    if (g) { this._geoMap.set(key, g); this.geometries.add(g); }
    return g;
  }
  getMaterial(key, factory) {
    if (this._matMap.has(key)) { this._hits.mat++; return this._matMap.get(key); }
    this._misses.mat++;
    const m = factory();
    if (m) { this._matMap.set(key, m); this.trackMaterial(m); }
    return m;
  }
  getTexture(key, factory) {
    if (this._texMap.has(key)) { this._hits.tex++; return this._texMap.get(key); }
    this._misses.tex++;
    const t = factory();
    if (t) { this._texMap.set(key, t); this.textures.add(t); }
    return t;
  }
  getClip(key, factory) {
    if (this._clipMap.has(key)) { this._hits.clip++; return this._clipMap.get(key); }
    this._misses.clip++;
    const c = factory();
    if (c) this._clipMap.set(key, c);
    return c;
  }
  stats() {
    const totalHits = this._hits.geo + this._hits.mat + this._hits.tex + this._hits.clip;
    const totalMisses = this._misses.geo + this._misses.mat + this._misses.tex + this._misses.clip;
    const total = totalHits + totalMisses;
    return {
      uniqueGeometries: this._geoMap.size,
      uniqueMaterials: this._matMap.size,
      uniqueTextures: this._texMap.size,
      uniqueClips: this._clipMap.size,
      hits: { ...this._hits },
      misses: { ...this._misses },
      totalHits,
      totalMisses,
      reuseRatePct: total > 0 ? +(100 * totalHits / total).toFixed(1) : 0
    };
  }
  trackGeometry(g) { if (g) this.geometries.add(g); return g; }
  trackMaterial(m) {
    if (!m) return m;
    if (Array.isArray(m)) m.forEach((x) => this.materials.add(x));
    else this.materials.add(m);
    return m;
  }
  trackTexture(t) { if (t) this.textures.add(t); return t; }
  trackObject(o) {
    if (!o) return o;
    this.objects.add(o);
    o.traverse?.((c) => {
      if (c.geometry) this.geometries.add(c.geometry);
      if (c.material) this.trackMaterial(c.material);
    });
    return o;
  }
  disposeAll() {
    for (const o of this.objects) o.parent?.remove(o);
    for (const g of this.geometries) { try { g.dispose(); } catch {} }
    for (const m of this.materials) {
      try {
        for (const k of ['map', 'emissiveMap', 'roughnessMap', 'metalnessMap', 'normalMap', 'alphaMap']) {
          m[k]?.dispose?.();
        }
        m.dispose?.();
      } catch {}
    }
    for (const t of this.textures) { try { t.dispose(); } catch {} }
    this.objects.clear();
    this.geometries.clear();
    this.materials.clear();
    this.textures.clear();
    this._geoMap.clear();
    this._matMap.clear();
    this._texMap.clear();
    this._clipMap.clear();
  }
}

export class ApiClient {
  constructor(apiBase = resolveApiBase(), { prefix = 'map', onStatus } = {}) {
    this.apiBase = apiBase.replace(/\/+$/, '');
    this.prefix = prefix;
    this.onStatus = onStatus;
    try {
      this.deviceId = localStorage.getItem(`${prefix}DeviceId`);
      if (!this.deviceId) {
        this.deviceId = `${prefix}-${Math.random().toString(36).slice(2)}${Date.now().toString(36)}`;
        localStorage.setItem(`${prefix}DeviceId`, this.deviceId);
      }
      this.token = localStorage.getItem(`${prefix}Token`);
    } catch {
      this.deviceId = `${prefix}-mem-${Date.now()}`;
      this.token = null;
    }
  }

  async fetchRaw(path, opt = {}, tries = Infinity) {
    const url = path.startsWith('http') ? path : `${this.apiBase}${path}`;
    for (let n = 1; ; n++) {
      let r;
      try {
        r = await fetch(url, { ...opt, signal: AbortSignal.timeout(20000) });
      } catch (e) {
        if (n >= tries) throw e;
        this.onStatus?.(`网络重试中（第${n}次）…`);
        await new Promise((res) => setTimeout(res, 2500));
        continue;
      }
      if (r.status === 429) {
        if (n >= tries) return r;
        this.onStatus?.('后端限流，等待重试…');
        await new Promise((res) => setTimeout(res, 2500));
        continue;
      }
      return r;
    }
  }

  async login() {
    for (let n = 1; ; n++) {
      try {
        const r = await fetch(`${this.apiBase}/api/guest`, {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ device_id: this.deviceId }),
          signal: AbortSignal.timeout(20000),
        });
        if (r.ok) {
          const d = await r.json();
          this.token = d.token;
          try { localStorage.setItem(`${this.prefix}Token`, this.token); } catch {}
          return this.token;
        }
      } catch {}
      this.onStatus?.(`连接后端重试中（第${n}次）…`);
      await new Promise((res) => setTimeout(res, 2500));
    }
  }

  async ensureToken() {
    if (!this.token) await this.login();
    return this.token;
  }

  async fetchAuth(path, tries = Infinity) {
    await this.ensureToken();
    const hdr = () => ({ headers: { Authorization: `Bearer ${this.token}` } });
    let r = await this.fetchRaw(path, hdr(), tries);
    if (r.status === 401) {
      await this.login();
      r = await this.fetchRaw(path, hdr(), tries);
    }
    return r;
  }

  async pool(items, n, fn) {
    let i = 0;
    const workers = Array.from({ length: Math.min(n, items.length) }, async () => {
      while (i < items.length) await fn(items[i++]);
    });
    await Promise.all(workers);
  }
}

/**
 * Exact JS mirror of server/src/core/TerrainV1.h (Hermite S(t) = 3t^2 - 2t^3)
 */
export const TerrainV1 = {
  MIN_WATER_DEPTH_MM: 2000,
  SWIM_THRESHOLD_MM: 900,
  DIVE_THRESHOLD_MM: 2000,
  WATER_TYPES: new Set(['river', 'sea', 'harbor', 'harbour', 'pool', 'lake']),

  isWaterZone(z) {
    const t = String(z?.zone_type || z?.kind || z?.type || '').toLowerCase();
    return this.WATER_TYPES.has(t);
  },

  evalZoneMm(z, xMm, zMm) {
    const d = Math.min(
      Math.min(xMm - z.min_x_mm, z.max_x_mm - xMm),
      Math.min(zMm - z.min_z_mm, z.max_z_mm - zMm)
    );
    const baseY = Number(z.base_y_mm ?? 0);
    const peakY = Number(z.peak_y_mm ?? baseY);
    if (d <= 0) return baseY;
    const b = Number(z.blend_mm ?? 0);
    if (b <= 0 || d >= b) return peakY;
    const t = d / b;
    const smooth = (3 - 2 * t) * t * t;
    return baseY + (peakY - baseY) * smooth;
  },

  pickZone(zones, xMm, zMm, waterOnly = false) {
    let best = null;
    for (const z of zones) {
      if (waterOnly) {
        if (!this.isWaterZone(z)) continue;
        const surf = Number(z.water_surface_mm ?? 0);
        const bed = Number(z.water_bed_mm ?? 0);
        if (surf - bed < this.MIN_WATER_DEPTH_MM) continue;
      }
      if (xMm < z.min_x_mm || xMm > z.max_x_mm || zMm < z.min_z_mm || zMm > z.max_z_mm) continue;
      const pz = Number(z.priority ?? 0);
      const pb = best ? Number(best.priority ?? 0) : -Infinity;
      if (!best || pz > pb || (pz === pb && (z.id ?? 0) < (best.id ?? 0))) best = z;
    }
    return best;
  },

  terrainHeightM(zones, xM, zM) {
    if (!zones?.length) return 0;
    const best = this.pickZone(zones, xM * 1000, zM * 1000, false);
    if (!best) return 0;
    return this.evalZoneMm(best, xM * 1000, zM * 1000) / 1000;
  },

  evaluateWaterState(zones, xM, yM, zM) {
    if (!zones?.length) return { state: 'dry', inWater: false, surfaceM: 0, bedM: 0, submergeM: 0, clampedYM: yM };
    const b = this.pickZone(zones, xM * 1000, zM * 1000, true);
    if (!b) return { state: 'dry', inWater: false, surfaceM: 0, bedM: 0, submergeM: 0, clampedYM: yM };
    const surfMm = Number(b.water_surface_mm ?? 0);
    const bedMm = Number(b.water_bed_mm ?? 0);
    const yMm = Math.max(yM * 1000, bedMm);
    if (yMm >= surfMm) {
      return { state: 'dry', inWater: true, surfaceM: surfMm / 1000, bedM: bedMm / 1000, submergeM: 0, clampedYM: yMm / 1000 };
    }
    const subMm = surfMm - yMm;
    const state = subMm >= this.DIVE_THRESHOLD_MM ? 'diving' : subMm >= this.SWIM_THRESHOLD_MM ? 'swimming' : 'wading';
    return { state, inWater: true, surfaceM: surfMm / 1000, bedM: bedMm / 1000, submergeM: subMm / 1000, clampedYM: yMm / 1000 };
  },
};

export const isCoreBuilding = (b) =>
  b.anchor_x_mm >= -176000 && b.anchor_x_mm <= 176000 && b.anchor_z_mm >= -95500 && b.anchor_z_mm <= 136000;

export function buildingDims(b) {
  const a = b.aabb;
  return {
    w: Math.max((a.max_x - a.min_x) / 1000, 1),
    h: Math.max((a.max_y - a.min_y) / 1000, 1),
    d: Math.max((a.max_z - a.min_z) / 1000, 1),
  };
}

export const buildingYawRad = (b) => -(b.yaw_mdeg || 0) * Math.PI / 180000;
export const buildingBaseYM = (b) => (b.anchor_y_mm || 0) / 1000;

export function buildingFootprint(b, w, d) {
  const y = buildingYawRad(b);
  const c = Math.abs(Math.cos(y));
  const sn = Math.abs(Math.sin(y));
  const det = c * c - sn * sn;
  if (Math.abs(det) > 0.2) {
    const tw = (c * w - sn * d) / det;
    const td = (c * d - sn * w) / det;
    if (tw >= 1 && td >= 1) return [tw, td];
  }
  return [w, d];
}

export class CanonicalBackendMap {
  constructor({ THREE, scene, renderer, apiClient, mergeGeometries, GLTFLoader, MeshoptDecoder, castShadows = false, receiveShadows = false, onProgress, onLegend }) {
    this.THREE = THREE;
    this.scene = scene;
    this.renderer = renderer;
    this.api = apiClient;
    this.mergeGeometries = mergeGeometries;
    this.GLTFLoader = GLTFLoader;
    this.MeshoptDecoder = MeshoptDecoder;
    this.castShadows = castShadows;
    this.receiveShadows = receiveShadows;
    this.onProgress = onProgress;
    this.onLegend = onLegend;

    this.pool = new SharedResourcePool();
    this.tmp = new TempPool(THREE);
    this.rootGroup = new THREE.Group();
    this.rootGroup.name = 'CanonicalBackendWorld';
    this.scene.add(this.rootGroup);

    this.buildings = new Map();
    this.roads = [];
    this.terrainZones = [];
    this.arcs = [];
    this.colliders = [];
    this.pickables = [];
    this.procHousePickBoxes = [];
    this.placeholders = new Map();
    this.parsedTemplates = new Map();
    this.assets = [];
    this.stats = {
      buildings: 0, roads: 0, terrain: 0, elevated: 0, piers: 0, pierColumns: 0,
      modelsOk: 0, modelsTotal: 0, coreBuildings: 0, coreDone: 0,
      coreSec: 0, totalSec: 0, cacheHits: 0, arcs: 0, instancedBatches: 0,
    };

    this._procGroups = new Map();
    this._driveGraph = null;
  }

  _pushGeo(key, color, geo, x, y, z, ry = 0, pitch = 0) {
    geo = geo.index ? geo.toNonIndexed() : geo;
    if (!geo.attributes.normal) geo.computeVertexNormals();
    if (!geo.attributes.uv) geo.setAttribute('uv', new this.THREE.Float32BufferAttribute(new Float32Array(geo.attributes.position.count * 2), 2));
    if (pitch) geo.rotateZ(pitch);
    if (ry) geo.rotateY(ry);
    geo.translate(x, y, z);
    let grp = this._procGroups.get(key);
    if (!grp) {
      grp = { color, geos: [] };
      this._procGroups.set(key, grp);
    }
    grp.geos.push(geo);
  }

  _prismGeo(w, h, d) {
    const THREE = this.THREE;
    const alongX = w >= d;
    const a = (alongX ? w : d) / 2 + 0.3;
    const b = (alongX ? d : w) / 2 + 0.3;
    const v = [[-a, 0, -b], [a, 0, -b], [a, 0, b], [-a, 0, b], [-a, h, 0], [a, h, 0]];
    const faces = [[0, 4, 5, 1], [3, 2, 5, 4], [0, 3, 4], [1, 5, 2], [0, 1, 2, 3]];
    const pos = [];
    for (const q of faces) {
      const idx = q.length === 4 ? [q[0], q[1], q[2], q[0], q[2], q[3]] : q;
      for (const i of idx) pos.push(...v[i]);
    }
    const g = new THREE.BufferGeometry();
    g.setAttribute('position', new THREE.Float32BufferAttribute(pos, 3));
    g.setAttribute('uv', new THREE.Float32BufferAttribute(new Float32Array((pos.length / 3) * 2), 2));
    g.computeVertexNormals();
    if (!alongX) g.rotateY(Math.PI / 2);
    return g;
  }

  _addProceduralHouse(b) {
    const THREE = this.THREE;
    const WALL = [0xf7ead2, 0xf3e2c7, 0xfaf3e3, 0xeed9b8, 0xf5e6cc, 0xe8dcc8];
    const ROOF = [0x6e4a3f, 0x4e5a68, 0x7a4438, 0x59636e];
    const { w, h, d } = buildingDims(b);
    const x = b.anchor_x_mm / 1000;
    const z = b.anchor_z_mm / 1000;
    const snap = new Map([...this._procGroups].map(([k, g]) => [k, g.geos.length]));
    const wi = b.id % WALL.length;
    const ri = b.id % ROOF.length;
    const bw = Math.max(w * 0.6, 4);
    const bd = Math.max(d * 0.55, 4);
    const wallH = Math.max(6.2, Math.min(h * 0.66, 10));
    const roofH = Math.max(2.3, wallH * 0.42);
    const hx = x - w * 0.08;
    const hz = z - d * 0.14;

    this._pushGeo('lawn', 0x86b06a, new THREE.BoxGeometry(w, 0.12, d), x, 0.10, z);
    this._pushGeo('drive', 0x9aa0a6, new THREE.BoxGeometry(Math.max(w * 0.2, 2.4), 0.16, d * 0.52), x + w * 0.34, 0.20, z + d * 0.24);
    this._pushGeo('path', 0xd8cfbc, new THREE.BoxGeometry(1.4, 0.16, d * 0.3), hx, 0.21, z + d * 0.34);
    this._pushGeo('wall' + wi, WALL[wi], new THREE.BoxGeometry(bw, wallH, bd), hx, wallH / 2, hz);
    this._pushGeo('trim', 0xffffff, new THREE.BoxGeometry(bw + 0.24, 0.32, bd + 0.24), hx, wallH * 0.52, hz);
    this._pushGeo('roof' + ri, ROOF[ri], this._prismGeo(bw + 0.7, roofH, bd + 0.7), hx, wallH, hz);
    this._pushGeo('chimney', 0x9a6a58, new THREE.BoxGeometry(0.7, 1.6, 0.7), hx + bw * 0.28, wallH + roofH * 0.72, hz);
    this._pushGeo('roof' + ri, ROOF[ri], this._prismGeo(3.2, 0.9, 1.8), hx, 3.1, hz + bd / 2 + 0.8);
    for (const s of [-1, 1]) {
      this._pushGeo('trim', 0xffffff, new THREE.CylinderGeometry(0.09, 0.09, 3.1, 6), hx + s * 1.35, 1.55, hz + bd / 2 + 1.45);
    }
    this._pushGeo('door', 0x5a4030, new THREE.BoxGeometry(1.2, 2.3, 0.18), hx, 1.15, hz + bd / 2 + 0.08);
    const cols = Math.max(2, Math.min(4, Math.round(bw / 3.4)));
    for (let f = 0; f < 2; f++) {
      for (let c = 0; c < cols; c++) {
        const wx = hx - bw / 2 + (c + 0.5) * (bw / cols);
        if (f === 0 && Math.abs(wx - hx) < 1.1) continue;
        if (b.template_id === 1011 && f === 0) continue;
        this._pushGeo('win', 0x2e4256, new THREE.BoxGeometry(1.15, 1.35, 0.16), wx, 1.9 + f * 3.1, hz + bd / 2 + 0.07);
        this._pushGeo('win', 0x2e4256, new THREE.BoxGeometry(1.15, 1.35, 0.16), wx, 1.9 + f * 3.1, hz - bd / 2 - 0.07);
      }
    }
    this._pushGeo('hedge', 0x4e7d46, new THREE.BoxGeometry(0.5, 0.85, d * 0.9), x - w / 2 + 0.3, 0.42, z);
    this._pushGeo('hedge', 0x4e7d46, new THREE.BoxGeometry(0.5, 0.85, d * 0.9), x + w / 2 - 0.3, 0.42, z);
    this._pushGeo('hedge', 0x4e7d46, new THREE.BoxGeometry(w * 0.52, 0.85, 0.5), x - w * 0.22, 0.43, z + d / 2 - 0.3);

    const trees = b.id % 3 === 0 ? 2 : 1;
    for (let t = 0; t < trees; t++) {
      const tx = x - w * 0.36 + t * w * 0.68;
      const tz = z + d * (0.3 - 0.16 * t);
      const th = 2.6 + ((b.id + t) % 3) * 0.5;
      this._pushGeo('trunk', 0x6b4a34, new THREE.CylinderGeometry(0.14, 0.2, th, 6), tx, th / 2, tz);
      this._pushGeo('leaf', 0x5d9153, new THREE.SphereGeometry(1.5 + ((b.id + t) % 2) * 0.4, 7, 5), tx, th + 1.2, tz);
    }
    if (b.template_id === 1011) {
      this._pushGeo('win', 0x2e4256, new THREE.BoxGeometry(bw * 0.86, 2.4, 0.16), hx, 1.3, hz + bd / 2 + 0.07);
      this._pushGeo('awn' + (b.id % 3), [0xb85450, 0x4a7a8c, 0x6a8c5a][b.id % 3], new THREE.BoxGeometry(bw * 0.92, 0.12, 1.6), hx, 2.75, hz + bd / 2 + 0.8);
      for (let i = 0; i < 3; i++) {
        this._pushGeo('trim', 0xffffff, new THREE.BoxGeometry(0.14, 0.18, d * 0.3), x + w * 0.24 + i * Math.max(w * 0.1, 1.6), 0.30, z + d * 0.32);
      }
    }

    const yaw = buildingYawRad(b);
    const baseY = buildingBaseYM(b);
    if (yaw || baseY) {
      for (const [key, g] of this._procGroups) {
        const start = snap.get(key) || 0;
        for (let i = start; i < g.geos.length; i++) {
          const geo = g.geos[i];
          geo.translate(-x, baseY, -z);
          if (yaw) geo.rotateY(yaw);
          geo.translate(x, 0, z);
        }
      }
    }
    this.procHousePickBoxes.push({
      b,
      minX: b.aabb.min_x / 1000, maxX: b.aabb.max_x / 1000,
      minY: baseY, maxY: baseY + Math.max(h, wallH + roofH),
      minZ: b.aabb.min_z / 1000, maxZ: b.aabb.max_z / 1000,
    });
  }

  _flushMergedGroups() {
    const THREE = this.THREE;
    for (const { color, geos } of this._procGroups.values()) {
      if (!geos.length) continue;
      const merged = this.mergeGeometries(geos, false);
      for (const g of geos) g.dispose();
      if (!merged) continue;
      const mat = new THREE.MeshStandardMaterial({ color });
      const mesh = new THREE.Mesh(merged, mat);
      mesh.castShadow = this.castShadows;
      mesh.receiveShadow = this.receiveShadows;
      this.pool.trackObject(mesh);
      this.rootGroup.add(mesh);
    }
    this._procGroups.clear();
  }

  _addPlaceholder(b) {
    if (b.template_id === 1051 || b.template_id === 1011) {
      this._addProceduralHouse(b);
      return;
    }
    const THREE = this.THREE;
    const { w, h, d } = buildingDims(b);
    const [tw, td] = buildingFootprint(b, w, d);
    const geo = new THREE.BoxGeometry(tw, h, td);
    const mat = new THREE.MeshStandardMaterial({
      color: b.template_id < 1000 ? 0xff5a5a : 0xb8c7e0,
      transparent: true,
      opacity: 0.85,
      depthWrite: false,
    });
    const m = new THREE.Mesh(geo, mat);
    m.position.set(b.anchor_x_mm / 1000, buildingBaseYM(b) + h / 2, b.anchor_z_mm / 1000);
    m.rotation.y = buildingYawRad(b);
    m.userData.b = b;
    this.rootGroup.add(m);
    this.pickables.push(m);
    this.placeholders.set(b.id, m);
  }

  _buildInstancedTemplate(templateId, list) {
    const P = this.parsedTemplates.get(templateId);
    if (!P || !list.length) return;
    const THREE = this.THREE;
    const { m0, m1, m2, v0, v1, q0, e0 } = this.tmp;

    // Remove temporary placeholders cleanly (with dispose!)
    for (const b of list) {
      const ph = this.placeholders.get(b.id);
      if (ph) {
        this.rootGroup.remove(ph);
        this.placeholders.delete(b.id);
        const pi = this.pickables.indexOf(ph);
        if (pi >= 0) this.pickables.splice(pi, 1);
        ph.geometry?.dispose?.();
        ph.material?.dispose?.();
      }
    }

    for (const sub of P.submeshes) {
      const inst = new THREE.InstancedMesh(sub.geometry, sub.material, list.length);
      inst.castShadow = this.castShadows;
      inst.receiveShadow = this.receiveShadows;
      inst.userData.instances = list;

      for (let i = 0; i < list.length; i++) {
        const b = list[i];
        const { w, h, d } = buildingDims(b);
        const [tw, td] = buildingFootprint(b, w, d);
        const yaw = buildingYawRad(b);
        let k = Math.min(tw / Math.max(P.size.x, 0.01), td / Math.max(P.size.z, 0.01));
        if (b.template_id >= 2000) k = Math.min(k, h / Math.max(P.size.y, 0.01));
        const cy = Math.cos(yaw);
        const sy = Math.sin(yaw);
        v0.set(
          b.anchor_x_mm / 1000 - (P.ctr.x * k * cy + P.ctr.z * k * sy),
          buildingBaseYM(b) - P.box.min.y * k,
          b.anchor_z_mm / 1000 - (-P.ctr.x * k * sy + P.ctr.z * k * cy)
        );
        e0.set(0, yaw, 0);
        q0.setFromEuler(e0);
        v1.set(k, k, k);
        m0.compose(v0, q0, v1);
        m2.multiplyMatrices(m0, sub.localMatrix);
        inst.setMatrixAt(i, m2);
      }
      inst.instanceMatrix.needsUpdate = true;
      inst.computeBoundingBox();
      inst.computeBoundingSphere();
      this.pool.trackGeometry(sub.geometry);
      this.pool.trackMaterial(sub.material);
      this.pool.objects.add(inst);
      this.rootGroup.add(inst);
      this.pickables.push(inst);
      this.stats.instancedBatches++;
    }
  }

  _buildStaticRoadsAndProps(roads) {
    const THREE = this.THREE;
    const box = (key, color, w, h, d, x, y, z) => this._pushGeo(key, color, new THREE.BoxGeometry(w, h, d), x, y, z);

    box('earth', 0xb8bcb9, 1040, 0.1, 740, 0, -0.22, 0);

    const _roadRes = buildCanonicalRoadNetwork({ THREE, roads, pushGeo: (key, color, geo, x, y, z, ry = 0, pitch = 0) => this._pushGeo(key, color, geo, x, y, z, ry, pitch), stats: this.stats });
    this.arcs = _roadRes.arcs;

    // Water surfaces + plazas + stadium + harbor + street foliage/lamps (canonical coordinates)
    box('water', 0x5f97b8, 22, 0.08, 740, 144, -0.04, 0);
    box('sea', 0x3f7fae, 300, 0.08, 340, 326, -0.08, -84);
    box('pooldeck', 0xd8d2c4, 30, 0.3, 17, -196, 0.15, -84);
    box('water', 0x4fb3d9, 26, 0.34, 13, -196, 0.32, -84);
    box('water', 0x5f97b8, 26, 0.08, 20, -92, -0.02, 94);
    box('asphalt', 0x4a4e52, 34, 0.1, 20, -84, 0.06, -57);
    for (let i = 0; i < 8; i++) box('dash', 0xf4f1e6, 0.14, 0.12, 8, -98 + i * 4, 0.18, -57);
    box('plaza', 0xc9b48a, 38, 0.1, 18, -46, 0.08, -57);
    box('grass', 0x7fae5f, 46, 0.1, 24, 43, 0.08, -58);

    // Stadium
    const cx = -152, cz = -84;
    const pitch = new THREE.CylinderGeometry(16.5, 16.5, 0.16, 32);
    pitch.scale(1, 1, 0.72);
    this._pushGeo('pitch', 0x2e9e4f, pitch, cx, 0.16, cz);
    box('dash', 0xffffff, 26, 0.2, 0.25, cx, 0.34, cz);
    box('dash', 0xffffff, 0.25, 0.2, 20, cx, 0.34, cz);
    for (const [rad, hh, yy, col] of [[20.5, 4.5, 2.25, 0xb8b2a4], [19.6, 5.5, 6.2, 0x8a94a4], [18.2, 5, 10.6, 0x6a7686], [17.4, 1, 13.4, 0x39434f]]) {
      const ring = new THREE.CylinderGeometry(rad, rad, hh, 32, 1, true);
      ring.scale(1, 1, 0.72);
      this._pushGeo('stand' + col, col, ring, cx, yy, cz);
    }
    const board = new THREE.CylinderGeometry(16.9, 16.9, 1.1, 32, 1, true);
    board.scale(1, 1, 0.72);
    this._pushGeo('adboard', 0x123a7a, board, cx, 0.65, cz);
    for (const sx of [-1, 1]) {
      for (const sz of [-1, 1]) {
        this._pushGeo('pole', 0x9aa2ac, new THREE.CylinderGeometry(0.28, 0.45, 17, 6), cx + sx * 21, 8.5, cz + sz * 15.5);
        box('lamphead', 0xfffbe6, 3.6, 2, 0.5, cx + sx * 21, 17.6, cz + sz * 15.5);
      }
    }
    box('screen', 0x141c26, 1, 5.5, 11, cx + 16.5, 13.5, cz);
    box('gate', 0x39434f, 1, 6, 1, cx - 20.8, 3, cz - 4);
    box('gate', 0x39434f, 1, 6, 1, cx - 20.8, 3, cz + 4);
    box('gateTop', 0x1d9e57, 1, 1.2, 9, cx - 20.8, 6.4, cz);
    for (const sx of [-1, 1]) box('goal', 0xffffff, 0.25, 2.4, 7.2, cx + sx * 13, 1.2, cz);
    this._pushGeo('ball', 0xf8fafc, new THREE.SphereGeometry(0.42, 8, 6), cx, 0.42, cz);
    this._pushGeo('keeper', 0xeab308, new THREE.CylinderGeometry(0.42, 0.45, 1.75, 8), cx + 11.6, 0.9, cz);

    // Harbor cranes & ships
    const cols = [0xb3541e, 0x2a6a8a, 0x8a2a2a, 0x3a7a4a, 0xc7a23a, 0x5a4a8a, 0x2a8a7a];
    box('quay', 0x9a9a94, 28, 0.36, 190, 162, 0.18, -84);
    box('seawall', 0x6a6a64, 2, 1.2, 190, 175, 0.6, -84);
    let ci = 0;
    for (let gx = 0; gx < 3; gx++) {
      for (let gz = 0; gz < 16; gz++) {
        if (gz === 7 || gz === 8) continue;
        const layers = 2 + ((gx * 7 + gz * 3) % 3);
        for (let ly = 0; ly < layers; ly++) {
          const idx = ci++;
          box('cont' + (idx % 7), cols[idx % 7], 2.5, 2.6, 6.2, 156 + gx * 3.1, 1.66 + ly * 2.65, -158 + gz * 9.4);
        }
      }
    }
    for (const cz2 of [-140, -84, -28]) {
      for (const lx of [166, 186]) for (const lz of [-7, 7]) box('crane', 0xd86a1e, 1.2, 26, 1.2, lx, 13, cz2 + lz);
      box('crane', 0xd86a1e, 30, 2, 2.4, 176, 26.5, cz2);
      box('cab', 0x333a40, 3, 2.4, 3, 190, 24.5, cz2);
      box('cable', 0x222222, 0.18, 12, 0.18, 190, 18, cz2);
      const cIdx = Math.abs(Math.round(cz2 / 28 + 5));
      box('cont' + (cIdx % 7), cols[cIdx % 7], 2.5, 2.6, 6.2, 190, 10.5, cz2);
    }
    const ship = (sx, sz, len, wid, hull) => {
      box('hull' + hull, hull, wid, 11, len, sx, 4.2, sz);
      this._pushGeo('hull' + hull, hull, new THREE.BoxGeometry(wid * 0.72, 11, wid * 0.9), sx, 4.2, sz - len / 2 - wid * 0.32, Math.PI / 4);
      box('deck', 0x4a4a4a, wid - 2, 1.2, len - 4, sx, 10.2, sz);
      let k = 0;
      for (let rz = 0; rz < Math.floor(len / 7); rz++) {
        for (let rx = 0; rx < 4; rx++) {
          const layers = 2 + ((rz * 3 + rx) % 3);
          for (let ly = 0; ly < layers; ly++) {
            const idx = k++;
            box('cont' + (idx % 7), cols[idx % 7], 2.5, 2.6, 6.2, sx - wid / 2 + 4.5 + rx * 3.1, 12.1 + ly * 2.65, sz - len / 2 + 8 + rz * 7);
          }
        }
      }
      box('super', 0xf0f0ea, wid * 0.7, 16, 10, sx, 18, sz + len / 2 - 9);
      box('bridgeGlass', 0x1a3a5a, wid * 0.72, 2.4, 10.4, sx, 24.5, sz + len / 2 - 9);
      box('funnel', 0xb3222a, 5, 9, 6, sx, 29, sz + len / 2 - 9);
    };
    ship(208, -84, 150, 28, 0x24303c);
    ship(292, -150, 104, 22, 0x5a2a2a);
    ship(330, 6, 88, 20, 0x2a4a5a);
    box('gate', 0x333a40, 1, 7, 1, 160, 3.5, -88.5);
    box('gate', 0x333a40, 1, 7, 1, 160, 3.5, -79.5);
    box('portGateTop', 0xb3541e, 1, 1.4, 10, 160, 7.4, -84);
    for (const [bx, bz] of [[258, -132], [288, -96], [282, -42], [248, -24]]) {
      this._pushGeo('buoy', 0xf59e0b, new THREE.OctahedronGeometry(1.6, 0), bx, 1.8, bz);
    }

    // Road lamps & trees
    const TREE_COL = { sakura: 0xf2b8c6, maple: 0xc96a4a, pine: 0x3f6b4f, green: 0x5d9153, ginkgo: 0xd9c24a };
    for (const [tx, tz, th, tsp] of [
      [-76.5, -5.4, 3.91, 'sakura'], [-67.5, 5.4, 4.2, 'sakura'], [-58.5, -5.4, 3.91, 'sakura'], [-49.5, 5.4, 3.91, 'sakura'],
      [-40.5, -5.4, 4.2, 'sakura'], [-31.5, 5.4, 3.91, 'sakura'], [-22.5, -5.4, 4.2, 'sakura'], [-13.5, 5.4, 3.91, 'sakura'],
      [-4.5, -5.4, 3.91, 'sakura'], [4.5, 5.4, 4.2, 'sakura'], [13.5, -5.4, 3.91, 'sakura'], [22.5, 5.4, 4.2, 'sakura'],
      [31.5, -5.4, 3.91, 'sakura'], [40.5, 5.4, 3.91, 'sakura'], [49.5, -5.4, 4.2, 'sakura'], [58.5, 5.4, 3.91, 'sakura'],
      [67.5, -5.4, 4.2, 'sakura'], [79.5, 5.4, 3.91, 'sakura'], [85.5, -5.4, 3.91, 'sakura'], [94.5, 5.4, 4.2, 'sakura'],
      [28, -54, 4.28, 'sakura'], [38, -58, 4.42, 'maple'], [48, -54, 4.6, 'pine'], [58, -58, 4.28, 'sakura'],
      [33, -63, 4.6, 'pine'], [53, -63, 4.42, 'maple'], [30, -57, 5.12, 'sakura'], [43, -52, 5.5, 'pine'],
      [56, -61, 5.28, 'maple'], [36, -65, 5.5, 'pine'], [50, -66, 5.12, 'sakura'],
      [130, -28, 4.09, 'sakura'], [130, -14, 4.22, 'maple'], [130, 14, 4.09, 'sakura'], [130, 28, 4.09, 'sakura'], [130, 42, 4.22, 'maple'],
      [-96, -45.4, 3.78, 'green'], [-78, -34.6, 3.91, 'sakura'], [-60, -45.4, 3.78, 'green'], [-42, -34.6, 4.2, 'sakura'],
      [-24, -45.4, 3.78, 'green'], [-6, -34.6, 3.91, 'sakura'], [12, -45.4, 3.78, 'green'], [30, -34.6, 4.2, 'sakura'],
      [48, -45.4, 3.78, 'green'], [66, -34.6, 3.91, 'sakura'], [84, -45.4, 3.78, 'green'], [102, -34.6, 4.2, 'sakura'],
      [-96, 46.6, 3.78, 'green'], [-78, 57.4, 3.91, 'sakura'], [-60, 46.6, 3.78, 'green'], [-42, 57.4, 4.2, 'sakura'],
      [-24, 46.6, 3.78, 'green'], [-6, 57.4, 3.91, 'sakura'], [12, 46.6, 3.78, 'green'], [30, 57.4, 4.2, 'sakura'],
      [48, 46.6, 3.78, 'green'], [66, 57.4, 3.91, 'sakura'], [84, 46.6, 3.78, 'green'], [102, 57.4, 4.2, 'sakura'],
    ]) {
      this._pushGeo('trunk', 0x6b4a34, new THREE.CylinderGeometry(0.16, 0.24, th * 0.55, 6), tx, th * 0.27, tz);
      this._pushGeo('canopy' + tsp, TREE_COL[tsp] || 0x5d9153, new THREE.SphereGeometry(th * 0.42, 7, 5), tx, th * 0.55 + th * 0.36, tz);
    }
    for (const r of roads) {
      if (r.kind !== 'outer' || r.z1_mm !== r.z2_mm) continue;
      const z = r.z1_mm / 1000;
      for (let x = Math.max(r.x1_mm / 1000, -500); x <= Math.min(r.x2_mm / 1000, 500); x += 42) {
        this._pushGeo('pole', 0x565e66, new THREE.CylinderGeometry(0.08, 0.08, 5.2, 6), x, 2.6, z + 5.6);
        box('lamphead', 0xffe6a8, 0.5, 0.22, 1.3, x, 5.3, z + 5.0);
        const tx = x + 18, tz = z - 5.8;
        if (tx <= r.x2_mm / 1000) {
          this._pushGeo('trunk', 0x6b4a34, new THREE.CylinderGeometry(0.16, 0.24, 2.6, 6), tx, 1.3, tz);
          this._pushGeo('canopyS', 0xf2b8c6, new THREE.SphereGeometry(1.9, 7, 5), tx, 3.9, tz);
        }
      }
    }
    for (const rz of [0, -40, 52]) {
      for (let x = -120; x <= 120; x += 24) {
        this._pushGeo('pole', 0x565e66, new THREE.CylinderGeometry(0.08, 0.08, 5.2, 6), x, 2.6, rz + 5.2);
        box('lamphead', 0xffe6a8, 0.5, 0.22, 1.3, x, 5.3, rz + 4.6);
        this._pushGeo('pole', 0x565e66, new THREE.CylinderGeometry(0.07, 0.07, 4.4, 6), x + 12, 2.2, rz - 5.2);
        box('sign' + (Math.abs(x / 24) % 4), [0xb3222a, 0x123a7a, 0x1d9e57, 0xd86a1e][Math.abs(x / 24) % 4], 0.18, 2.6, 1.1, x + 12, 3.4, rz - 5.2);
      }
    }
    for (let z = -176; z <= 8; z += 6) box('fence', 0x8a949c, 0.12, 1.1, 0.12, 147, 0.55, z);
    box('fence', 0x8a949c, 0.08, 0.1, 190, 147, 1.05, -84);
  }

  _buildTerrainZones(zones) {
    const THREE = this.THREE;
    if (!zones.length) return;
    const rows = ['<b>地形分区 (TerrainV1)</b>'];
    const addLabel = (text, sub, x, y, z, w) => {
      const cv = document.createElement('canvas');
      cv.width = 512; cv.height = 128;
      const g = cv.getContext('2d');
      g.fillStyle = 'rgba(10,17,32,.78)';
      g.beginPath(); g.roundRect(6, 14, 500, 100, 24); g.fill();
      g.textAlign = 'center'; g.fillStyle = '#fff'; g.font = 'bold 42px system-ui'; g.fillText(text, 256, 60);
      g.fillStyle = '#bcd2f5'; g.font = '34px system-ui'; g.fillText(sub, 256, 102);
      const tex = this.pool.trackTexture(new THREE.CanvasTexture(cv));
      const mat = this.pool.trackMaterial(new THREE.SpriteMaterial({ map: tex, transparent: true, depthTest: false }));
      const sp = new THREE.Sprite(mat);
      sp.scale.set(w, w / 4, 1);
      sp.position.set(x, y, z);
      sp.renderOrder = 8;
      this.pool.objects.add(sp);
      this.rootGroup.add(sp);
    };
    const rectLine = (x1, z1, x2, z2, y, color, opacity, xray) => {
      const pts = [[x1, z1], [x2, z1], [x2, z2], [x1, z2]].map(([x, z]) => new THREE.Vector3(x, y, z));
      const geo = this.pool.trackGeometry(new THREE.BufferGeometry().setFromPoints(pts));
      const mat = this.pool.trackMaterial(new THREE.LineBasicMaterial({ color, transparent: true, opacity, depthTest: !xray }));
      const l = new THREE.LineLoop(geo, mat);
      l.renderOrder = xray ? 6 : 4;
      this.pool.objects.add(l);
      this.rootGroup.add(l);
      return l;
    };

    zones.forEach((z, i) => {
      const name = String(z.params?.name || z.zone_type || `terrain_${z.id ?? i + 1}`);
      const isWater = TerrainV1.isWaterZone(z);
      let x1 = z.min_x_mm / 1000, x2 = z.max_x_mm / 1000;
      let z1 = z.min_z_mm / 1000, z2 = z.max_z_mm / 1000;
      // Round 19: clamp canal/river & terrain strips within city map north/south edges so canal_river never overflows
      if (isWater && (z.zone_type === 'river' || name === 'canal_river')) {
        z1 = Math.max(-335, z1);
        z2 = Math.min(335, z2);
      }
      const w = Math.max(1, x2 - x1), d = Math.max(1, z2 - z1), cx = (x1 + x2) / 2, cz = (z1 + z2) / 2;
      const labelW = Math.max(42, Math.min(88, Math.min(w, d) * 0.55));
      const labelZ = d > 200 ? cz - d * 0.3 : cz;

      if (isWater) {
        const surfY = (z.water_surface_mm ?? 0) / 1000;
        const bedY = (z.water_bed_mm ?? -2000) / 1000;
        const depth = Math.max(0, surfY - bedY);
        const col = new THREE.Color(0x4fb3d9).lerp(new THREE.Color(0x1d5f8a), Math.min(depth / 6, 1));
        const surfGeo = this.pool.trackGeometry(new THREE.PlaneGeometry(w, d));
        const surfMat = this.pool.trackMaterial(new THREE.MeshStandardMaterial({ color: col, transparent: true, opacity: 0.42, depthWrite: false, side: THREE.DoubleSide }));
        const surf = new THREE.Mesh(surfGeo, surfMat);
        surf.rotation.x = -Math.PI / 2;
        surf.position.set(cx, surfY + 0.05, cz);
        surf.renderOrder = 3;
        this.pool.objects.add(surf);
        this.rootGroup.add(surf);
        rectLine(x1, z1, x2, z2, surfY + 0.12, 0x1d5f8a, 0.9, false);
        if (depth > 0) {
          rectLine(x1, z1, x2, z2, bedY, 0x7fd4ff, 0.85, true);
          const verts = [];
          for (const [px, pz] of [[x1, z1], [x2, z1], [x2, z2], [x1, z2]]) verts.push(px, surfY + 0.06, pz, px, bedY, pz);
          const vg = this.pool.trackGeometry(new THREE.BufferGeometry());
          vg.setAttribute('position', new THREE.Float32BufferAttribute(verts, 3));
          const vl = new THREE.LineSegments(vg, this.pool.trackMaterial(new THREE.LineBasicMaterial({ color: 0x7fd4ff, transparent: true, opacity: 0.75, depthTest: false })));
          vl.renderOrder = 6;
          this.pool.objects.add(vl);
          this.rootGroup.add(vl);
        }
        addLabel(name, `水深 ${depth.toFixed(1)} m`, cx, 13, labelZ, labelW);
        rows.push(`<i style="background:#${col.getHexString()}"></i>${name} (${z.zone_type}) · 水深 ${depth.toFixed(1)} m`);
      } else {
        const eMin = (z.base_y_mm ?? 0) / 1000;
        const eMax = (z.peak_y_mm ?? z.base_y_mm ?? 0) / 1000;
        const nx = Math.max(2, Math.min(24, Math.round(w / 24)));
        const nz = Math.max(2, Math.min(24, Math.round(d / 24)));
        const geo = this.pool.trackGeometry(new THREE.PlaneGeometry(w, d, nx, nz));
        geo.rotateX(-Math.PI / 2);
        const pos = geo.attributes.position;
        const cols = [];
        const cLo = new THREE.Color(0x8fbf6f), cHi = new THREE.Color(eMax > 8 ? 0xc2a878 : 0x6f9e5f), tmp = new THREE.Color();
        for (let vi = 0; vi < pos.count; vi++) {
          const lx = pos.getX(vi), lz = pos.getZ(vi);
          const wx = cx + lx, wz = cz + lz;
          const isEdge = Math.abs(Math.abs(lx) - w / 2) < 0.5 || Math.abs(Math.abs(lz) - d / 2) < 0.5;
          // Round 19: ground perimeter vertices flush to -0.38m so elevated hill/terrace slabs never float with a gap
          const h = isEdge ? -0.38 : TerrainV1.evalZoneMm(z, wx * 1000, wz * 1000) / 1000;
          pos.setY(vi, h);
          tmp.copy(cLo).lerp(cHi, eMax > eMin ? Math.max(0, (h - eMin) / (eMax - eMin)) : 0);
          cols.push(tmp.r, tmp.g, tmp.b);
        }
        geo.setAttribute('color', new THREE.Float32BufferAttribute(cols, 3));
        geo.computeVertexNormals();
        const mesh = new THREE.Mesh(
          geo,
          this.pool.trackMaterial(new THREE.MeshStandardMaterial({ vertexColors: true, transparent: true, opacity: 0.82, depthWrite: true, side: THREE.DoubleSide }))
        );
        mesh.position.set(cx, 0.0, cz);
        mesh.renderOrder = 2;
        this.pool.objects.add(mesh);
        this.rootGroup.add(mesh);
        rectLine(x1, z1, x2, z2, 0.06, 0x4e7d46, 0.72, false);
        addLabel(name, `+${eMin.toFixed(1)} ~ +${eMax.toFixed(1)} m`, cx, eMax + 11, labelZ, labelW);
        rows.push(`<i style="background:#${cHi.getHexString()}"></i>${name} (${z.zone_type}) · +${eMin.toFixed(1)}~+${eMax.toFixed(1)} m`);
      }
    });
    this.onLegend?.(rows);
  }

  async loadAll({ showTerrainOverlays = true, showPreviewLabels = true } = {}) {
    const THREE = this.THREE;
    const t0 = performance.now();
    const sec = () => Number(((performance.now() - t0) / 1000).toFixed(2));
    this.onProgress?.('① 加载后端建筑坐标…');

    const bRes = await this.api.fetchAuth('/api/buildings?map_id=0&all=1');
    if (bRes.ok) {
      const d = await bRes.json();
      for (const b of d.buildings || []) {
        if (!this.buildings.has(b.id)) this.buildings.set(b.id, b);
      }
    }

    const byTpl = new Map();
    const coreList = [];
    const outerList = [];
    for (const b of this.buildings.values()) {
      if (!byTpl.has(b.template_id)) byTpl.set(b.template_id, []);
      byTpl.get(b.template_id).push(b);
      (isCoreBuilding(b) ? coreList : outerList).push(b);
      this.colliders.push({
        id: b.id,
        template_id: b.template_id,
        minX: b.aabb.min_x / 1000, maxX: b.aabb.max_x / 1000,
        minY: b.aabb.min_y / 1000, maxY: b.aabb.max_y / 1000,
        minZ: b.aabb.min_z / 1000, maxZ: b.aabb.max_z / 1000,
      });
    }
    this.stats.buildings = this.buildings.size;
    this.stats.coreBuildings = coreList.length;

    for (const b of coreList) this._addPlaceholder(b);
    this._flushMergedGroups();

    const roadsP = this.api.fetchAuth('/api/roads?map_id=0', 4)
      .then(async (r) => (r.ok ? (await r.json()).roads || [] : []))
      .catch(() => []);
    const terrainP = this.api.fetchAuth('/api/terrain?map_id=0', 2)
      .then(async (r) => {
        if (!r.ok) r = await this.api.fetchAuth('/api/terrain', 2);
        if (!r.ok) return [];
        const td = await r.json();
        return td.zones || td.terrain_zones || td.terrain || (Array.isArray(td) ? td : []);
      })
      .catch(() => []);

    const tids = [...byTpl.keys()].filter((t) => t >= 1000).sort((a, b) => a - b);
    for (let i = 0; i < tids.length; i += 100) {
      const mf = await (await this.api.fetchAuth('/api/assets/manifest?template_ids=' + tids.slice(i, i + 100).join(','))).json();
      for (const a of mf.assets || []) {
        if (!this.assets.some((x) => x.template_id === a.template_id)) this.assets.push(a);
      }
    }
    const coreCnt = (a) => (byTpl.get(a.template_id) || []).filter(isCoreBuilding).length;
    this.assets.sort((a, b) => coreCnt(b) - coreCnt(a) || (a.size_bytes || 0) - (b.size_bytes || 0));
    this.stats.modelsTotal = this.assets.length;

    let glbCache = null;
    try { glbCache = await caches.open('map-glb-v1'); } catch {}
    const loader = new this.GLTFLoader();
    if (this.MeshoptDecoder) loader.setMeshoptDecoder(this.MeshoptDecoder);
    const maxAniso = Math.min(8, this.renderer.capabilities.getMaxAnisotropy?.() || 1);
    let modelDone = 0, modelFail = 0;

    await this.api.pool(this.assets, 12, async (a) => {
      try {
        let buf = null;
        const key = this.api.apiBase + a.url;
        if (glbCache) {
          try {
            const hit = await glbCache.match(key);
            if (hit) { buf = await hit.arrayBuffer(); this.stats.cacheHits++; }
          } catch {}
        }
        if (!buf) {
          const r = await this.api.fetchAuth(a.url, 4);
          if (!r.ok) throw new Error('GLB fetch failed ' + r.status);
          buf = await r.clone().arrayBuffer();
          if (glbCache) glbCache.put(key, r).catch(() => {});
        }
        const gltf = await loader.parseAsync(buf, '');
        gltf.scene.updateMatrixWorld(true);
        const box = new THREE.Box3().setFromObject(gltf.scene);
        const submeshes = [];
        gltf.scene.traverse((o) => {
          if (!o.isMesh || !o.geometry) return;
          const mats = Array.isArray(o.material) ? o.material : [o.material];
          for (const mt of mats) {
            if (!mt) continue;
            if (mt.opacity >= 0.95 && !mt.alphaMap && !mt.alphaTest) {
              mt.transparent = false;
              mt.depthWrite = true;
            }
            for (const k of ['map', 'emissiveMap', 'roughnessMap', 'metalnessMap', 'normalMap']) {
              if (mt[k]) {
                mt[k].anisotropy = maxAniso;
                mt[k].needsUpdate = true;
              }
            }
          }
          submeshes.push({
            geometry: o.geometry,
            material: mats.length === 1 ? mats[0] : mats,
            localMatrix: o.matrixWorld.clone(),
          });
        });
        this.parsedTemplates.set(a.template_id, {
          submeshes,
          box,
          size: box.getSize(new THREE.Vector3()),
          ctr: box.getCenter(new THREE.Vector3()),
        });
        const coreMatches = (byTpl.get(a.template_id) || []).filter(isCoreBuilding);
        this._buildInstancedTemplate(a.template_id, coreMatches);
        this.stats.coreDone += coreMatches.length;
      } catch {
        modelFail++;
      }
      modelDone++;
      this.stats.modelsOk = modelDone - modelFail;
      this.onProgress?.(`① 核心实例化 ${this.stats.coreDone} 栋 · 模型 ${modelDone}/${this.assets.length}`);
    });
    this.stats.coreSec = sec();

    this.roads = await roadsP;
    this.stats.roads = this.roads.length;
    this._buildStaticRoadsAndProps(this.roads);
    this._flushMergedGroups();

    for (const b of outerList) this._addPlaceholder(b);
    this._flushMergedGroups();
    for (const a of this.assets) {
      const outerMatches = (byTpl.get(a.template_id) || []).filter((b) => !isCoreBuilding(b));
      this._buildInstancedTemplate(a.template_id, outerMatches);
    }

    this.terrainZones = await terrainP;
    this.stats.terrain = this.terrainZones.length;
    if (showTerrainOverlays && showPreviewLabels) {
      this._buildTerrainZones(this.terrainZones);
    }

    this.stats.totalSec = sec();
    this.stats.modelsOk = this.assets.length - modelFail;
    this._driveGraph = null;
    this.onProgress?.(`完成：建筑 ${this.buildings.size} · 道路 ${this.roads.length}（高架 ${this.stats.elevated} · 弧弯 ${this.stats.arcs}）· 地形 ${this.terrainZones.length} · 批渲染 ${this.stats.instancedBatches} · ${this.stats.totalSec}s`);
    return this.stats;
  }

  getRoadSurfaceY(x, z, curY = 0) {
    let bestY = null;
    let bestDist = Infinity;
    for (const r of this.roads) {
      const y1 = (r.y1_mm || 0) / 1000, y2 = (r.y2_mm || 0) / 1000;
      if (y1 <= 0.05 && y2 <= 0.05 && r.kind !== 'bridge') continue;
      const x1 = r.x1_mm / 1000, z1 = r.z1_mm / 1000, x2 = r.x2_mm / 1000, z2 = r.z2_mm / 1000;
      const hw = (r.width_mm / 1000) * 0.55;
      const dx = x2 - x1, dz = z2 - z1, l2 = dx * dx + dz * dz;
      if (l2 < 1e-4) continue;
      const t = Math.max(0, Math.min(1, ((x - x1) * dx + (z - z1) * dz) / l2));
      const cx = x1 + t * dx, cz = z1 + t * dz;
      const d = Math.hypot(x - cx, z - cz);
      if (d <= hw) {
        const deckY = y1 + t * (y2 - y1) + 0.12;
        if (curY >= deckY - 2.6 && Math.abs(deckY - curY) < bestDist) {
          bestDist = Math.abs(deckY - curY);
          bestY = deckY;
        }
      }
    }
    for (const a of this.arcs) {
      const hw = a.w * 0.55;
      for (let i = 0; i <= 12; i++) {
        const t = i / 12, q = 1 - t;
        const ax = q * q * a.p0[0] + 2 * q * t * a.c[0] + t * t * a.p1[0];
        const az = q * q * a.p0[1] + 2 * q * t * a.c[1] + t * t * a.p1[1];
        if (Math.hypot(x - ax, z - az) <= hw) {
          const ay = (a.arcY ? a.arcY(t) : q * q * a.y0 + 2 * q * t * a.yc + t * t * a.y1) + 0.12;
          if (curY >= ay - 2.6 && Math.abs(ay - curY) < bestDist) {
            bestDist = Math.abs(ay - curY);
            bestY = ay;
          }
        }
      }
    }
    return bestY;
  }

  getGroundY(x, z, curY = 0) {
    const roadY = this.getRoadSurfaceY(x, z, curY);
    if (roadY !== null) return roadY;
    // Note: ground road grid sits around y=0..0.18; TerrainV1 gives terrain elevation
    return TerrainV1.terrainHeightM(this.terrainZones, x, z);
  }

  evaluateWater(x, y, z) {
    return TerrainV1.evaluateWaterState(this.terrainZones, x, y, z);
  }

  getDriveGraph() {
    if (this._driveGraph) return this._driveGraph;
    this._driveGraph = this.roads.map((r) => ({
      id: r.id,
      kind: r.kind,
      x1: r.x1_mm / 1000, z1: r.z1_mm / 1000, y1: (r.y1_mm || 0) / 1000,
      x2: r.x2_mm / 1000, z2: r.z2_mm / 1000, y2: (r.y2_mm || 0) / 1000,
      width: r.width_mm / 1000,
    }));
    return this._driveGraph;
  }

  raycastBuilding(raycaster) {
    const hits = raycaster.intersectObjects(this.pickables, true);
    let bestHit = null;
    for (const h of hits) {
      if (h.object.userData?.instances && h.instanceId != null) {
        const b = h.object.userData.instances[h.instanceId];
        if (b) { bestHit = { b, distance: h.distance, point: h.point }; break; }
      }
      if (h.object.userData?.b) {
        bestHit = { b: h.object.userData.b, distance: h.distance, point: h.point };
        break;
      }
    }
    // Check procedural houses AABB intersection (avoids 301 invisible meshes in scene)
    const { v0, b0 } = this.tmp;
    for (const boxRec of this.procHousePickBoxes) {
      b0.min.set(boxRec.minX, boxRec.minY, boxRec.minZ);
      b0.max.set(boxRec.maxX, boxRec.maxY, boxRec.maxZ);
      if (raycaster.ray.intersectBox(b0, v0)) {
        const d = raycaster.ray.origin.distanceTo(v0);
        if (!bestHit || d < bestHit.distance) {
          bestHit = { b: boxRec.b, distance: d, point: v0.clone() };
        }
      }
    }
    return bestHit?.b || null;
  }

  dispose() {
    this.pool.disposeAll();
    this.rootGroup.parent?.remove(this.rootGroup);
    this.pickables.length = 0;
    this.procHousePickBoxes.length = 0;
    this.colliders.length = 0;
    this.placeholders.clear();
  }
}

export class ScriptZoneManager {
  constructor({ THREE, scene, cam, ren, ctl, apiClient, onModeChange, onStatus }) {
    this.THREE = THREE;
    this.scene = scene;
    this.cam = cam;
    this.ren = ren;
    this.ctl = ctl;
    this.api = apiClient;
    this.onModeChange = onModeChange;
    this.onStatus = onStatus;
    this.zones = [];
    this.instances = [];
    this.primarySky = null;
    this.disposed = false;
  }

  async loadAndMount({ initialMode = 'ground', automatic = false, clean = false, unifiedPad = false, getGroundY = null, resolveFlightCollision = null, onCityTouchdown = null, onLandingState = null } = {}) {
    let zones = [];
    try {
      const r = await Promise.race([this.api.fetchAuth('/api/script-zones?map_id=0', 0), new Promise((_, rej) => setTimeout(() => rej(new Error('timeout')), 1200))]);
      if (r.ok) {
        const d = await r.json();
        // Fixed backend key: API returns d.zones (keep fallback to d.script_zones for compatibility)
        zones = d.zones || d.script_zones || [];
      }
    } catch {}
    if (!zones.length) zones = [DEFAULT_SKY_ZONE];
    this.zones = zones;

    const originBase = location.protocol === 'file:' ? new URL('./', location.href).href : location.origin;
    for (const z of zones) {
      if (this.disposed) return;
      try {
        if (z.css_url) {
          const cssHref = z.css_url.startsWith('http') ? z.css_url : new URL(z.css_url.replace(/^\//, ''), originBase + '/').href;
          if (!document.querySelector(`link[data-sz="${z.zone_key}"]`)) {
            const lk = document.createElement('link');
            lk.rel = 'stylesheet';
            lk.href = cssHref;
            lk.dataset.sz = z.zone_key;
            document.head.appendChild(lk);
          }
        }
        const jsHref = z.entry_url.startsWith('http') ? z.entry_url : new URL(z.entry_url.replace(/^\//, ''), originBase + '/').href;
        const mod = await import(jsHref);
        const fn = mod[z.entry_export || 'mountSkyZone'];
        if (typeof fn === 'function') {
          const inst = await fn({
            THREE: this.THREE,
            scene: this.scene,
            cam: this.cam,
            ren: this.ren,
            ctl: this.ctl,
            zone: z,
            initialMode,
            automatic,
            clean,
            unifiedPad,
            getGroundY,
            resolveFlightCollision,
            onCityTouchdown,
            onLandingState,
            mobile: innerWidth < 800,
            onModeChange: (m) => this.onModeChange?.(m, z),
            onStatus: (msg) => this.onStatus?.(msg),
          });
          this.instances.push(inst);
          if ((z.zone_type === 'sky' || z.zone_key?.startsWith('sky_')) && !this.primarySky) {
            this.primarySky = inst;
          }
        }
      } catch (e) {
        console.error('[script-zone]', z.zone_key, e);
      }
    }
    return this.instances;
  }

  get mode() {
    return this.primarySky?.mode || 'ground';
  }

  enterFlight(opts) { return this.primarySky?.enterFlight?.(opts); }
  exitFlight() { return this.primarySky?.exitFlight?.(); }
  requestCityLanding() { return this.primarySky?.requestCityLanding?.(); }
  toggleFlight(opts) { return this.mode === 'flight' ? this.exitFlight() : this.enterFlight(opts); }
  setMasterVolume(vol, dur = 0.25) { this.primarySky?.setMasterVolume?.(vol, dur); }

  update(dt, extCam = null, extInput = null) {
    let flightResult = null;
    for (const inst of this.instances) {
      const r = inst.update?.(dt, extCam, extInput);
      if (r && r.mode === 'flight') flightResult = r;
    }
    return flightResult;
  }

  getTelemetry() {
    return this.instances.map((i) => i.getTelemetry?.()).filter(Boolean);
  }

  dispose() {
    this.disposed = true;
    for (const i of this.instances) {
      try { i.dispose?.(); } catch {}
    }
    this.instances.length = 0;
    this.primarySky = null;
  }
}


// ============================================================================
// Single Source of Truth: Canonical Road/Viaduct Builder + 6 Spatial Alignment
// Rules + .jsd Procedural Model Registry (Hash-Cached)
// ============================================================================
export function buildCanonicalRoadNetwork({ THREE, roads = [], pushGeo, stats = { elevated: 0, arcs: 0, piers: 0, pierColumns: 0 }, exclusions=[] }) {
    // 道路建造与 game 本体 buildMergedRoadMesh 同一份逻辑(R47 高架连续截面放样+C1弧弯+落地倒角+跨河实心桥), 不再各维护一份
    const segList = [];
    for (const r of roads) {
      const x1 = r.x1_mm / 1000, z1 = r.z1_mm / 1000, x2 = r.x2_mm / 1000, z2 = r.z2_mm / 1000;
      const len = Math.hypot(x2 - x1, z2 - z1);
      if (len < 0.5) continue;
      const seg = { id: r.id, kind: String(r.kind || 'core'), x1_mm: r.x1_mm, z1_mm: r.z1_mm, x2_mm: r.x2_mm, z2_mm: r.z2_mm,
        x1, z1, x2, z2, y1: (r.y1_mm || 0) / 1000, y2: (r.y2_mm || 0) / 1000,
        deckH: (r.deck_h_mm || 0) / 1000, pierSp: (r.pier_spacing_mm || 0) / 1000,
        width: Math.max(14.0, (r.width_mm || 14000) / 1000), lanes: r.lane_count || 4, len };
      const minX = Math.min(x1, x2), maxX = Math.max(x1, x2);
      if (!(seg.kind === 'bridge' || seg.y1 > 0.05 || seg.y2 > 0.05) && minX >= 134.5 && maxX <= 154.5) continue;
      segList.push(seg);
    }
    const push = (key, color, geo, x, y, z, ry = 0, pitch = 0) => pushGeo(key, color, geo, x, y, z, ry, pitch);
    const loftQuad = (key, color, frames, profFn, cap0 = true, cap1 = true) => {
      if(frames.length < 2) return;
      const pos = [], rings = frames.map(f => profFn(f).map(([u, v]) => [f.x + f.nx * u, f.y + v, f.z + f.nz * u]));
      const K = rings[0].length;
      const tri = (a, b, c) => { pos.push(a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]); };
      for(let i = 0; i < rings.length - 1; i++){
        for(let j = 0; j < K; j++){
          const j2 = (j + 1) % K;
          tri(rings[i][j], rings[i+1][j], rings[i+1][j2]);
          tri(rings[i][j], rings[i+1][j2], rings[i][j2]);
        }
      }
      if(cap0 && K >= 3) for(let j = 1; j < K - 1; j++) tri(rings[0][0], rings[0][j], rings[0][j+1]);
      if(cap1 && K >= 3){ const R = rings[rings.length - 1]; for(let j = 1; j < K - 1; j++) tri(R[0], R[j+1], R[j]); }
      const g = new THREE.BufferGeometry();
      g.setAttribute('position', new THREE.Float32BufferAttribute(pos, 3));
      g.setAttribute('uv', new THREE.Float32BufferAttribute(new Float32Array(pos.length / 3 * 2), 2));
      g.computeVertexNormals();
      push(key, color, g, 0, 0, 0);
    };
    const emitElevatedFrames = (frames, cap0 = true, cap1 = true) => {
      loftQuad('asphalt', 0x34383c, frames, f => [[-f.w/2, -f.dH], [f.w/2, -f.dH], [f.w/2, 0], [-f.w/2, 0]], cap0, cap1);
      for(const sg of [-1, 1]){
        let run = [];
        const flush = () => {
          if(run.length >= 2){
            loftQuad('parapet', 0xb9bec4, run, f => { const h = 0.55 * f.pS, c = sg * (f.w/2 - 0.12); return [[c-0.125,0],[c+0.125,0],[c+0.125,h],[c-0.125,h]]; }, true, true);
            loftQuad('rail', 0x8a949c, run, f => { const h = 0.55 * f.pS, rh = 0.12 * f.pS, c = sg * (f.w/2 - 0.12); return [[c-0.075,h+0.01],[c+0.075,h+0.01],[c+0.075,h+0.01+rh],[c-0.075,h+0.01+rh]]; }, true, true);
          }
          run = [];
        };
        for(const f of frames){ if(f.pS > 0.02) run.push(f); else flush(); }
        flush();
      }
      let acc = 0;
      for(let i = 0; i < frames.length - 1; i++){
        const A = frames[i], B = frames[i+1], dx = B.x - A.x, dz = B.z - A.z, hl = Math.hypot(dx, dz);
        if(hl < 1e-3) continue;
        const prev = acc; acc += hl; const step = 6;
        const angY = -Math.atan2(dz, dx), angP = Math.atan2(B.y - A.y, hl);
        const mx = (A.x + B.x) * 0.5, my = (A.y + B.y) * 0.5 + 0.03, mz = (A.z + B.z) * 0.5;
        for(const sg of [-0.14, 0.14]) push('center_yellow', 0xf4c430, new THREE.BoxGeometry(hl, 0.03, 0.12), mx + A.nx * sg, my, mz + A.nz * sg, angY, angP);
        for(let d = Math.ceil(prev / step) * step - prev; d < hl; d += step){
          const t = d / hl, x = A.x + dx * t, z = A.z + dz * t, y = A.y + (B.y - A.y) * t + 0.03;
          for(const sg of [-1, 1]) push('dash', 0xf4f1e6, new THREE.BoxGeometry(Math.min(2.4, hl * 0.85), 0.03, 0.16), x + A.nx * sg * (A.w * 0.25), y, z + A.nz * sg * (A.w * 0.25), angY, angP);
        }
      }
    };

    const groundRoads = segList.filter(r => !(r.y1 > 0.05 || r.y2 > 0.05));
    const landingFlat = (r, endIdx) => {
      const x0 = endIdx === 1 ? r.x1 : r.x2, z0 = endIdx === 1 ? r.z1 : r.z2;
      const x1 = endIdx === 1 ? r.x2 : r.x1, z1 = endIdx === 1 ? r.z2 : r.z1;
      const L = Math.hypot(x1 - x0, z1 - z0), ux = (x1 - x0) / L, uz = (z1 - z0) / L, w = r.width;
      let flat = 0; const fillets = [];
      for(const g of groundRoads){
        const gl = Math.hypot(g.x2 - g.x1, g.z2 - g.z1); if(gl < 0.1) continue;
        const gux = (g.x2 - g.x1) / gl, guz = (g.z2 - g.z1) / gl;
        if(Math.abs(ux * gux + uz * guz) > 0.35) continue;
        const gnx = -guz, gnz = gux, d0 = (x0 - g.x1) * gnx + (z0 - g.z1) * gnz, dn = ux * gnx + uz * gnz;
        if(Math.abs(dn) < 0.5) continue;
        const sInt = -d0 / dn; if(sInt < -g.width / 2 - 2 || sInt > 18) continue;
        const ix = x0 + ux * sInt, iz = z0 + uz * sInt, proj = (ix - g.x1) * gux + (iz - g.z1) * guz;
        if(proj < -w / 2 - 2 || proj > gl + w / 2 + 2) continue;
        const edge = sInt + g.width / 2 + 1.2; if(edge > flat) flat = edge;
        fillets.push({ ix, iz, ux, uz, gux, guz, w, gw: g.width });
      }
      return { flat: Math.min(flat, L * 0.25), fillets };
    };

    const trim = new Map(), arcs = [], ends = new Map(), rampPlan = new Map();
    for(const r of segList){
      if(!(r.y1 > 0.05 || r.y2 > 0.05)) continue;
      for(const e of [1, 2]){
        const k = (e === 1 ? r.x1_mm : r.x2_mm) + ',' + (e === 1 ? r.z1_mm : r.z2_mm);
        if(!ends.has(k)) ends.set(k, []);
        ends.get(k).push({ r, e });
      }
    }
    for(const list of ends.values()){
      if(list.length !== 2) continue;
      const [a, b] = list;
      const corner = [(a.e === 1 ? a.r.x1 : a.r.x2), (a.e === 1 ? a.r.z1 : a.r.z2)];
      const dir = o => {
        const dx = (o.e === 1 ? o.r.x2 : o.r.x1) - corner[0], dz = (o.e === 1 ? o.r.z2 : o.r.z1) - corner[1], l = Math.hypot(dx, dz);
        return [dx / l, dz / l, l];
      };
      const u = dir(a), v = dir(b);
      if(u[0] * v[0] + u[1] * v[1] < -0.7) continue;
      const R = Math.min(18, u[2] * 0.35, v[2] * 0.35);
      for(const o of [a, b]){ if(!trim.has(o.r.id)) trim.set(o.r.id, [0, 0]); trim.get(o.r.id)[o.e - 1] = R; }
      const p0 = [corner[0] + u[0] * R, corner[1] + u[1] * R], p1 = [corner[0] + v[0] * R, corner[1] + v[1] * R];
      let arcLen = 0, prev = p0;
      for(let i = 1; i <= 24; i++){
        const t = i / 24, q = 1 - t;
        const nx = q*q*p0[0] + 2*q*t*corner[0] + t*t*p1[0], nz = q*q*p0[1] + 2*q*t*corner[1] + t*t*p1[1];
        arcLen += Math.hypot(nx - prev[0], nz - prev[1]); prev = [nx, nz];
      }
      arcs.push({ a, b, p0, c: corner, p1, arcLen, w0: a.r.width, w1: b.r.width, deckH: Math.max(a.r.deckH || 1.2, b.r.deckH || 1.2) });
    }
    stats.arcs = arcs.length;

    const sm = u => { u = Math.max(0, Math.min(1, u)); return u * u * (3 - 2 * u); };
    for(const r of segList){
      if(!(r.y1 > 0.05 || r.y2 > 0.05)) continue;
      const L0 = r.len, tr = trim.get(r.id) || [0, 0];
      let ext1 = 0, ext2 = 0;
      for(const a of arcs){
        if(a.a.r.id === r.id){ if(a.a.e === 1) ext1 = a.arcLen; else ext2 = a.arcLen; }
        if(a.b.r.id === r.id){ if(a.b.e === 1) ext1 = a.arcLen; else ext2 = a.arcLen; }
      }
      const lf1 = r.y1 <= 0.05 ? landingFlat(r, 1) : { flat: 0, fillets: [] };
      const lf2 = r.y2 <= 0.05 ? landingFlat(r, 2) : { flat: 0, fillets: [] };
      const sA = tr[0] + lf1.flat, sB = L0 - tr[1] - lf2.flat;
      const evalY = s => {
        if(Math.abs(r.y2 - r.y1) < 0.05) return r.y1;
        if(r.y1 < r.y2){ const tot = Math.max(1, (sB - sA) + ext2); return r.y1 + (r.y2 - r.y1) * sm((s - sA) / tot); }
        const tot = Math.max(1, (sB - sA) + ext1); return r.y2 + (r.y1 - r.y2) * sm((sB - s) / tot);
      };
      rampPlan.set(r.id, { L0, tr, y1: r.y1, y2: r.y2, sA, sB, ext1, ext2, lf1, lf2, evalY, deckH: Math.max(r.deckH || 0, 0.6) });
    }

    for(const r of segList){
      const L0 = r.len; if(L0 < 0.001) continue;
      const ux = (r.x2 - r.x1) / L0, uz = (r.z2 - r.z1) / L0, tr = trim.get(r.id);
      const s0 = tr ? tr[0] : 0, s1 = tr ? L0 - tr[1] : L0;
      const x1 = r.x1 + ux * s0, z1 = r.z1 + uz * s0, x2 = r.x1 + ux * s1, z2 = r.z1 + uz * s1;
      const len = Math.hypot(x2 - x1, z2 - z1); if(len < 0.001) continue;
      const cx = (x1 + x2) / 2, cz = (z1 + z2) / 2, ry = -Math.atan2(z2 - z1, x2 - x1);
      const px = -uz, pz = ux, core = r.kind === 'core', yo = Math.abs(x2 - x1) < 0.01 ? 0.01 : 0;
      const elev = r.y1 > 0.05 || r.y2 > 0.05;
      if(elev){
        stats.elevated++;
        const rp = rampPlan.get(r.id), isSlope = Math.abs(r.y2 - r.y1) >= 0.05, N = isSlope ? Math.max(12, Math.ceil(len / 2.5)) : 2;
        const frames = [];
        for(let i = 0; i <= N; i++){
          const s = s0 + (s1 - s0) * i / N, yy = rp.evalY(s), dH = 0.08 + (rp.deckH - 0.08) * sm(yy / 1.4);
          const pS = Math.min(1, Math.max(0, (yy - 0.22) / 0.65));
          frames.push({ x: r.x1 + ux * s, y: yy + 0.10, z: r.z1 + uz * s, nx: px, nz: pz, w: r.width, dH, pS });
        }
        emitElevatedFrames(frames, !(tr && tr[0] > 0), !(tr && tr[1] > 0));
        for(const fl of [...rp.lf1.fillets, ...rp.lf2.fillets]){
          const fy = 0.19, rad = 2.8, iry = -Math.atan2(fl.uz, fl.ux);
          push('asphalt', 0x34383c, new THREE.BoxGeometry(fl.gw + 2.6, 0.04, fl.w + 2.6), fl.ix, fy - 0.02, fl.iz, iry);
          for(const s1g of [-1, 1]){
            const ox = fl.ix + fl.gux * s1g * (fl.w/2 + rad) + fl.ux * (fl.gw/2 + rad);
            const oz = fl.iz + fl.guz * s1g * (fl.w/2 + rad) + fl.uz * (fl.gw/2 + rad);
            const vx = -fl.gux * s1g, vz = -fl.guz * s1g, wx = -fl.ux, wz = -fl.uz;
            const pts = [], seg = 6;
            for(let k = 0; k <= seg; k++){ const a = k / seg * Math.PI / 2; pts.push([ox + (vx*Math.cos(a) + wx*Math.sin(a))*rad, oz + (vz*Math.cos(a) + wz*Math.sin(a))*rad]); }
            const cx0 = ox + (vx + wx)*rad, cz0 = oz + (vz + wz)*rad, fpos = [];
            for(let k = 0; k < seg; k++){ const A = pts[k], B = pts[k+1]; fpos.push(cx0,fy,cz0, A[0],fy,A[1], B[0],fy,B[1], cx0,fy,cz0, B[0],fy,B[1], A[0],fy,A[1]); }
            const fg = new THREE.BufferGeometry(); fg.setAttribute('position', new THREE.Float32BufferAttribute(fpos, 3));
            fg.setAttribute('uv', new THREE.Float32BufferAttribute(new Float32Array(fpos.length / 3 * 2), 2)); fg.computeVertexNormals();
            push('asphalt', 0x34383c, fg, 0, 0, 0);
          }
        }
        if(r.pierSp > 0){
          for(let t = Math.max(r.pierSp, 6); t < len - 2; t += Math.max(r.pierSp, 6)){
            const s = s0 + t, yy = rp.evalY(s), under = yy + 0.10 - rp.deckH;
            if(under < 1.2) continue;
            const bx = r.x1 + ux * s, bz = r.z1 + uz * s; stats.piers++; stats.pierColumns += 2;
            for(const sg of [-1, 1]){
              push('pier', 0x9aa0a6, new THREE.CylinderGeometry(0.75, 0.9, under + 1, 10), bx + px * sg * (r.width/2 - 1.1), (under - 1)/2, bz + pz * sg * (r.width/2 - 1.1));
              push('pier', 0x8a9096, new THREE.BoxGeometry(3, 0.6, 3), bx + px * sg * (r.width/2 - 1.1), 0.1, bz + pz * sg * (r.width/2 - 1.1), ry);
            }
            push('pier', 0x9aa0a6, new THREE.BoxGeometry(1.6, 1.0, r.width - 0.6), bx, under - 0.5, bz, ry);
          }
        }
      } else if(r.kind === 'bridge'){
        push('asphalt', 0x34383c, new THREE.BoxGeometry(len, 0.12, r.width), cx, 0.08 + yo, cz, ry);
        push('pier', 0x9aa0a6, new THREE.BoxGeometry(len + 0.6, 0.52, r.width + 2.4), cx, -0.22, cz, ry);
        for(const sg of [-1, 1]){
          push('sidewalk', 0x8f9296, new THREE.BoxGeometry(len, 0.18, 1.15), cx + px*sg*(r.width/2 + 0.58), 0.16 + yo, cz + pz*sg*(r.width/2 + 0.58), ry);
          push('parapet', 0xb9bec4, new THREE.BoxGeometry(len, 0.34, 0.22), cx + px*sg*(r.width/2 + 1.06), 0.36 + yo, cz + pz*sg*(r.width/2 + 1.06), ry);
          push('rail', 0x8a949c, new THREE.BoxGeometry(len, 0.09, 0.12), cx + px*sg*(r.width/2 + 1.06), 0.88 + yo, cz + pz*sg*(r.width/2 + 1.06), ry);
          for(let pt = 0.6; pt <= len - 0.5; pt += 2.6){
            push('rail', 0x8a949c, new THREE.BoxGeometry(0.11, 0.44, 0.11), x1 + ux*pt + px*sg*(r.width/2 + 1.06), 0.68 + yo, z1 + uz*pt + pz*sg*(r.width/2 + 1.06), ry);
          }
        }
        for(const endT of [0.4, len - 0.4]) push('pier', 0x8a9096, new THREE.BoxGeometry(1.2, 0.9, r.width + 2.8), x1 + ux*endT, -0.45, z1 + uz*endT, ry);
        for(const sg of [-0.14, 0.14]) push('center_yellow', 0xf4c430, new THREE.BoxGeometry(len, 0.03, 0.12), cx + px*sg, 0.18 + yo, cz + pz*sg, ry);
        for(let t = 5; t < len; t += 10) for(const sg of [-1, 1]) push('dash', 0xf4f1e6, new THREE.BoxGeometry(2.4, 0.03, 0.16), x1 + ux*t + px*sg*(r.width*0.25), 0.18 + yo, z1 + uz*t + pz*sg*(r.width*0.25), ry);
      } else {
        const M=Math.min,X=Math.max,B=THREE.BoxGeometry,w2=r.width/2,rw=w2+1.3,ax=Math.abs(ux)/2,az=Math.abs(uz)/2,aa=ax<.025||az<.025,st=core?5:10,ex=aa?exclusions.filter(e=>e[1]>M(x1,x2)-rw&&e[0]<X(x1,x2)+rw&&e[3]>M(z1,z2)-rw&&e[2]<X(z1,z2)+rw):[];
        const E=(k,c,L,h,W,mx,y,mz)=>{if(!aa)return push(k,c,new B(L,h,W),mx,y,mz,ry);
          const hx=ax*L+az*W,hz=az*L+ax*W;let q=[[mx-hx,mx+hx,mz-hz,mz+hz]];
          for(const[a,b,u,v]of ex){const n=[];for(const o of q){const[p,s,t,w]=o;if(s<=a||p>=b||w<=u||t>=v){n.push(o);continue;}const i=X(p,a),j=M(s,b);if(p<a)n.push([p,a,t,w]);if(s>b)n.push([b,s,t,w]);if(t<u)n.push([i,j,t,u]);if(w>v)n.push([i,j,v,w]);}if(!(q=n).length)return;}
          for(const[p,s,t,w]of q)s-p>.05&&w-t>.05&&push(k,c,new B(s-p,h,w-t),(p+s)/2,y,(t+w)/2,0);};
        E('asphalt',0x34383c,len,.07,r.width,cx,(core?.06:.04)+yo,cz);
        if(r.kind!=='quay')for(const g of[-1,1])E('sidewalk',0x8f9296,len,.05,1.2,cx+px*g*(w2+.6),.11+yo,cz+pz*g*(w2+.6));
        for(const g of[-.14,.14])E('center_yellow',0xf4c430,len,.03,.12,cx+px*g,.14+yo,cz+pz*g);
        for(let t=st/2;t<len;t+=st)for(const g of[-1,1])E('dash',0xf4f1e6,2.4,.03,.16,x1+ux*t+px*g*w2/2,.14+yo,z1+uz*t+pz*g*w2/2);
      }
    }

    for(const a of arcs){
      const N = 24, rpA = rampPlan.get(a.a.r.id), rpB = rampPlan.get(a.b.r.id);
      const aIsSlope = Math.abs(rpA.y2 - rpA.y1) >= 0.05, bIsSlope = Math.abs(rpB.y2 - rpB.y1) >= 0.05;
      const arcY = t => {
        const d = t * a.arcLen;
        if(aIsSlope && !bIsSlope){ const s = a.a.e === 2 ? rpA.L0 - rpA.tr[1] + d : rpA.tr[0] - d; return rpA.evalY(s); }
        if(bIsSlope && !aIsSlope){ const s = a.b.e === 1 ? rpB.tr[0] - (a.arcLen - d) : rpB.L0 - rpB.tr[1] + (a.arcLen - d); return rpB.evalY(s); }
        const y0 = rpA.evalY(a.a.e === 1 ? rpA.tr[0] : rpA.L0 - rpA.tr[1]);
        const y1 = rpB.evalY(a.b.e === 1 ? rpB.tr[0] : rpB.L0 - rpB.tr[1]);
        return y0 + (y1 - y0) * sm(t);
      };
      const frames = [];
      for(let i = 0; i <= N; i++){
        const t = i / N, q = 1 - t;
        const x = q*q*a.p0[0] + 2*q*t*a.c[0] + t*t*a.p1[0], z = q*q*a.p0[1] + 2*q*t*a.c[1] + t*t*a.p1[1];
        const tx = 2*q*(a.c[0] - a.p0[0]) + 2*t*(a.p1[0] - a.c[0]), tz = 2*q*(a.c[1] - a.p0[1]) + 2*t*(a.p1[1] - a.c[1]);
        const tl = Math.hypot(tx, tz) || 1, nx = -tz / tl, nz = tx / tl;
        const yy = arcY(t), w = a.w0 + (a.w1 - a.w0) * t, dH = 0.08 + (a.deckH - 0.08) * sm(yy / 1.4), pS = Math.min(1, Math.max(0, (yy - 0.22) / 0.65));
        frames.push({ x, y: yy + 0.10, z, nx, nz, w, dH, pS });
      }
      a.w = (a.w0 + a.w1) / 2; a.arcY = arcY;
      emitElevatedFrames(frames, false, false);
      const M = frames[N >> 1], under = M.y - a.deckH;
      if(under >= 1.2){
        stats.piers++; stats.pierColumns += 2;
        const ry = -Math.atan2(frames[(N >> 1) + 1].z - frames[(N >> 1) - 1].z, frames[(N >> 1) + 1].x - frames[(N >> 1) - 1].x);
        for(const sg of [-1, 1]){
          push('pier', 0x9aa0a6, new THREE.CylinderGeometry(0.75, 0.9, under + 1, 10), M.x + M.nx*sg*(M.w/2 - 1.1), (under - 1)/2, M.z + M.nz*sg*(M.w/2 - 1.1));
          push('pier', 0x8a9096, new THREE.BoxGeometry(3, 0.6, 3), M.x + M.nx*sg*(M.w/2 - 1.1), 0.1, M.z + M.nz*sg*(M.w/2 - 1.1), ry);
        }
        push('pier', 0x9aa0a6, new THREE.BoxGeometry(1.6, 1.0, M.w - 0.6), M.x, under - 0.5, M.z, ry);
      }
    }

  return { stats, arcs };
}

export function alignAndVerifyModelBBox(THREE, obj, spaceSpec = {}, tol = 0.05) {
  if (!obj || !THREE) return { ok: false, reason: 'missing_object_or_three', tol, maxErr: Infinity };
  obj.updateMatrixWorld(true);
  const box = new THREE.Box3();
  const bv = new THREE.Vector3();
  let hasMesh = false;
  obj.traverse((o) => {
    if (o.isMesh && !o.userData?.isMechaFx && o.material?.blending !== THREE.AdditiveBlending) {
      hasMesh = true;
      box.expandByObject(o);
    }
  });
  if (!hasMesh || box.isEmpty()) {
    obj.traverse((o) => { if (o.isBone) { o.getWorldPosition(bv); box.expandByPoint(bv); } });
  }
  const actualMin = [+box.min.x.toFixed(4), +box.min.y.toFixed(4), +box.min.z.toFixed(4)];
  const actualMax = [+box.max.x.toFixed(4), +box.max.y.toFixed(4), +box.max.z.toFixed(4)];
  const anchor = Array.isArray(spaceSpec.anchor) ? spaceSpec.anchor : [0, 0, 0];
  const baseYOffset = Number(spaceSpec.base_y_offset || 0);
  const dv = Array.isArray(spaceSpec.direction_vector)
    ? spaceSpec.direction_vector
    : (Array.isArray(spaceSpec.direction_vectors) && Array.isArray(spaceSpec.direction_vectors[0])
      ? spaceSpec.direction_vectors[0] : [0, 0, 1]);
  const fLen = Math.hypot(dv[0] || 0, dv[2] || 0) || 1;
  const front = [+(dv[0] / fLen).toFixed(4), 0, +(dv[2] / fLen).toFixed(4)];
  // Right = cross(front, +Y) = (-front.z, 0, front.x)
  const right = [+(-front[2]).toFixed(4), 0, +(front[0]).toFixed(4)];
  const savedMin = Array.isArray(spaceSpec.bbox_min) ? spaceSpec.bbox_min : (spaceSpec.bbox_spec?.min || null);
  const savedMax = Array.isArray(spaceSpec.bbox_max) ? spaceSpec.bbox_max : (spaceSpec.bbox_spec?.max || null);
  let errMin = [0, 0, 0], errMax = [0, 0, 0], errAxis = [0, 0, 0], maxErr = 0;
  let ok = true;
  if (Array.isArray(savedMin) && Array.isArray(savedMax)) {
    errMin = [0, 1, 2].map((i) => +Math.abs(actualMin[i] - savedMin[i]).toFixed(4));
    errMax = [0, 1, 2].map((i) => +Math.abs(actualMax[i] - savedMax[i]).toFixed(4));
    errAxis = [0, 1, 2].map((i) => +Math.max(errMin[i], errMax[i]).toFixed(4));
    maxErr = +Math.max(...errAxis).toFixed(4);
    ok = maxErr <= tol;
  }
  const footAlignErr = +Math.abs(actualMin[1] - (anchor[1] + baseYOffset)).toFixed(4);
  return {
    ok,
    tol,
    maxErr,
    errAxis,
    errMin,
    errMax,
    footAlignErr,
    anchor,
    baseYOffset,
    upAxis: '+Y',
    front,
    right,
    saved: savedMin && savedMax ? { min: savedMin, max: savedMax } : null,
    actual: { min: actualMin, max: actualMax },
    size: [+(actualMax[0] - actualMin[0]).toFixed(4), +(actualMax[1] - actualMin[1]).toFixed(4), +(actualMax[2] - actualMin[2]).toFixed(4)],
  };
}

export function verifyVersionFreeze(prevSpec, nextSpec) {
  const eq = (a, b) => JSON.stringify(a) === JSON.stringify(b);
  const ps = prevSpec?.space || prevSpec?.spatial_spec || {};
  const ns = nextSpec?.space || nextSpec?.spatial_spec || {};
  const codeSame = (prevSpec?.code || prevSpec?.model_code) === (nextSpec?.code || nextSpec?.model_code);
  const anchorSame = eq(ps.anchor, ns.anchor);
  const originSame = eq(ps.origin, ns.origin);
  const dirSame = eq(ps.direction_vectors || ps.direction_vector, ns.direction_vectors || ns.direction_vector);
  const bboxSame = eq(ps.bbox_min || prevSpec?.bbox_spec?.min, ns.bbox_min || nextSpec?.bbox_spec?.min) &&
                   eq(ps.bbox_max || prevSpec?.bbox_spec?.max, ns.bbox_max || nextSpec?.bbox_spec?.max);
  return {
    frozen: codeSame && anchorSame && originSame && dirSame && bboxSame,
    codeSame, anchorSame, originSame, dirSame, bboxSame,
    prevVersion: prevSpec?.version || prevSpec?.model_version || '1.0.0',
    nextVersion: nextSpec?.version || nextSpec?.model_version || '1.0.0',
  };
}

function _canonicalStringify(v) {
  if (v === null || typeof v !== 'object') return JSON.stringify(v);
  if (Array.isArray(v)) return '[' + v.map(_canonicalStringify).join(',') + ']';
  const keys = Object.keys(v).sort();
  return '{' + keys.map((k) => JSON.stringify(k) + ':' + _canonicalStringify(v[k])).join(',') + '}';
}

function _fnv1aHex(str) {
  let h1 = 0x811c9dc5, h2 = 0x01000193;
  for (let i = 0; i < str.length; i++) {
    const c = str.charCodeAt(i);
    h1 ^= c; h1 = Math.imul(h1, 0x01000193) >>> 0;
    h2 ^= (c + i) & 0xff; h2 = Math.imul(h2, 0x01000193) >>> 0;
  }
  return h1.toString(16).padStart(8, '0') + h2.toString(16).padStart(8, '0');
}

export function resolveBuildingModelCode(b) {
  if (b && typeof b.model_code === 'string' && b.model_code.trim()) return b.model_code.trim();
  const tid = Number(b?.template_id || 0);
  if (tid >= 1058 && tid <= 1061) return 'bld_residential_danchi';
  if (tid >= 1063 && tid <= 1067) return 'bld_residential_house';
  if (tid >= 1071 && tid <= 1076) return 'bld_residential_mansion';
  if (tid === 1090) return 'bld_residential_tower';
  if (tid >= 1092 && tid <= 1094) return 'bld_residential_apt';
  if (tid === 1011 || tid === 1051) return 'bld_residential_suburb';
  if ((tid >= 1047 && tid <= 1050) || (tid >= 1084 && tid <= 1086)) return 'bld_mixed_shophouse';
  if ((tid >= 1001 && tid <= 1008) || tid === 1010 || tid === 1055 || tid === 1056 || (tid >= 1068 && tid <= 1070)) return 'bld_commercial_shop';
  if ((tid >= 1044 && tid <= 1046) || (tid >= 1087 && tid <= 1089)) return 'bld_commercial_mall';
  if (tid === 1052 || tid === 1098) return 'bld_commercial_bath';
  if ((tid >= 1039 && tid <= 1043) || (tid >= 1077 && tid <= 1079)) return 'bld_office_tower';
  if (tid === 1009 || tid === 1091) return 'bld_warehouse_port';
  if (tid === 2002) return 'bld_warehouse_redbrick';
  if (tid === 2001) return 'bld_landmark_tower';
  if (tid === 1053 || tid === 1054 || tid === 1057 || tid === 1062 || tid === 1080 || (tid >= 1095 && tid <= 1097)) return 'bld_factory_facility';
  if (tid === 0 || tid === 1) return 'bld_custom_placeholder';
  return 'bld_urban_building';
}

export function createMissingModelFallbackBox(THREE, b) {
  const a = b?.aabb || { min_x: 0, max_x: 8000, min_y: 0, max_y: 8000, min_z: 0, max_z: 8000 };
  const w = Math.max(((a.max_x || 0) - (a.min_x || 0)) / 1000, 1);
  const h = Math.max(((a.max_y || 0) - (a.min_y || 0)) / 1000, 1);
  const d = Math.max(((a.max_z || 0) - (a.min_z || 0)) / 1000, 1);
  const mesh = new THREE.Mesh(
    new THREE.BoxGeometry(w, h, d),
    new THREE.MeshStandardMaterial({ color: 0xb8c7e0, roughness: 0.88, metalness: 0.04 })
  );
  mesh.name = 'fallback_missing_model_' + (b?.id ?? 0);
  mesh.userData.isFallbackBox = true;
  mesh.userData.fallbackTag = 'MISSING_MODEL_BOX';
  mesh.userData.model_code = resolveBuildingModelCode(b);
  return mesh;
}

export const JsdModelRegistry = (() => {
  const builders = new Map();
  const cache = new Map();
  const telemetry = { hits: 0, misses: 0, builds: 0 };

  function register(builderId, fn) {
    builders.set(String(builderId), fn);
  }

  function hashSpec(spec) {
    const builderId = spec?.builder_id || '';
    const version = spec?.version || spec?.model_version || '1.0.0';
    const params = spec?.params || spec?.draw_spec?.params || {};
    return _fnv1aHex(builderId + '|' + version + '|' + _canonicalStringify(params));
  }

  // Built-in viaduct_builder: delegates directly to buildCanonicalRoadNetwork (single source of truth)
  register('viaduct_builder', (spec, { THREE, mergeGeometries }) => {
    const params = spec?.params || spec?.draw_spec?.params || {};
    const segs = Array.isArray(params.segments) ? params.segments : [];
    const roads = segs.map((s, idx) => ({
      id: s.id || (idx + 1),
      kind: s.kind === 'elevated_bridge' ? 'bridge' : (s.kind || 'bridge'),
      x1_mm: Math.round(((s.from || s.start)?.[0] || 0) * 1000),
      y1_mm: Math.round(((s.from || s.start)?.[1] || 0) * 1000),
      z1_mm: Math.round(((s.from || s.start)?.[2] || 0) * 1000),
      x2_mm: Math.round(((s.to || s.end)?.[0] || 0) * 1000),
      y2_mm: Math.round(((s.to || s.end)?.[1] || 0) * 1000),
      z2_mm: Math.round(((s.to || s.end)?.[2] || 0) * 1000),
      width_mm: Math.round((s.width || 9) * 1000),
      deck_h_mm: Math.round((s.deck_h || 1.2) * 1000),
      pier_spacing_mm: Math.round((s.pier_spacing || 18) * 1000),
    }));
    const buckets = new Map();
    const normGeo = (geo) => {
      const g = geo.index ? geo.toNonIndexed() : geo;
      if (!g.attributes.normal) g.computeVertexNormals();
      if (!g.attributes.uv) g.setAttribute('uv', new THREE.Float32BufferAttribute(new Float32Array(g.attributes.position.count * 2), 2));
      for (const k of Object.keys(g.attributes)) if (k !== 'position' && k !== 'normal' && k !== 'uv') g.deleteAttribute(k);
      return g;
    };
    const pushGeo = (key, color, geo, x, y, z, ry = 0, pitch = 0) => {
      const g = normGeo(geo);
      if (pitch) g.rotateZ(pitch);
      if (ry) g.rotateY(ry);
      if (x || y || z) g.translate(x, y, z);
      if (!buckets.has(key)) buckets.set(key, { color, geos: [] });
      buckets.get(key).geos.push(g);
    };
    const stats = { elevated: 0, arcs: 0, piers: 0, pierColumns: 0 };
    buildCanonicalRoadNetwork({ THREE, roads, pushGeo, stats });
    const grp = new THREE.Group();
    grp.name = 'jsd_' + (spec?.code || spec?.model_code || 'viaduct');
    let drawCalls = 0;
    for (const [key, { color, geos }] of buckets.entries()) {
      if (!geos.length) continue;
      const merged = mergeGeometries(geos, false);
      geos.forEach((g) => g.dispose());
      if (!merged) continue;
      const mat = key === 'dash'
        ? new THREE.MeshBasicMaterial({ color })
        : new THREE.MeshStandardMaterial({ color, roughness: key === 'asphalt' ? 0.90 : 0.82, metalness: 0.05 });
      const m = new THREE.Mesh(merged, mat);
      m.name = 'jsd_' + key;
      grp.add(m);
      drawCalls++;
    }
    grp.userData.jsdStats = { ...stats, drawCalls };
    return grp;
  });


  // Built-in kunlun_palace_builder: canonical bbox-verified placeholder/deck for bld_kunlun_palace .jsd
  register('kunlun_palace_builder', (spec, { THREE }) => {
    const sp = spec?.space || spec?.spatial_spec || {};
    const bmin = sp.bbox_min || spec?.bbox_spec?.min || [144, 118, 262];
    const bmax = sp.bbox_max || spec?.bbox_spec?.max || [192, 165, 310];
    const w = bmax[0] - bmin[0], h = bmax[1] - bmin[1], d = bmax[2] - bmin[2];
    const cx = (bmin[0] + bmax[0]) * 0.5, cy = (bmin[1] + bmax[1]) * 0.5, cz = (bmin[2] + bmax[2]) * 0.5;
    const grp = new THREE.Group();
    grp.name = 'jsd_' + (spec?.code || spec?.model_code || 'bld_kunlun_palace');
    const deck = new THREE.Mesh(
      new THREE.BoxGeometry(w, h, d),
      new THREE.MeshStandardMaterial({ color: 0x3b82f6, roughness: 0.6, metalness: 0.2, transparent: true, opacity: 0.15 })
    );
    deck.position.set(cx, cy, cz);
    deck.name = 'jsd_kunlun_bounds';
    grp.add(deck);
    return grp;
  });

  function build(spec, deps) {
    const builderId = spec?.builder_id;
    const fn = builders.get(builderId);
    if (!fn) throw new Error('Unknown JSD builder_id: ' + builderId);
    const hash = hashSpec(spec);
    let cacheHit = false;
    let template = cache.get(hash);
    if (template) {
      telemetry.hits++;
      cacheHit = true;
    } else {
      telemetry.misses++;
      telemetry.builds++;
      template = fn(spec, deps);
      cache.set(hash, template);
    }
    const inst = template.clone(true);
    const spaceSpec = { ...(spec?.space || spec?.spatial_spec || {}), bbox_spec: spec?.bbox_spec };
    const verify = alignAndVerifyModelBBox(deps.THREE, inst, spaceSpec, spec?.bbox_spec?.tol_m ?? 0.05);
    inst.userData.jsdMeta = { code: spec?.code || spec?.model_code, builder_id: builderId, version: spec?.version || spec?.model_version || '1.0.0', hash, cacheHit, verify };
    return { object: inst, hash, cacheHit, verify };
  }

  async function loadUnifiedModel(spec, deps) {
    const fmt = spec?.type || spec?.model_format || (spec?.jsd_path || spec?.builder_id ? 'jsd' : 'glb');
    if (fmt === 'jsd') return { format: 'jsd', ...build(spec, deps) };
    if (fmt === 'glb') {
      const url = spec?.resource_manifest?.glb || spec?.model_asset || spec?.url;
      const gltf = await deps.gltfLoader.loadAsync(url);
      return { format: 'glb', object: gltf.scene, animations: gltf.animations || [], gltf };
    }
    return { format: fmt, spec };
  }

  return { register, has: (id) => builders.has(id), hashSpec, build, loadUnifiedModel, stats: () => ({ ...telemetry, cacheSize: cache.size, builders: [...builders.keys()] }), clearCache: () => cache.clear() };
})();

// ============================================================================
// R8+R9: LoL/HoK 英雄展台转盘 + 28动作骨骼重定向(GLB/JSD分轨) + 10道具 + 手骨武器挂点（全页单源复用）
// ============================================================================
export const CANONICAL_28_STATES = Object.freeze([
  { state: 'idle',     label: '待机' }, { state: 'walk',     label: '走' },
  { state: 'run',      label: '跑' },   { state: 'sprint',   label: '冲刺' },
  { state: 'jump',     label: '跳跃' }, { state: 'fall',     label: '下落' },
  { state: 'land',     label: '落地' }, { state: 'crouch',   label: '下蹲' },
  { state: 'roll',     label: '翻滚' }, { state: 'attack',   label: '挥剑' },
  { state: 'attack2',  label: '连击' }, { state: 'block',    label: '格挡' },
  { state: 'shoot',    label: '射击' }, { state: 'cast',     label: '施法' },
  { state: 'hit',      label: '受击' }, { state: 'death',    label: '死亡' },
  { state: 'climb',    label: '攀爬' }, { state: 'ladder',   label: '爬梯' },
  { state: 'fly',      label: '飞行' }, { state: 'swim',     label: '游泳' },
  { state: 'ride',     label: '骑乘' }, { state: 'sit',      label: '坐下' },
  { state: 'meditate', label: '打坐' }, { state: 'wave',     label: '挥手' },
  { state: 'dance',    label: '跳舞' }, { state: 'pickup',   label: '拾取' },
  { state: 'push',     label: '推' },   { state: 'door',     label: '开门' },
]);

export const CANONICAL_9_STATES = Object.freeze(
  CANONICAL_28_STATES.filter(s => ['idle','walk','run','attack','hit','death','climb','ladder','fly'].includes(s.state))
);

// 每模型规划挂载清单（与后端 model_animation_mounts 正本一致）
export const MODEL_MOUNT_PLANS = Object.freeze({
  soldier:      ['idle','walk','run','sprint','jump','fall','land','crouch','roll','attack','attack2','block','shoot','hit','death','climb','ladder','swim','pickup','push','door','wave'],
  ranger:       ['idle','walk','run','sprint','jump','fall','land','crouch','roll','attack','attack2','block','shoot','hit','death','climb','ladder','meditate','wave'],
  robert:       ['idle','walk','run','jump','fall','land','crouch','hit','death','climb','ladder','swim','ride','sit','wave','dance','pickup','push','door'],
  yuki:         ['idle','walk','run','jump','fall','land','crouch','block','cast','hit','death','climb','ladder','sit','meditate','wave','pickup','door'],
  sky_flyer:    ['idle','walk','run','jump','fall','land','attack','attack2','block','shoot','cast','hit','death','fly'],
  runner_woman: ['idle','walk','run','sprint','jump','fall','land','crouch','roll','hit','death','climb','ladder','swim','sit','wave','dance'],
  pet_001:      ['idle','walk','run','jump','hit'],
});

export const DEFAULT_HUMANOID_MOUNTS = Object.freeze([
  { state:'idle',     anim_code:'anim_idle',         name:'待机', mount_type:'skeletal_glb', clip_source:'models/char_hero_soldier.glb', clip_name:'Idle',           duration:2.4,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'walk',     anim_code:'anim_walk',         name:'走',   mount_type:'skeletal_glb', clip_source:'models/char_hero_soldier.glb', clip_name:'Walk',           duration:1.0,   loop:true,  speed_scale:1.0, stride:1.19, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'run',      anim_code:'anim_run',          name:'跑',   mount_type:'skeletal_glb', clip_source:'models/char_hero_soldier.glb', clip_name:'Run',            duration:0.72,  loop:true,  speed_scale:1.0, stride:2.28, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'sprint',   anim_code:'anim_sprint',       name:'冲刺', mount_type:'skeletal_glb', clip_source:'models/anim_ual2.json',        clip_name:'SprintUAL',      duration:0.62,  loop:true,  speed_scale:1.08,stride:3.05, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'jump',     anim_code:'anim_jump',         name:'跳跃', mount_type:'skeletal_glb', clip_source:'models/anim_ual2.json',        clip_name:'JumpStartUAL',   duration:0.52,  loop:false, speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'fall',     anim_code:'anim_fall',         name:'下落', mount_type:'skeletal_glb', clip_source:'models/anim_ual2.json',        clip_name:'JumpLoopUAL',    duration:0.70,  loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'land',     anim_code:'anim_land',         name:'落地', mount_type:'skeletal_glb', clip_source:'models/anim_ual2.json',        clip_name:'JumpLandUAL',    duration:0.45,  loop:false, speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'crouch',   anim_code:'anim_crouch',       name:'下蹲', mount_type:'skeletal_glb', clip_source:'procedural:humanoid_crouch',   clip_name:'Crouch',         duration:1.4,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'roll',     anim_code:'anim_roll',         name:'翻滚', mount_type:'skeletal_glb', clip_source:'models/anim_ual2.json',        clip_name:'RollUAL',        duration:0.85,  loop:false, speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'attack',   anim_code:'anim_attack_sword', name:'挥剑', mount_type:'skeletal_glb', clip_source:'models/anim_ual.json',         clip_name:'Attack',         duration:0.833, loop:false, speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'attack2',  anim_code:'anim_attack2',      name:'连击', mount_type:'skeletal_glb', clip_source:'models/anim_ual.json',         clip_name:'Attack2',        duration:0.95,  loop:false, speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'block',    anim_code:'anim_block',        name:'格挡', mount_type:'skeletal_glb', clip_source:'models/anim_ual.json',         clip_name:'Block',          duration:0.80,  loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'shoot',    anim_code:'anim_shoot_bow',    name:'射击', mount_type:'skeletal_glb', clip_source:'procedural:humanoid_shoot_bow', clip_name:'ShootBow',       duration:1.25,  loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'shoot', weapon_prop:'bow', weapon_bone:'Hand_L' },
  { state:'cast',     anim_code:'anim_cast',         name:'施法', mount_type:'skeletal_glb', clip_source:'procedural:humanoid_cast',     clip_name:'Cast',           duration:1.4,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'hit',      anim_code:'anim_hit',          name:'受击', mount_type:'skeletal_glb', clip_source:'models/anim_ual2.json',        clip_name:'HitChestUAL',    duration:0.567, loop:false, speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'death',    anim_code:'anim_death',        name:'死亡', mount_type:'skeletal_glb', clip_source:'models/anim_ual2.json',        clip_name:'DeathUAL',       duration:1.3,   loop:false, speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'climb',    anim_code:'anim_climb',        name:'攀爬', mount_type:'skeletal_glb', clip_source:'models/anim_ladder.json',      clip_name:'ClimbUpUAL',     duration:1.1,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'climb', weapon_prop:'', weapon_bone:'' },
  { state:'ladder',   anim_code:'anim_ladder',       name:'爬梯', mount_type:'skeletal_glb', clip_source:'models/anim_ladder.json',      clip_name:'LadderClimbCMU', duration:1.2,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'ladder', weapon_prop:'', weapon_bone:'' },
  { state:'fly',      anim_code:'anim_fly',          name:'飞行', mount_type:'skeletal_glb', clip_source:'procedural:humanoid_fly',      clip_name:'Fly',            duration:1.6,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'swim',     anim_code:'anim_swim',         name:'游泳', mount_type:'skeletal_glb', clip_source:'procedural:humanoid_swim',     clip_name:'Swim',           duration:1.4,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'swim', weapon_prop:'', weapon_bone:'' },
  { state:'ride',     anim_code:'anim_ride',         name:'骑乘', mount_type:'skeletal_glb', clip_source:'models/anim_ual2.json',        clip_name:'DriveUAL',       duration:1.2,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'ride', weapon_prop:'', weapon_bone:'' },
  { state:'sit',      anim_code:'anim_sit',          name:'坐下', mount_type:'skeletal_glb', clip_source:'models/anim_ual2.json',        clip_name:'SitIdleUAL',     duration:1.8,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'sit', weapon_prop:'', weapon_bone:'' },
  { state:'meditate', anim_code:'anim_meditate',     name:'打坐', mount_type:'skeletal_glb', clip_source:'procedural:humanoid_meditate', clip_name:'Meditate',       duration:2.2,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'meditate', weapon_prop:'', weapon_bone:'' },
  { state:'wave',     anim_code:'anim_wave',         name:'挥手', mount_type:'skeletal_glb', clip_source:'procedural:humanoid_wave',     clip_name:'Wave',           duration:1.2,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'dance',    anim_code:'anim_dance',        name:'跳舞', mount_type:'skeletal_glb', clip_source:'procedural:humanoid_dance',    clip_name:'Dance',          duration:1.6,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'', weapon_prop:'', weapon_bone:'' },
  { state:'pickup',   anim_code:'anim_pickup',       name:'拾取', mount_type:'skeletal_glb', clip_source:'procedural:humanoid_pickup',   clip_name:'Pickup',         duration:1.1,   loop:false, speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'pickup', weapon_prop:'', weapon_bone:'' },
  { state:'push',     anim_code:'anim_push',         name:'推',   mount_type:'skeletal_glb', clip_source:'procedural:humanoid_push',     clip_name:'Push',           duration:1.2,   loop:true,  speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'push', weapon_prop:'', weapon_bone:'' },
  { state:'door',     anim_code:'anim_door',         name:'开门', mount_type:'skeletal_glb', clip_source:'procedural:humanoid_door',     clip_name:'Door',           duration:1.1,   loop:false, speed_scale:1.0, priority:10, skeleton_type:'humanoid_17', retarget_profile:'auto', prop_code:'door', weapon_prop:'', weapon_bone:'' },
]);

export function resolveStride(m,st,h=1.72){const s=+m?.stride;return s>0.05?s:Math.max(0.4,(+h||1.72)*(st==='sprint'?1.77:st==='run'?1.33:0.69));}
export function calcLocomotionCadence(v,sd,dur=1,mx=2.4){const sp=Math.max(0,+v||0);if(sp<0.05)return{moving:false,cadence:0,timeScale:0};const c=sp/Math.max(0.05,+sd||1.19);return{moving:true,cadence:c,timeScale:Math.min(mx,Math.max(0.15,c*(+dur||1)))};}
const HUMANOID_BONE_ALIASES = Object.freeze({
  hips:        ['hips', 'pelvis', 'root', 'mixamorig:hips', 'mixamorighips'],
  spine:       ['spine', 'spine01', 'mixamorig:spine', 'mixamorigspine'],
  chest:       ['chest', 'spine2', 'spine1', 'spine02', 'spine03', 'upperchest', 'mixamorig:spine2', 'mixamorigspine2'],
  neck:        ['neck', 'neck01', 'mixamorig:neck', 'mixamorigneck'],
  head:        ['head', 'mixamorig:head', 'mixamorighead'],
  upperarm_l:  ['upperarm_l', 'leftarm', 'upper_arm.l', 'upperarml', 'l_upperarm', 'mixamorig:leftarm', 'mixamorigleftarm'],
  lowerarm_l:  ['lowerarm_l', 'leftforearm', 'forearm.l', 'lowerarml', 'l_forearm', 'mixamorig:leftforearm', 'mixamorigleftforearm'],
  hand_l:      ['hand_l', 'lefthand', 'hand.l', 'handl', 'l_hand', 'mixamorig:lefthand', 'mixamoriglefthand'],
  upperarm_r:  ['upperarm_r', 'rightarm', 'upper_arm.r', 'upperarmr', 'r_upperarm', 'mixamorig:rightarm', 'mixamorigrightarm'],
  lowerarm_r:  ['lowerarm_r', 'rightforearm', 'forearm.r', 'lowerarmr', 'r_forearm', 'mixamorig:rightforearm', 'mixamorigrightforearm'],
  hand_r:      ['hand_r', 'righthand', 'hand.r', 'handr', 'r_hand', 'mixamorig:righthand', 'mixamorigrighthand'],
  upperleg_l:  ['upperleg_l', 'leftupleg', 'thigh.l', 'thighl', 'upperlegl', 'mixamorig:leftupleg', 'mixamorigleftupleg'],
  lowerleg_l:  ['lowerleg_l', 'leftleg', 'shin.l', 'calfl', 'lowerlegl', 'mixamorig:leftleg', 'mixamorigleftleg'],
  foot_l:      ['foot_l', 'leftfoot', 'foot.l', 'footl', 'mixamorig:leftfoot', 'mixamorigleftfoot'],
  upperleg_r:  ['upperleg_r', 'rightupleg', 'thigh.r', 'thighr', 'upperlegr', 'mixamorig:rightupleg', 'mixamorigrightupleg'],
  lowerleg_r:  ['lowerleg_r', 'rightleg', 'shin.r', 'calfr', 'lowerlegr', 'mixamorig:rightleg', 'mixamorigrightleg'],
  foot_r:      ['foot_r', 'rightfoot', 'foot.r', 'footr', 'mixamorig:rightfoot', 'mixamorigrightfoot'],
});

const _normBoneKey = (n) => String(n || '').replace(/.*mixamorig:?/i, '').toLowerCase().replace(/[^a-z0-9_.]/g, '');

export function inspectHumanoidSkeleton(targetRoot) {
  const byExact = new Map();
  const byNorm = new Map();
  const bones = [];
  targetRoot.traverse((o) => {
    if (!o.isBone) return;
    bones.push(o);
    byExact.set(o.name, o);
    byNorm.set(_normBoneKey(o.name), o);
    byNorm.set(_normBoneKey(o.name).replace(/[^a-z0-9]/g, ''), o);
  });
  const canonical = {};
  for (const [canon, aliases] of Object.entries(HUMANOID_BONE_ALIASES)) {
    for (const a of aliases) {
      const hit = byNorm.get(a) || byNorm.get(a.replace(/[^a-z0-9]/g, ''));
      if (hit) { canonical[canon] = hit; break; }
    }
  }
  const isPolyfork = !!(byExact.has('LeftArm') && byExact.has('LeftUpLeg') && byExact.has('Spine2'));
  let armDownRadL = 0, armDownRadR = 0;
  const uaL = canonical.upperarm_l, laL = canonical.lowerarm_l;
  if (uaL && laL && laL.parent === uaL) {
    const aL = Math.atan2(laL.position.y, Math.max(Math.abs(laL.position.x), 1e-4));
    if (aL > -0.35) armDownRadL = -0.872 - aL;
  }
  const uaR = canonical.upperarm_r, laR = canonical.lowerarm_r;
  if (uaR && laR && laR.parent === uaR) {
    const aR = Math.atan2(laR.position.y, Math.max(Math.abs(laR.position.x), 1e-4));
    if (aR > -0.35) armDownRadR = 0.872 + aR;
  }
  const hipsY = canonical.hips ? canonical.hips.position.y : 0.95;
  return { bones, byExact, byNorm, canonical, isPolyfork, armDownRadL, armDownRadR, hipsY };
}

function _mapSrcBoneToCanonical(srcBoneName) {
  const k = _normBoneKey(srcBoneName);
  const kFlat = k.replace(/[^a-z0-9]/g, '');
  for (const [canon, aliases] of Object.entries(HUMANOID_BONE_ALIASES)) {
    for (const a of aliases) {
      if (k === a || kFlat === a.replace(/[^a-z0-9]/g, '')) return canon;
    }
  }
  return null;
}

export function retargetHumanoidClip(THREE, srcClip, targetRoot, opts = {}) {
  if (!srcClip || !targetRoot) return null;
  const skel = opts.skelInfo || inspectHumanoidSkeleton(targetRoot);
  const profile = opts.retargetProfile || 'auto';
  const applyArmDelta = profile === 'polyfork_tpose_to_apose' || (profile === 'auto' && (Math.abs(skel.armDownRadL) > 0.1 || Math.abs(skel.armDownRadR) > 0.1));
  const qOffL = new THREE.Quaternion().setFromAxisAngle(new THREE.Vector3(0, 0, 1), skel.armDownRadL || -0.872);
  const qOffR = new THREE.Quaternion().setFromAxisAngle(new THREE.Vector3(0, 0, 1), skel.armDownRadR || 0.872);
  const qTmp = new THREE.Quaternion(), qOut = new THREE.Quaternion();
  const hipsRatio = skel.hipsY > 0.1 ? (skel.hipsY / 0.977) : 1.0;

  const newTracks = [];
  const seen = new Set();
  for (const tr of srcClip.tracks) {
    const dot = tr.name.lastIndexOf('.');
    if (dot < 0) continue;
    const rawBone = tr.name.slice(0, dot);
    const prop = tr.name.slice(dot + 1);
    if (prop !== 'quaternion' && prop !== 'position') continue;
    const canon = _mapSrcBoneToCanonical(rawBone);
    const dstBone = (canon && skel.canonical[canon]) || skel.byExact.get(rawBone) || skel.byNorm.get(_normBoneKey(rawBone));
    if (!dstBone) continue;
    const trackKey = dstBone.name + '.' + prop;
    if (seen.has(trackKey)) continue;
    seen.add(trackKey);

    if (prop === 'position') {
      if (canon !== 'hips') continue;
      const srcV = tr.values;
      const outV = new Float32Array(srcV.length);
      for (let i = 0; i < srcV.length; i += 3) {
        outV[i] = 0; outV[i + 1] = srcV[i + 1] * hipsRatio; outV[i + 2] = 0;
      }
      newTracks.push(new THREE.VectorKeyframeTrack(trackKey, tr.times.slice(), outV));
    } else if (prop === 'quaternion') {
      const srcV = tr.values;
      const outV = new Float32Array(srcV.length);
      const isLeftArm = applyArmDelta && canon === 'upperarm_l';
      const isRightArm = applyArmDelta && canon === 'upperarm_r';
      for (let i = 0; i < srcV.length; i += 4) {
        qTmp.set(srcV[i], srcV[i + 1], srcV[i + 2], srcV[i + 3]).normalize();
        if (isLeftArm) qOut.copy(qTmp).multiply(qOffL);
        else if (isRightArm) qOut.copy(qTmp).multiply(qOffR);
        else qOut.copy(qTmp);
        outV[i] = qOut.x; outV[i + 1] = qOut.y; outV[i + 2] = qOut.z; outV[i + 3] = qOut.w;
      }
      newTracks.push(new THREE.QuaternionKeyframeTrack(trackKey, tr.times.slice(), outV));
    }
  }
  if (!newTracks.length) return null;
  return new THREE.AnimationClip(opts.clipName || srcClip.name, srcClip.duration, newTracks);
}

// 通用人形程序化关键帧合成器（覆盖其余 10 态 + 持枪射击，自动兼容 humanoid_17 与 polyfork_31）
export function buildProceduralHumanoidClip(THREE, targetRoot, kind) {
  const skel = inspectHumanoidSkeleton(targetRoot);
  if (!skel.bones.length) return null;
  const k = String(kind || 'fly').replace(/^procedural:humanoid_/, '').toLowerCase();
  const PRESETS = {
    fly:       { dur:1.6, dy:[0.12,0.18,0.12,0.08,0.12], hips:[[0.22,0,0],[0.25,0,0],[0.22,0,0],[0.19,0,0],[0.22,0,0]], spine:[[-0.08,0,0],[-0.05,0,0],[-0.08,0,0],[-0.11,0,0],[-0.08,0,0]], head:[[-0.18,0,0],[-0.16,0,0],[-0.18,0,0],[-0.20,0,0],[-0.18,0,0]], upperarm_l:[[0.35,0,-0.25],[0.42,0,-0.32],[0.35,0,-0.25],[0.28,0,-0.20],[0.35,0,-0.25]], upperarm_r:[[0.35,0,0.25],[0.42,0,0.32],[0.35,0,0.25],[0.28,0,0.20],[0.35,0,0.25]], upperleg_l:[[0.32,0,0],[0.38,0,0],[0.32,0,0],[0.28,0,0],[0.32,0,0]], lowerleg_l:[[-0.58,0,0],[-0.66,0,0],[-0.58,0,0],[-0.52,0,0],[-0.58,0,0]], upperleg_r:[[0.14,0,0],[0.18,0,0],[0.14,0,0],[0.10,0,0],[0.14,0,0]], lowerleg_r:[[-0.28,0,0],[-0.34,0,0],[-0.28,0,0],[-0.24,0,0],[-0.28,0,0]] },
    crouch:    { dur:1.4, dy:[-0.28,-0.30,-0.28,-0.26,-0.28], hips:[[0.24,0,0],[0.26,0,0],[0.24,0,0],[0.22,0,0],[0.24,0,0]], upperleg_l:[[-0.95,0,0],[-1.0,0,0],[-0.95,0,0],[-0.90,0,0],[-0.95,0,0]], lowerleg_l:[[1.45,0,0],[1.52,0,0],[1.45,0,0],[1.38,0,0],[1.45,0,0]], upperleg_r:[[-0.95,0,0],[-1.0,0,0],[-0.95,0,0],[-0.90,0,0],[-0.95,0,0]], lowerleg_r:[[1.45,0,0],[1.52,0,0],[1.45,0,0],[1.38,0,0],[1.45,0,0]], upperarm_l:[[-0.35,0,0.18],[-0.38,0,0.20],[-0.35,0,0.18],[-0.32,0,0.16],[-0.35,0,0.18]], upperarm_r:[[-0.35,0,-0.18],[-0.38,0,-0.20],[-0.35,0,-0.18],[-0.32,0,-0.16],[-0.35,0,-0.18]] },
    shoot_gun: { dur:0.9, dy:[-0.04,-0.04,-0.05,-0.04,-0.04], hips:[[0.05,-0.35,0],[0.05,-0.35,0],[0.02,-0.35,0],[0.05,-0.35,0],[0.05,-0.35,0]], spine:[[0.04,0.22,0],[0.04,0.22,0],[-0.02,0.22,0],[0.04,0.22,0],[0.04,0.22,0]], head:[[0,0.14,0],[0,0.14,0],[0,0.14,0],[0,0.14,0],[0,0.14,0]], upperarm_r:[[-1.25,-0.12,0.08],[-1.25,-0.12,0.08],[-1.36,-0.12,0.10],[-1.25,-0.12,0.08],[-1.25,-0.12,0.08]], lowerarm_r:[[-0.22,0,0],[-0.22,0,0],[-0.34,0,0],[-0.22,0,0],[-0.22,0,0]], upperarm_l:[[-1.12,0.38,-0.12],[-1.12,0.38,-0.12],[-1.20,0.38,-0.12],[-1.12,0.38,-0.12],[-1.12,0.38,-0.12]], lowerarm_l:[[-0.55,0.25,0],[-0.55,0.25,0],[-0.62,0.25,0],[-0.55,0.25,0],[-0.55,0.25,0]], upperleg_l:[[-0.18,0,0],[-0.18,0,0],[-0.18,0,0],[-0.18,0,0],[-0.18,0,0]], upperleg_r:[[0.20,0,0],[0.20,0,0],[0.20,0,0],[0.20,0,0],[0.20,0,0]] },
    shoot_bow: { dur:1.25, dy:[-0.03,-0.04,-0.04,-0.03,-0.03], hips:[[0.03,0.42,0],[0.03,0.45,0],[0.03,0.45,0],[0.02,0.40,0],[0.03,0.42,0]], spine:[[0.02,0.22,0],[0.02,0.26,0],[0.02,0.26,0],[0.01,0.20,0],[0.02,0.22,0]], head:[[0,-0.52,0],[0,-0.55,0],[0,-0.55,0],[0,-0.50,0],[0,-0.52,0]], upperarm_l:[[-1.42,0.18,0.10],[-1.46,0.18,0.10],[-1.46,0.18,0.10],[-1.38,0.18,0.10],[-1.42,0.18,0.10]], lowerarm_l:[[-0.12,0,0],[-0.08,0,0],[-0.08,0,0],[-0.14,0,0],[-0.12,0,0]], upperarm_r:[[-1.22,-0.32,0.25],[-1.35,-0.58,0.48],[-1.38,-0.62,0.52],[-1.15,-0.25,0.20],[-1.22,-0.32,0.25]], lowerarm_r:[[-0.65,0.22,0],[-1.22,0.45,0],[-1.28,0.48,0],[-0.52,0.18,0],[-0.65,0.22,0]], upperleg_l:[[-0.16,0,0],[-0.16,0,0],[-0.16,0,0],[-0.16,0,0],[-0.16,0,0]], upperleg_r:[[0.18,0,0],[0.18,0,0],[0.18,0,0],[0.18,0,0],[0.18,0,0]] },
    cast:      { dur:1.4, dy:[0,0.03,0.05,0.02,0], spine:[[-0.08,0,0],[-0.14,0,0],[0.12,0,0],[0.04,0,0],[-0.08,0,0]], upperarm_l:[[-1.4,0.3,-0.4],[-2.1,0.2,-0.6],[-1.3,-0.1,0.1],[-1.4,0.2,-0.3],[-1.4,0.3,-0.4]], upperarm_r:[[-1.4,-0.3,0.4],[-2.1,-0.2,0.6],[-1.3,0.1,-0.1],[-1.4,-0.2,0.3],[-1.4,-0.3,0.4]], lowerarm_l:[[-0.5,0,0],[-0.3,0,0],[-0.1,0,0],[-0.4,0,0],[-0.5,0,0]], lowerarm_r:[[-0.5,0,0],[-0.3,0,0],[-0.1,0,0],[-0.4,0,0],[-0.5,0,0]] },
    swim:      { dur:1.4, dy:[-0.25,-0.22,-0.25,-0.28,-0.25], hips:[[1.25,0,0],[1.22,0.12,0],[1.25,0,0],[1.22,-0.12,0],[1.25,0,0]], head:[[-0.65,0,0],[-0.65,-0.15,0],[-0.65,0,0],[-0.65,0.15,0],[-0.65,0,0]], upperarm_l:[[-2.3,0,-0.2],[-0.6,0,-0.4],[0.5,0,-0.2],[-1.5,0,-0.3],[-2.3,0,-0.2]], upperarm_r:[[0.5,0,0.2],[-1.5,0,0.3],[-2.3,0,0.2],[-0.6,0,0.4],[0.5,0,0.2]], upperleg_l:[[0.25,0,0],[-0.25,0,0],[0.25,0,0],[-0.25,0,0],[0.25,0,0]], upperleg_r:[[-0.25,0,0],[0.25,0,0],[-0.25,0,0],[0.25,0,0],[-0.25,0,0]] },
    meditate:  { dur:2.2, dy:[-0.58,-0.56,-0.58,-0.60,-0.58], hips:[[0.02,0,0],[0.0,0,0],[0.02,0,0],[0.03,0,0],[0.02,0,0]], spine:[[0.04,0,0],[0.01,0,0],[0.04,0,0],[0.06,0,0],[0.04,0,0]], upperleg_l:[[-1.32,0.68,0.42],[-1.32,0.68,0.42],[-1.32,0.68,0.42],[-1.32,0.68,0.42],[-1.32,0.68,0.42]], lowerleg_l:[[2.05,0,0],[2.05,0,0],[2.05,0,0],[2.05,0,0],[2.05,0,0]], upperleg_r:[[-1.32,-0.68,-0.42],[-1.32,-0.68,-0.42],[-1.32,-0.68,-0.42],[-1.32,-0.68,-0.42],[-1.32,-0.68,-0.42]], lowerleg_r:[[2.05,0,0],[2.05,0,0],[2.05,0,0],[2.05,0,0],[2.05,0,0]], upperarm_l:[[-0.42,0.28,0.22],[-0.40,0.28,0.22],[-0.42,0.28,0.22],[-0.44,0.28,0.22],[-0.42,0.28,0.22]], lowerarm_l:[[-0.95,0.42,0],[-0.95,0.42,0],[-0.95,0.42,0],[-0.95,0.42,0],[-0.95,0.42,0]], upperarm_r:[[-0.42,-0.28,-0.22],[-0.40,-0.28,-0.22],[-0.42,-0.28,-0.22],[-0.44,-0.28,-0.22],[-0.42,-0.28,-0.22]], lowerarm_r:[[-0.95,-0.42,0],[-0.95,-0.42,0],[-0.95,-0.42,0],[-0.95,-0.42,0],[-0.95,-0.42,0]] },
    wave:      { dur:1.2, dy:[0,0.01,0,0.01,0], spine:[[0,0,-0.04],[0,0,-0.07],[0,0,-0.04],[0,0,-0.07],[0,0,-0.04]], upperarm_r:[[-2.35,0,0.42],[-2.35,0,0.72],[-2.35,0,0.32],[-2.35,0,0.72],[-2.35,0,0.42]], lowerarm_r:[[0,0,0.35],[0,0,-0.25],[0,0,0.35],[0,0,-0.25],[0,0,0.35]] },
    dance:     { dur:1.6, dy:[0,-0.07,0,-0.07,0], hips:[[0,0.22,0.08],[0,-0.22,-0.08],[0,0.22,0.08],[0,-0.22,-0.08],[0,0.22,0.08]], upperarm_l:[[-1.6,0,-0.45],[-0.5,0,-0.25],[-1.6,0,-0.45],[-0.5,0,-0.25],[-1.6,0,-0.45]], upperarm_r:[[-0.5,0,0.25],[-1.6,0,0.45],[-0.5,0,0.25],[-1.6,0,0.45],[-0.5,0,0.25]], upperleg_l:[[-0.22,0,0],[0.08,0,0],[-0.22,0,0],[0.08,0,0],[-0.22,0,0]], upperleg_r:[[0.08,0,0],[-0.22,0,0],[0.08,0,0],[-0.22,0,0],[0.08,0,0]] },
    pickup:    { dur:1.1, dy:[0,-0.26,-0.32,-0.12,0], hips:[[0,0,0],[0.55,0,0],[0.68,0,0],[0.25,0,0],[0,0,0]], upperleg_l:[[0,0,0],[-0.75,0,0],[-0.88,0,0],[-0.3,0,0],[0,0,0]], lowerleg_l:[[0,0,0],[1.15,0,0],[1.35,0,0],[0.45,0,0],[0,0,0]], upperleg_r:[[0,0,0],[-0.6,0,0],[-0.72,0,0],[-0.25,0,0],[0,0,0]], lowerleg_r:[[0,0,0],[0.95,0,0],[1.15,0,0],[0.38,0,0],[0,0,0]], upperarm_r:[[0,0,0],[-1.05,0,0],[-1.28,0,0],[-0.55,0,0],[0,0,0]] },
    push:      { dur:1.2, dy:[-0.08,-0.10,-0.08,-0.10,-0.08], hips:[[0.26,0,0],[0.32,0,0],[0.26,0,0],[0.32,0,0],[0.26,0,0]], upperarm_l:[[-1.25,0.12,0],[-1.38,0.12,0],[-1.25,0.12,0],[-1.38,0.12,0],[-1.25,0.12,0]], upperarm_r:[[-1.25,-0.12,0],[-1.38,-0.12,0],[-1.25,-0.12,0],[-1.38,-0.12,0],[-1.25,-0.12,0]], upperleg_l:[[-0.42,0,0],[0.15,0,0],[-0.42,0,0],[0.15,0,0],[-0.42,0,0]], upperleg_r:[[0.25,0,0],[-0.35,0,0],[0.25,0,0],[-0.35,0,0],[0.25,0,0]] },
    door:      { dur:1.1, dy:[0,-0.02,-0.02,-0.01,0], spine:[[0,0,0],[0,-0.15,0],[0,0.22,0],[0,0.10,0],[0,0,0]], upperarm_r:[[0,0,0],[-1.08,-0.12,0],[-1.18,0.32,0],[-0.55,0.15,0],[0,0,0]], lowerarm_r:[[0,0,0],[-0.42,0,0],[-0.25,0,0],[-0.20,0,0],[0,0,0]] },
  };
  const cfg = PRESETS[k] || PRESETS.fly;
  const times = [0, cfg.dur * 0.25, cfg.dur * 0.5, cfg.dur * 0.75, cfg.dur];
  const tracks = [];
  if (skel.canonical.hips && cfg.dy) {
    const pos = [];
    for (const d of cfg.dy) pos.push(0, Math.max(0.22, skel.hipsY + d), 0);
    tracks.push(new THREE.VectorKeyframeTrack(skel.canonical.hips.name + '.position', times, pos));
  }
  const e = new THREE.Euler(0, 0, 0, 'XYZ');
  const q = new THREE.Quaternion();
  const offL = Math.abs(skel.armDownRadL) > 0.1 ? new THREE.Quaternion().setFromAxisAngle(new THREE.Vector3(0, 0, 1), skel.armDownRadL) : null;
  const offR = Math.abs(skel.armDownRadR) > 0.1 ? new THREE.Quaternion().setFromAxisAngle(new THREE.Vector3(0, 0, 1), skel.armDownRadR) : null;
  for (const [canon, eulers] of Object.entries(cfg)) {
    if (canon === 'dur' || canon === 'dy') continue;
    const b = skel.canonical[canon];
    if (!b) continue;
    const vals = [];
    for (const [rx, ry, rz] of eulers) {
      e.set(rx, ry, rz); q.setFromEuler(e);
      if (canon === 'upperarm_l' && offL) q.multiply(offL);
      if (canon === 'upperarm_r' && offR) q.multiply(offR);
      vals.push(q.x, q.y, q.z, q.w);
    }
    tracks.push(new THREE.QuaternionKeyframeTrack(b.name + '.quaternion', times, vals));
  }
  return tracks.length ? new THREE.AnimationClip(k, cfg.dur, tracks) : null;
}

export function buildProceduralFlyClip(THREE, targetRoot) {
  return buildProceduralHumanoidClip(THREE, targetRoot, 'fly');
}

function _clipFromJsonPack(THREE, jsonData, clipName) {
  if (!jsonData) return null;
  const bucket = jsonData.soldier || jsonData.ranger || jsonData;
  const raw = bucket[clipName] || Object.entries(bucket).find(([k]) => k.toLowerCase() === String(clipName).toLowerCase())?.[1];
  if (!raw) return null;
  const tracks = [];
  if (Array.isArray(raw.tracks)) {
    for (const t of raw.tracks) {
      if (t.type === 'vector') tracks.push(new THREE.VectorKeyframeTrack(t.bone + '.position', t.times, t.values));
      else tracks.push(new THREE.QuaternionKeyframeTrack(t.bone + '.quaternion', t.times, t.values));
    }
    return new THREE.AnimationClip(clipName, raw.duration || (raw.tracks[0]?.times?.slice(-1)[0] || 1), tracks);
  }
  if (raw.rot && Array.isArray(raw.times)) {
    for (const [b, vals] of Object.entries(raw.rot)) {
      tracks.push(new THREE.QuaternionKeyframeTrack(b + '.quaternion', raw.times, vals.flat()));
    }
    if (raw.hipsBone && Array.isArray(raw.hipsPos)) {
      tracks.push(new THREE.VectorKeyframeTrack(raw.hipsBone + '.position', raw.times, raw.hipsPos.flat()));
    }
    return new THREE.AnimationClip(clipName, raw.times[raw.times.length - 1] || 1, tracks);
  }
  return null;
}

export async function bindAnimationsFromManifest(THREE, targetRoot, mounts, { loadGLB, fetchJson, nativeClips = [], urlPrefix = '', roleCode = '' } = {}) {
  const skel = inspectHumanoidSkeleton(targetRoot);
  const resolved = new Map();
  if (!skel.bones.length) return { resolved, skel };
  let list = (Array.isArray(mounts) && mounts.length) ? mounts : DEFAULT_HUMANOID_MOUNTS;
  // 按角色区分射击剪辑：士兵默认持枪射击，武士及其余角色默认弓箭射击
  if (roleCode === 'soldier') {
    list = list.map(m => m.state === 'shoot'
      ? { ...m, anim_code: 'anim_shoot_gun', clip_source: 'procedural:humanoid_shoot_gun', clip_name: 'ShootGun', weapon_prop: 'gun', weapon_bone: 'Hand_R' }
      : m);
  }
  const byState = new Map();
  for (const m of list) {
    if (!m || !m.state) continue;
    if (m.mount_type === 'code_jsd') continue; // 严格隔离：GLB 骨骼模型绝不混挂 code_jsd 动作
    const prev = byState.get(m.state);
    if (!prev || (m.priority || 0) > (prev.priority || 0)) byState.set(m.state, m);
  }
  const normUrl = (u) => (!u || /^https?:\/\/|^\//.test(u)) ? u : (urlPrefix + u);
  await Promise.all([...byState.entries()].map(async ([state, m]) => {
    try {
      const src = String(m.clip_source || '');
      if (src.startsWith('script:')) return;
      if (src.startsWith('procedural:')) {
        const pc = buildProceduralHumanoidClip(THREE, targetRoot, src);
        if (pc) resolved.set(state, { clip: pc, mount: m });
        return;
      }
      const nativeHit = nativeClips.find((c) => c.name.toLowerCase() === String(m.clip_name || '').toLowerCase());
      if (nativeHit && (m.retarget_profile === 'direct' || !skel.isPolyfork)) {
        resolved.set(state, { clip: nativeHit, mount: m });
        return;
      }
      let srcClip = null;
      if (src.endsWith('.glb') && loadGLB) {
        const gltf = await loadGLB(normUrl(src));
        srcClip = (gltf.animations || []).find((c) => c.name.toLowerCase() === String(m.clip_name || '').toLowerCase()) || gltf.animations?.[0];
      } else if (src.endsWith('.json') && fetchJson) {
        const data = await fetchJson(normUrl(src));
        srcClip = _clipFromJsonPack(THREE, data, m.clip_name);
      }
      if (!srcClip) return;
      const rt = retargetHumanoidClip(THREE, srcClip, targetRoot, {
        skelInfo: skel,
        retargetProfile: m.retarget_profile || 'auto',
        clipName: m.clip_name || state,
      });
      if (rt) resolved.set(state, { clip: rt, mount: m });
    } catch (_e) {}
  }));
  return { resolved, skel };
}

// 射击武器道具手部骨骼挂点：士兵挂枪（右手骨）、武士及其余角色挂弓箭（左手持弓 + 右手持箭）
export function detachShootWeapon(targetRoot) {
  if (!targetRoot) return;
  const toRemove = [];
  targetRoot.traverse(o => { if (o.userData?.isAttachedWeapon) toRemove.push(o); });
  for (const o of toRemove) if (o.parent) o.parent.remove(o);
}

export function attachShootWeaponToHand(THREE, targetRoot, { roleCode = '', weaponType = '' } = {}) {
  if (!targetRoot) return null;
  detachShootWeapon(targetRoot);
  targetRoot.updateMatrixWorld(true);
  const skel = inspectHumanoidSkeleton(targetRoot);
  const kind = roleCode === 'soldier' ? (weaponType === 'bow' ? 'gun' : (weaponType || 'gun')) : (weaponType || 'bow');
  const _fitBoneScale = (bone, mesh, targetScale = 0.88) => {
    const ws = new THREE.Vector3(1, 1, 1);
    bone.getWorldScale(ws);
    mesh.scale.set(
      targetScale / Math.max(Math.abs(ws.x), 1e-4),
      targetScale / Math.max(Math.abs(ws.y), 1e-4),
      targetScale / Math.max(Math.abs(ws.z), 1e-4)
    );
  };
  const metal = new THREE.MeshStandardMaterial({ color: 0x262c36, metalness: 0.78, roughness: 0.28 });
  const gunSteel = new THREE.MeshStandardMaterial({ color: 0x161a21, metalness: 0.85, roughness: 0.24 });
  const wood = new THREE.MeshStandardMaterial({ color: 0x7c5836, metalness: 0.08, roughness: 0.72 });
  const gold = new THREE.MeshStandardMaterial({ color: 0xc9a86a, metalness: 0.88, roughness: 0.24 });
  const stringMat = new THREE.MeshBasicMaterial({ color: 0xe2e8f0 });

  if (kind === 'gun') {
    const handR = skel.canonical.hand_r || skel.canonical.lowerarm_r;
    if (!handR) return null;
    const gun = new THREE.Group();
    gun.userData.isAttachedWeapon = true;
    const body = new THREE.Mesh(new THREE.BoxGeometry(0.06, 0.11, 0.56), metal);
    body.position.set(0, 0.04, 0.22); gun.add(body);
    const barrel = new THREE.Mesh(new THREE.CylinderGeometry(0.018, 0.02, 0.42, 16), gunSteel);
    barrel.rotation.x = Math.PI / 2; barrel.position.set(0, 0.065, 0.66); gun.add(barrel);
    const stock = new THREE.Mesh(new THREE.BoxGeometry(0.052, 0.12, 0.26), wood);
    stock.position.set(0, 0.01, -0.14); gun.add(stock);
    const grip = new THREE.Mesh(new THREE.BoxGeometry(0.045, 0.14, 0.065), gunSteel);
    grip.position.set(0, -0.06, 0.06); grip.rotation.x = 0.28; gun.add(grip);
    const mag = new THREE.Mesh(new THREE.BoxGeometry(0.04, 0.16, 0.075), gold);
    mag.position.set(0, -0.07, 0.26); mag.rotation.x = -0.15; gun.add(mag);
    const scope = new THREE.Mesh(new THREE.CylinderGeometry(0.022, 0.022, 0.18, 16), gunSteel);
    scope.rotation.x = Math.PI / 2; scope.position.set(0, 0.13, 0.20); gun.add(scope);
    _fitBoneScale(handR, gun, 0.68);
    gun.rotation.set(Math.PI / 2, 0, 0);
    gun.position.set(0, 0, 0);
    handR.add(gun);
    return { kind: 'gun', bone: handR.name, mesh: gun };
  }

  // 弓箭：左手挂弓体，右手挂羽箭
  const handL = skel.canonical.hand_l || skel.canonical.lowerarm_l;
  const handR = skel.canonical.hand_r || skel.canonical.lowerarm_r;
  if (!handL) return null;
  const bow = new THREE.Group();
  bow.userData.isAttachedWeapon = true;
  const arc = new THREE.Mesh(new THREE.TorusGeometry(0.56, 0.022, 10, 40, Math.PI * 0.92), wood);
  arc.rotation.y = Math.PI / 2;
  arc.rotation.z = -Math.PI * 0.46;
  arc.position.set(0, 0, -0.36);
  bow.add(arc);
  const grip = new THREE.Mesh(new THREE.CylinderGeometry(0.028, 0.028, 0.16, 12), gold);
  grip.position.set(0, 0, 0.19); bow.add(grip);
  const str = new THREE.Mesh(new THREE.CylinderGeometry(0.004, 0.004, 1.06, 8), stringMat);
  str.position.set(0, 0, -0.26); bow.add(str);
  _fitBoneScale(handL, bow, 0.78);
  bow.rotation.set(Math.PI / 2, 0, 0);
  bow.position.set(0, 0, 0);
  handL.add(bow);

  if (handR) {
    const arrow = new THREE.Group();
    arrow.userData.isAttachedWeapon = true;
    const shaft = new THREE.Mesh(new THREE.CylinderGeometry(0.008, 0.008, 0.78, 10), wood);
    shaft.rotation.x = Math.PI / 2; shaft.position.set(0, 0, 0.32); arrow.add(shaft);
    const tip = new THREE.Mesh(new THREE.ConeGeometry(0.024, 0.09, 8), gold);
    tip.rotation.x = Math.PI / 2; tip.position.set(0, 0, 0.74); arrow.add(tip);
    const fletch = new THREE.Mesh(new THREE.BoxGeometry(0.055, 0.006, 0.11), new THREE.MeshStandardMaterial({ color: 0xdc2626, roughness: 0.7 }));
    fletch.position.set(0, 0, -0.02); arrow.add(fletch);
    _fitBoneScale(handR, arrow, 0.78);
    arrow.rotation.set(Math.PI / 2, 0, 0);
    handR.add(arrow);
  }
  return { kind: 'bow', bone: handL.name, mesh: bow };
}

// 10 种第三方道具配置与生成器（对齐线上 /actions 页面占位）
export const ACTION_PROP_SPECS = Object.freeze({
  climb:    { label: '攀爬墙', scale: 0.68, off: [0, 0.12, -0.02], dist: 1.28 },
  ladder:   { label: '梯子',   scale: 0.68, off: [0, 0.06, 0.10], dist: 1.28 },
  ride:     { label: '马',     scale: 0.62, off: [0, 0.24, 0],    dist: 1.22 },
  sit:      { label: '椅子',   scale: 0.72, off: [0, 0.24, 0.06], dist: 1.08 },
  swim:     { label: '水面',   scale: 0.78, off: [0, -0.04, 0],   dist: 1.12 },
  meditate: { label: '坐垫',   scale: 0.80, off: [0, 0.06, 0],    dist: 1.06 },
  pickup:   { label: '木箱',   scale: 0.85, off: [0, 0, -0.10],   dist: 1.06 },
  push:     { label: '大木箱', scale: 0.82, off: [0, 0, -0.16],   dist: 1.12 },
  door:     { label: '门框',   scale: 0.74, off: [0, 0, 0.14],    dist: 1.18 },
  shoot:    { label: '靶子',   scale: 0.85, off: [-0.22, 0, 0],   dist: 1.15 },
});

export function createActionProp(THREE, kind, H = 1.72, R = 0.85) {
  if (!ACTION_PROP_SPECS[kind]) return null;
  const g = new THREE.Group();
  g.name = 'ActionProp_' + kind;
  const stone = new THREE.MeshStandardMaterial({ color: 0x3a3f47, metalness: 0.25, roughness: 0.72 });
  const stone2 = new THREE.MeshStandardMaterial({ color: 0x2a2e36, metalness: 0.32, roughness: 0.64 });
  const wood = new THREE.MeshStandardMaterial({ color: 0x8a7156, metalness: 0.05, roughness: 0.80 });
  const wood2 = new THREE.MeshStandardMaterial({ color: 0x6b553e, metalness: 0.05, roughness: 0.85 });
  const gold = new THREE.MeshStandardMaterial({ color: 0xc9a86a, metalness: 0.88, roughness: 0.28 });
  const cloth = new THREE.MeshStandardMaterial({ color: 0x475569, metalness: 0.05, roughness: 0.90 });
  const box = (w, h, d, m, x=0, y=0, z=0, rx=0, ry=0, rz=0) => { const o = new THREE.Mesh(new THREE.BoxGeometry(w, h, d), m); o.position.set(x, y, z); o.rotation.set(rx, ry, rz); g.add(o); return o; };
  const cyl = (rt, rb, h, m, x=0, y=0, z=0, rx=0, ry=0, rz=0, seg=32) => { const o = new THREE.Mesh(new THREE.CylinderGeometry(rt, rb, h, seg), m); o.position.set(x, y, z); o.rotation.set(rx, ry, rz); g.add(o); return o; };

  if (kind === 'climb') {
    box(H*0.92, H*1.55, H*0.07, stone, 0, H*0.78, -H*0.20);
    box(H*0.98, H*0.05, H*0.10, stone2, 0, H*1.58, -H*0.20);
    const cols = [0xc9a86a, 0x7d8aa0, 0x9a7b6a, 0x6e7f72];
    for (let r = 0; r < 6; r++) for (let c = 0; c < 3; c++) {
      const o = new THREE.Mesh(new THREE.SphereGeometry(H*0.032, 14, 10), new THREE.MeshStandardMaterial({ color: cols[(r+c)%4], roughness: 0.85 }));
      o.scale.set(1.25, 0.75, 0.6); o.position.set((c-1)*H*0.26+(r%2?H*0.09:-H*0.05), H*(0.24+r*0.23), -H*0.155); g.add(o);
    }
  } else if (kind === 'ladder') {
    const w = H*0.30;
    cyl(H*0.021, H*0.021, H*1.58, wood, -w/2, H*0.79, -H*0.16);
    cyl(H*0.021, H*0.021, H*1.58, wood,  w/2, H*0.79, -H*0.16);
    for (let i = 0; i < 7; i++) cyl(H*0.016, H*0.016, w, wood2, 0, H*(0.16+i*0.21), -H*0.16, 0, 0, Math.PI/2);
    cyl(H*0.026, H*0.026, H*0.03, gold, -w/2, H*1.60, -H*0.16);
    cyl(H*0.026, H*0.026, H*0.03, gold,  w/2, H*1.60, -H*0.16);
  } else if (kind === 'ride') {
    const coat = new THREE.MeshStandardMaterial({ color: 0x5b4a3d, roughness: 0.82 });
    const darkM = new THREE.MeshStandardMaterial({ color: 0x33291f, roughness: 0.90 });
    const body = new THREE.Mesh(new THREE.CapsuleGeometry(H*0.19, H*0.62, 8, 20), coat);
    body.rotation.z = Math.PI/2; body.position.set(0, H*0.58, 0); g.add(body);
    box(H*0.34, H*0.17, H*0.15, coat, H*0.46, H*0.78, 0, 0, 0, -0.72);
    box(H*0.34, H*0.13, H*0.12, coat, H*0.66, H*0.90, 0, 0, 0, -0.28);
    box(H*0.30, H*0.05, H*0.045, darkM, H*0.40, H*0.88, 0, 0, 0, -0.72);
    for (const lx of [-0.34, 0.34]) for (const lz of [-0.10, 0.10]) {
      cyl(H*0.035, H*0.027, H*0.52, coat, H*lx, H*0.26, H*lz);
      cyl(H*0.032, H*0.036, H*0.05, darkM, H*lx, H*0.025, H*lz);
    }
    cyl(H*0.018, H*0.045, H*0.42, darkM, -H*0.55, H*0.52, 0, 0, 0, 0.5);
    box(H*0.30, H*0.045, H*0.30, cloth, 0, H*0.76, 0);
    box(H*0.24, H*0.05, H*0.24, wood2, 0, H*0.80, 0);
  } else if (kind === 'sit') {
    box(H*0.46, H*0.045, H*0.44, wood, 0, H*0.34, -H*0.04);
    box(H*0.46, H*0.52, H*0.04, wood, 0, H*0.62, -H*0.26);
    for (const lx of [-0.19, 0.19]) for (const lz of [-0.22, 0.14]) cyl(H*0.02, H*0.016, H*0.34, wood2, H*lx, H*0.17, H*lz);
    box(H*0.40, H*0.03, H*0.36, cloth, 0, H*0.375, -H*0.04);
  } else if (kind === 'swim') {
    const water = new THREE.Mesh(new THREE.CircleGeometry(R*1.28, 64), new THREE.MeshStandardMaterial({ color: 0x2e6f9e, transparent: true, opacity: 0.58, roughness: 0.18, side: THREE.DoubleSide }));
    water.rotation.x = -Math.PI/2; water.position.y = H*0.40; g.add(water);
    for (let i = 0; i < 3; i++) {
      const ring = new THREE.Mesh(new THREE.TorusGeometry(R*(0.42+i*0.30), H*0.006, 8, 64), new THREE.MeshBasicMaterial({ color: 0x9fd4f2, transparent: true, opacity: 0.52-i*0.13 }));
      ring.rotation.x = Math.PI/2; ring.position.y = H*0.405 + i*0.002; g.add(ring);
    }
  } else if (kind === 'meditate') {
    cyl(R*0.84, R*0.90, H*0.018, cloth, 0, H*0.009, 0, 0, 0, 0, 56);
    cyl(H*0.24, H*0.27, H*0.09, new THREE.MeshStandardMaterial({ color: 0x746a5c, roughness: 0.95 }), 0, H*0.06, 0, 0, 0, 0, 48);
    const trim = new THREE.Mesh(new THREE.TorusGeometry(H*0.255, H*0.008, 8, 56), gold);
    trim.rotation.x = Math.PI/2; trim.position.y = H*0.105; g.add(trim);
  } else if (kind === 'pickup') {
    box(H*0.20, H*0.20, H*0.20, wood, 0, H*0.10, H*0.42, 0, 0.5, 0);
    box(H*0.215, H*0.035, H*0.215, wood2, 0, H*0.20, H*0.42, 0, 0.5, 0);
    const orb = new THREE.Mesh(new THREE.SphereGeometry(H*0.055, 20, 16), new THREE.MeshStandardMaterial({ color: 0xd8be8c, metalness: 0.85, roughness: 0.25, emissive: 0x6b5322, emissiveIntensity: 0.55 }));
    orb.position.set(0, H*0.30, H*0.42); g.add(orb);
  } else if (kind === 'push') {
    box(H*0.52, H*0.52, H*0.52, wood, 0, H*0.26, H*0.40);
    for (const a of [-0.24, 0.24]) box(H*0.54, H*0.055, H*0.54, wood2, 0, H*(0.26+a), H*0.40);
    box(H*0.055, H*0.54, H*0.54, wood2, 0, H*0.26, H*0.40);
  } else if (kind === 'door') {
    box(H*0.08, H*1.42, H*0.09, stone2, -H*0.34, H*0.71, -H*0.18);
    box(H*0.08, H*1.42, H*0.09, stone2,  H*0.34, H*0.71, -H*0.18);
    box(H*0.76, H*0.08, H*0.09, stone2, 0, H*1.44, -H*0.18);
    box(H*0.58, H*1.34, H*0.035, wood, -H*0.10, H*0.67, -H*0.24, 0, 0.62, 0);
    const knob = new THREE.Mesh(new THREE.SphereGeometry(H*0.032, 16, 12), gold);
    knob.position.set(H*0.13, H*0.68, -H*0.10); g.add(knob);
  } else if (kind === 'shoot') {
    cyl(H*0.022, H*0.028, H*0.78, stone2, H*0.52, H*0.39, H*0.18);
    box(H*0.30, H*0.04, H*0.22, stone2, H*0.52, H*0.02, H*0.18);
    [0xf5f5f7, 0x2c2c2e, 0x3b82f6, 0xf5f5f7, 0xdc2626].forEach((col, i) => {
      const disc = new THREE.Mesh(new THREE.CircleGeometry(H*(0.30-i*0.055), 48), new THREE.MeshStandardMaterial({ color: col, roughness: 0.68, side: THREE.DoubleSide }));
      disc.position.set(H*0.52, H*0.86, H*0.18 + i*0.004); g.add(disc);
    });
  }
  return g;
}

export function createHeroTurntable(THREE, radius = 1.12) {
  const g = new THREE.Group();
  g.name = 'HeroShowcaseTurntable';
  const r = Math.max(radius, 0.55);
  const hMain = r * 0.068;
  const hSub = r * 0.042;
  const basePlinth = new THREE.Mesh(new THREE.CylinderGeometry(r * 1.04, r * 1.13, hSub, 72), new THREE.MeshStandardMaterial({ color: 0x161a22, metalness: 0.62, roughness: 0.36 }));
  basePlinth.position.y = -(hMain + hSub * 0.5); g.add(basePlinth);
  const mainDisc = new THREE.Mesh(new THREE.CylinderGeometry(r * 0.96, r * 1.04, hMain, 72), new THREE.MeshStandardMaterial({ color: 0x20252f, metalness: 0.48, roughness: 0.42 }));
  mainDisc.position.y = -hMain * 0.5; g.add(mainDisc);
  const topPlate = new THREE.Mesh(new THREE.CircleGeometry(r * 0.93, 72), new THREE.MeshStandardMaterial({ color: 0x1b2029, metalness: 0.28, roughness: 0.58 }));
  topPlate.rotation.x = -Math.PI / 2; topPlate.position.y = 0.001; g.add(topPlate);
  const outerBevel = new THREE.Mesh(new THREE.TorusGeometry(r * 0.965, Math.max(r * 0.011, 0.006), 12, 96), new THREE.MeshStandardMaterial({ color: 0xc9a86a, emissive: 0x3b2c12, emissiveIntensity: 0.45, metalness: 0.86, roughness: 0.22 }));
  outerBevel.rotation.x = Math.PI / 2; outerBevel.position.y = 0.002; g.add(outerBevel);
  const innerBevel = new THREE.Mesh(new THREE.TorusGeometry(r * 0.72, Math.max(r * 0.0045, 0.003), 8, 84), new THREE.MeshStandardMaterial({ color: 0x8ea4c8, emissive: 0x1e3a5f, emissiveIntensity: 0.5, metalness: 0.75, roughness: 0.3 }));
  innerBevel.rotation.x = Math.PI / 2; innerBevel.position.y = 0.0025; g.add(innerBevel);

  const rc = document.createElement('canvas'); rc.width = rc.height = 512;
  const ctx = rc.getContext('2d'); const cx = 256, cy = 256;
  const glow = ctx.createRadialGradient(cx, cy, 8, cx, cy, 220);
  glow.addColorStop(0, 'rgba(147, 197, 253, 0.24)'); glow.addColorStop(0.35, 'rgba(201, 168, 106, 0.12)');
  glow.addColorStop(0.75, 'rgba(59, 130, 246, 0.04)'); glow.addColorStop(1, 'rgba(0, 0, 0, 0)');
  ctx.fillStyle = glow; ctx.fillRect(0, 0, 512, 512);
  ctx.strokeStyle = 'rgba(201, 168, 106, 0.55)'; ctx.lineWidth = 2;
  for (let i = 0; i < 48; i++) {
    const a = (i / 48) * Math.PI * 2; const r0 = i % 6 === 0 ? 196 : 208;
    ctx.beginPath(); ctx.moveTo(cx + Math.cos(a) * r0, cy + Math.sin(a) * r0); ctx.lineTo(cx + Math.cos(a) * 222, cy + Math.sin(a) * 222); ctx.stroke();
  }
  ctx.strokeStyle = 'rgba(147, 197, 253, 0.42)'; ctx.lineWidth = 1.6;
  for (let i = 0; i < 4; i++) {
    ctx.beginPath(); ctx.arc(cx, cy, 172, i * Math.PI * 0.5 + 0.16, (i + 1) * Math.PI * 0.5 - 0.16); ctx.stroke();
    const ma = i * Math.PI * 0.5, mx = cx + Math.cos(ma) * 172, my = cy + Math.sin(ma) * 172;
    ctx.fillStyle = 'rgba(201, 168, 106, 0.78)';
    ctx.beginPath(); ctx.moveTo(mx, my - 5); ctx.lineTo(mx + 5, my); ctx.lineTo(mx, my + 5); ctx.lineTo(mx - 5, my); ctx.closePath(); ctx.fill();
  }
  const runeTex = new THREE.CanvasTexture(rc); runeTex.anisotropy = 4;
  const runeOverlay = new THREE.Mesh(new THREE.CircleGeometry(r * 0.92, 72), new THREE.MeshBasicMaterial({ map: runeTex, transparent: true, depthWrite: false }));
  runeOverlay.rotation.x = -Math.PI / 2; runeOverlay.position.y = 0.004; g.add(runeOverlay);

  const sc = document.createElement('canvas'); sc.width = sc.height = 256;
  const sx = sc.getContext('2d'); const sgr = sx.createRadialGradient(128, 128, 12, 128, 128, 128);
  sgr.addColorStop(0, 'rgba(0,0,0,0.52)'); sgr.addColorStop(0.65, 'rgba(0,0,0,0.22)'); sgr.addColorStop(1, 'rgba(0,0,0,0)');
  sx.fillStyle = sgr; sx.fillRect(0, 0, 256, 256);
  const shadow = new THREE.Mesh(new THREE.CircleGeometry(r * 1.38, 64), new THREE.MeshBasicMaterial({ map: new THREE.CanvasTexture(sc), transparent: true, depthWrite: false }));
  shadow.rotation.x = -Math.PI / 2; shadow.position.y = -(hMain + hSub) - 0.003; g.add(shadow);
  return g;
}

export const LAYER_STATIC_BLD=1,LAYER_VEHICLE=2,LAYER_HERO=4,LAYER_NPC=8,LAYER_ZOMBIE=16,LAYER_JSD_PROXY=32,LAYER_DEBRIS=64;
export function WorldSpatialHashGrid(cs=4){
  const sC=new Map(),dC=new Map(),dM=new Map(),seen=new Set(),inv=1/cs,kOf=(gx,gz)=>((gx+32768)<<16)|((gz+32768)&0xffff),st={broadphasePairs:0,narrowphaseTests:0,staticCount:0,stepMs:0};
  const tog=(m,e,x0,z0,x1,z1,add)=>{for(let x=x0;x<=x1;x++)for(let z=z0;z<=z1;z++){const k=kOf(x,z);let a=m.get(k);if(add){if(!a){a=[];m.set(k,a);}a.push(e);}else if(a){const i=a.indexOf(e);if(i>=0){a[i]=a[a.length-1];a.pop();}}}};
  function registerStatic(item,x0,z0,x1,z1,mask=LAYER_STATIC_BLD){tog(sC,{item,mask},Math.floor(x0*inv),Math.floor(z0*inv),Math.floor(x1*inv),Math.floor(z1*inv),1);st.staticCount++;}
  function rebuildStatic(list){sC.clear();st.staticCount=0;for(const c of list){if(!c)continue;const ax=c.ux!==undefined?Math.abs(c.ux)*c.hx+Math.abs(c.vx)*c.hz:0,az=c.ux!==undefined?Math.abs(c.uz)*c.hx+Math.abs(c.vz)*c.hz:0;registerStatic(c,c.ux!==undefined?c.cx-ax:c.minX,c.ux!==undefined?c.cz-az:c.minZ,c.ux!==undefined?c.cx+ax:c.maxX,c.ux!==undefined?c.cz+az:c.maxZ,c.isJsdProxy?LAYER_JSD_PROXY:LAYER_STATIC_BLD);}}
  function upsertDynamic(id,item,x,z,r=.5,mask=LAYER_NPC){
    const x0=Math.floor((x-r)*inv),x1=Math.floor((x+r)*inv),z0=Math.floor((z-r)*inv),z1=Math.floor((z+r)*inv),rec=dM.get(id);
    if(rec&&rec.x0===x0&&rec.x1===x1&&rec.z0===z0&&rec.z1===z1&&rec.mask===mask){rec.e.item=item;return;}
    if(rec)tog(dC,rec.e,rec.x0,rec.z0,rec.x1,rec.z1,0);
    const e=rec?rec.e:{item,mask};e.item=item;e.mask=mask;tog(dC,e,x0,z0,x1,z1,1);
    if(rec){rec.x0=x0;rec.x1=x1;rec.z0=z0;rec.z1=z1;rec.mask=mask;}else dM.set(id,{x0,x1,z0,z1,mask,e});
  }
  function removeDynamic(id){const r=dM.get(id);if(r){tog(dC,r.e,r.x0,r.z0,r.x1,r.z1,0);dM.delete(id);}}
  function queryBox(minX,minZ,maxX,maxZ,mask=255,out=[]){
    out.length=0;seen.clear();const x0=Math.floor(minX*inv),x1=Math.floor(maxX*inv),z0=Math.floor(minZ*inv),z1=Math.floor(maxZ*inv),uS=(mask&33)!==0,uD=(mask&94)!==0;
    for(let gx=x0;gx<=x1;gx++)for(let gz=z0;gz<=z1;gz++){const k=kOf(gx,gz);for(const mp of(uS&&uD?[sC,dC]:uS?[sC]:uD?[dC]:[])){const a=mp.get(k);if(a)for(let i=0;i<a.length;i++){const e=a[i];if((e.mask&mask)&&!seen.has(e.item)){seen.add(e.item);out.push(e.item);}}}}
    st.broadphasePairs+=out.length;return out;
  }
  return{registerStatic,rebuildStatic,upsertDynamic,removeDynamic,queryCell9:(x,z,m=255,o=[])=>queryBox(x-cs,z-cs,x+cs,z+cs,m,o),queryRadius:(x,z,r,m=255,o=[])=>queryBox(x-r,z-r,x+r,z+r,m,o),querySegmentAABB:(x0,z0,x1,z1,p=2,m=255,o=[])=>queryBox(Math.min(x0,x1)-p,Math.min(z0,z1)-p,Math.max(x0,x1)+p,Math.max(z0,z1)+p,m,o),addNarrowTest:(n=1)=>{st.narrowphaseTests+=n;},setStepMs:v=>{st.stepMs=v;},resetTickStats:()=>{st.broadphasePairs=0;st.narrowphaseTests=0;},stats:()=>({...st,cellSize:cs,staticCells:sC.size,dynamicCells:dC.size,dynamicCount:dM.size})};
}
export function sweptCircleVsBoxTOI(x0,z0,dx,dz,r,c){
  let ax=x0,az=z0,adx=dx,adz=dz,ux=1,uz=0,vx=0,vz=1,xA,xB,zA,zB;
  if(c.ux!==undefined){ux=c.ux;uz=c.uz;vx=c.vx;vz=c.vz;const rx=x0-c.cx,rz=z0-c.cz;ax=rx*ux+rz*uz;az=rx*vx+rz*vz;adx=dx*ux+dz*uz;adz=dx*vx+dz*vz;xA=-c.hx-r;xB=c.hx+r;zA=-c.hz-r;zB=c.hz+r;}
  else{xA=c.minX-r;xB=c.maxX+r;zA=c.minZ-r;zB=c.maxZ+r;}
  let t0=0,t1=1,lx=0,lz=0;
  for(const[p,d,lo,hi,axN]of[[ax,adx,xA,xB,0],[az,adz,zA,zB,1]]){
    if(Math.abs(d)<1e-8){if(p<lo||p>hi)return{hit:false};continue;}
    let a=(lo-p)/d,b=(hi-p)/d,s=d>0?-1:1;if(a>b){const t=a;a=b;b=t;}
    if(a>t0){t0=a;lx=axN?0:s;lz=axN?s:0;}if(b<t1)t1=b;if(t0>t1)return{hit:false};
  }
  return{hit:t0>=0&&t0<=1&&(lx!==0||lz!==0),t:t0,nx:lx*ux+lz*vx,nz:lx*uz+lz*vz};
}
export function resolveImpulse2D(m1,v1x,v1z,m2,v2x,v2z,nx,nz,e=.2,rx=0,rz=0,I1=0){
  const vr=(v1x-v2x)*nx+(v1z-v2z)*nz;if(vr>=0)return{j:0,vRel:0,dv1x:0,dv1z:0,dv2x:0,dv2z:0,dEk:0,dOmega1:0,impactIntensity:0};
  const i1=m1>0&&Number.isFinite(m1)?1/m1:0,i2=m2>0&&Number.isFinite(m2)?1/m2:0,dn=i1+i2;
  if(dn<=0)return{j:0,vRel:0,dv1x:0,dv1z:0,dv2x:0,dv2z:0,dEk:0,dOmega1:0,impactIntensity:0};
  const mu=1/dn,j=-(1+e)*mu*vr,dEk=.5*mu*vr*vr*(1-e*e),jx=j*nx,jz=j*nz;
  return{j,vRel:-vr,dv1x:jx*i1,dv1z:jz*i1,dv2x:-jx*i2,dv2z:-jz*i2,dEk,dOmega1:I1>0?(rx*jz-rz*jx)/I1:0,impactIntensity:Math.min(1,Math.sqrt(dEk/3e4))};
}
export function deriveCollisionProxyFromSpace(spec={},kind='building'){
  const s=spec.space||spec.spatial_spec||spec,b=spec.bbox_spec||{},mn=Array.isArray(s.bbox_min)?s.bbox_min:b.min,mx=Array.isArray(s.bbox_max)?s.bbox_max:b.max;
  const w=mn&&mx?+(mx[0]-mn[0]).toFixed(4):+(s.width_m||b.w||2),h=mn&&mx?+(mx[1]-mn[1]).toFixed(4):+(s.height_m||b.h||2),l=mn&&mx?+(mx[2]-mn[2]).toFixed(4):+(s.length_m||s.depth_m||b.l||2);
  if(kind==='vehicle')return{shape:'capsule',w,h,l,r:+(w*.5).toFixed(4),halfLen:+Math.max(0,(l-w)*.5).toFixed(4),anchor:'foot_bottom_center',tol_m:.05};
  if(kind==='character')return{shape:'capsule',r:+Math.max(.28,Math.max(w,l)*.5).toFixed(4),h,anchor:'foot_bottom_center',tol_m:.05};
  return{shape:'box',w,h,l,hx:+(w*.5).toFixed(4),hy:+(h*.5).toFixed(4),hz:+(l*.5).toFixed(4),anchor:'foot_bottom_center',tol_m:.05};
}
export function verifyAndRegisterJsdProxy(THREE,root,ms={},grid=null,opts={}){
  const sp=ms.space||ms.spatial_spec||{},code=ms.code||ms.id||'jsd',chk=alignAndVerifyModelBBox(THREE,root,sp,.05);
  const px=deriveCollisionProxyFromSpace(ms,opts.kindHint||(ms.category==='vehicle'?'vehicle':ms.category==='character'?'character':'building'));
  const au=(globalThis.__jsdAudit||={passed:[],rejected:[],proxies:{}});au.proxies[code]={...px,ok:chk.ok,maxErr:chk.maxErr,isStatic:!!opts.isStatic};
  if(!chk.ok){au.rejected.push({code,maxErr:chk.maxErr,errAxis:chk.errAxis});return{ok:false,chk,proxy:px};}
  if(!au.passed.includes(code))au.passed.push(code);
  if(grid&&opts.isStatic&&opts.pos){const p=opts.pos,y=opts.yaw||0,c=Math.cos(y),s=Math.sin(y),hx=px.hx||px.w*.5||1,hz=px.hz||px.l*.5||1;grid.registerStatic({cx:p.x||0,cz:p.z||0,ux:c,uz:-s,vx:s,vz:c,hx,hz,minY:p.y||0,maxY:(p.y||0)+(px.h||4),isJsdProxy:true,code},(p.x||0)-hx-hz,(p.z||0)-hx-hz,(p.x||0)+hx+hz,(p.z||0)+hx+hz,LAYER_JSD_PROXY);}
  return{ok:true,chk,proxy:px};
}
export function applyDitherLodMaterial(mat,fadeU={value:1},inv=false){
  if(!mat||mat.userData?._ditherApplied)return mat;mat.userData._ditherApplied=true;mat.userData._lodFade=fadeU;const pc=mat.onBeforeCompile,pk=mat.customProgramCacheKey?.bind(mat),op=inv?'>':'<=';
  mat.customProgramCacheKey=()=>(pk?pk()+'|':'')+(inv?'lod_dither_inv_v1':'lod_dither_v1');
  mat.onBeforeCompile=(sh,r)=>{if(pc)pc(sh,r);sh.uniforms.uLodFade=fadeU;sh.fragmentShader='uniform float uLodFade;\n'+sh.fragmentShader.replace('#include <dithering_fragment>',`if(uLodFade<.999){vec2 dxy=floor(mod(gl_FragCoord.xy,4.));if(uLodFade${op}(mod(dxy.x*3.+dxy.y*5.,16.)+.5)/16.)discard;}\n#include <dithering_fragment>`);};
  mat.needsUpdate=true;
  return mat;
}
