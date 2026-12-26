// building_space_template.js — 共用建筑真实内部空间与门扇参数化生成器（非生物三段命名规范）
// 单一正本：供 game.html (1051/1011 分块住宅 & 门扇碰撞) 与 bld_shuto_*.jsd 共用，不写 17 套重复逻辑。

export const BUILDING_SPACE_PALETTES = [
  { floor: 0xc8a97e, wall: 0xefe6d5, stair: 0x9c7a54, door: 0x8b5a2b, trim: 0x5c4632 }, // 住宅/仓库
  { floor: 0xd6d2c8, wall: 0xf4f0e8, stair: 0x8d6e63, door: 0x6e7b8b, trim: 0x3b4450 }, // 商业/混合
  { floor: 0xc9cfd6, wall: 0xe2e6eb, stair: 0x5c6b7a, door: 0x4a5b6c, trim: 0x2c3642 }, // 办公/地标
];

export const pickInteriorPalette = code =>
  /mixed|comm|urban|arcade/.test(code || '') ? 1
    : /office|land|fact|cust|shuto_t|kunlun/.test(code || '') ? 2 : 0;

export const cubicEaseInOut = t => {
  const c = t < 0 ? 0 : t > 1 ? 1 : t;
  const u = -2 * c + 2;
  return c < 0.5 ? 4 * c * c * c : 1 - (u * u * u) / 2;
};

export function resolveSpaceLayout(spec = {}, ov = {}) {
  const mn = spec.bbox_local?.min || [-5, 0, -4];
  const mx = spec.bbox_local?.max || [5, 7, 4];
  const w = Math.max(3.2, ov.w ?? (mx[0] - mn[0]));
  const d = Math.max(3.2, ov.d ?? (mx[2] - mn[2]));
  const roofY = Math.max(3.0, ov.h ?? spec.roof_y_m ?? (mx[1] - mn[1]));
  const mode = ov.interior_mode ?? spec.interior_mode ?? (spec.enterable === false ? 'shell_only' : 'ground_floor');
  const enterable = ov.enterable ?? (spec.enterable !== false && mode !== 'shell_only');
  const wt = Math.max(0.2, Math.min(0.45, ov.wt ?? spec.collision_delta?.wall_thickness_m ?? 0.26));
  const fl = Math.max(1, ov.floors ?? spec.floors ?? 1);
  const fh = Math.max(2.6, Math.min(4.2, ov.fh ?? (roofY / fl)));
  const dr = (spec.openings || []).find(o => o.kind === 'door') || {};
  const dw = Math.max(1.0, Math.min(w - wt * 2 - 0.3, ov.dw ?? dr.width_m ?? 1.6));
  const dh = Math.max(2.0, Math.min(fh - 0.15, ov.dh ?? dr.height_m ?? 2.3));
  const hasStair = enterable && ((spec.stairs?.length || 0) > 0 || (mode === 'full_multi_floor' && fl > 1));
  const stairKind = spec.stairs?.[0]?.kind || (fl > 2 ? 'internal_stairwell' : 'internal_wood');
  return { w, d, roofY, mode, enterable, wt, fl, fh, dw, dh, hasStair, stairKind };
}

// 产出纯几何盒列表：中心原点 x=0, z=0，地面 y=0，南侧门洞朝 +Z。
// 每项为 [role, x, y, z, sx, sy, sz]；门扇单独以 hinge 描述返回。
export function buildHollowBoxParts(layout) {
  const { w, d, roofY, mode, enterable, wt, fl, fh, dw, dh, hasStair, stairKind } = layout;
  const parts = [];
  if (!enterable || mode === 'shell_only') {
    parts.push(['ext', 0, roofY * 0.5, 0, w, roofY, d]);
    return { parts, hinge: null, floorsY: [0] };
  }
  const hw = w * 0.5, hd = d * 0.5, sw = Math.max(0.12, (w - dw) * 0.5);
  const visFl = mode === 'full_multi_floor' ? Math.min(fl, 4) : 1;
  const shellH = Math.min(roofY, mode === 'full_multi_floor' ? roofY : Math.max(fh, 3.6));
  const floorsY = [0];

  // 地坪与室内底层顶棚 / 逐层楼板（含梯井开口）
  parts.push(['floor', 0, 0.06, 0, w - 0.04, 0.12, d - 0.04]);
  for (let f = 1; f < visFl; f++) {
    const fy = f * fh;
    floorsY.push(fy);
    if (hasStair) {
      const wellW = Math.min(1.5, w * 0.24);
      parts.push(['floor', -wellW * 0.5, fy, 0, w - wt - wellW, 0.14, d - wt]);
    } else {
      parts.push(['floor', 0, fy, 0, w - wt, 0.14, d - wt]);
    }
  }
  // 顶棚 / 屋顶板
  parts.push(['ceil', 0, shellH - 0.08, 0, w - 0.04, 0.16, d - 0.04]);

  // 挖开南侧真门洞的四面厚墙（背/左/右/前左/前右/门楣）
  parts.push(['wall', 0, shellH * 0.5, -hd + wt * 0.5, w, shellH, wt]);
  parts.push(['wall', -hw + wt * 0.5, shellH * 0.5, 0, wt, shellH, d - wt * 2]);
  parts.push(['wall', hw - wt * 0.5, shellH * 0.5, 0, wt, shellH, d - wt * 2]);
  parts.push(['wall', -hw + sw * 0.5, shellH * 0.5, hd - wt * 0.5, sw, shellH, wt]);
  parts.push(['wall', hw - sw * 0.5, shellH * 0.5, hd - wt * 0.5, sw, shellH, wt]);
  const lh = Math.max(0.15, shellH - dh);
  parts.push(['wall', 0, dh + lh * 0.5, hd - wt * 0.5, dw + 0.04, lh, wt]);

  // 门框（可见实体、防穿帮）
  const ft = 0.09;
  parts.push(['trim', -dw * 0.5 + ft * 0.5, dh * 0.5, hd - wt * 0.5, ft, dh, wt + 0.08]);
  parts.push(['trim', dw * 0.5 - ft * 0.5, dh * 0.5, hd - wt * 0.5, ft, dh, wt + 0.08]);
  parts.push(['trim', 0, dh - ft * 0.5, hd - wt * 0.5, dw + 0.08, ft, wt + 0.08]);

  // 内部隔间/房间划分与电梯核心筒（依模板差异参数化生成）
  if (w >= 7.5 && d >= 6.5) {
    if (/elevator/.test(stairKind)) {
      const cw = Math.min(3.2, w * 0.28), cd = Math.min(2.6, d * 0.24);
      parts.push(['wall', 0, shellH * 0.5, -hd + wt + cd * 0.5 + 0.4, cw, shellH, cd]);
      parts.push(['trim', 0, dh * 0.5, -hd + wt + cd + 0.44, cw * 0.45, Math.min(2.3, shellH - 0.5), 0.08]);
    } else {
      // 后部轻质隔墙（中间留 1.5m 内门通道）
      const pz = -hd + Math.max(2.2, d * 0.34);
      const pw = Math.max(0.4, (w - wt * 2 - 1.5) * 0.5);
      parts.push(['wall', -hw + wt + pw * 0.5, Math.min(fh, shellH) * 0.5, pz, pw, Math.min(fh, shellH), 0.14]);
    }
  }

  // 真实楼梯踏步（8 级均分）与平台（不与门洞干涉）
  if (hasStair) {
    const sx = hw - wt - 0.65, steps = 8;
    const z0 = -hd + wt + 0.5, z1 = hd - wt - 1.1;
    const rise = Math.min(fh, shellH) / steps, run = Math.max(0.24, (z1 - z0) / steps);
    for (let s = 0; s < steps; s++) {
      parts.push(['stair', sx, (s + 0.5) * rise, z0 + (s + 0.5) * run, 1.1, rise, run]);
    }
  }

  // 若高层建筑仅开放 1F 门厅，补齐上方实心外体壳
  if (roofY > shellH + 0.05) {
    const uh = roofY - shellH;
    parts.push(['ext', 0, shellH + uh * 0.5, 0, w, uh, d]);
  }

  const hinge = {
    x: -dw * 0.5, y: 0, z: hd - wt * 0.5,
    dw, dh, dt: 0.08, maxAngle: 1.48,
  };
  return { parts, hinge, floorsY, shellH };
}

export function buildBuildingInteriorGroup(THREE, spec, opts = {}) {
  const layout = resolveSpaceLayout(spec, opts);
  const { parts, hinge, floorsY, shellH } = buildHollowBoxParts(layout);
  const p = BUILDING_SPACE_PALETTES[pickInteriorPalette(opts.code || spec?.model_code)];
  const g = new THREE.Group();
  g.name = (opts.code || 'building') + '_interior';
  const unit = opts.unitBox || new THREE.BoxGeometry(1, 1, 1);
  const mats = {
    floor: new THREE.MeshStandardMaterial({ color: opts.floorColor ?? p.floor, roughness: 0.85, metalness: 0.04 }),
    ceil: new THREE.MeshStandardMaterial({ color: opts.wallColor ?? p.wall, roughness: 0.9, metalness: 0.02 }),
    wall: new THREE.MeshStandardMaterial({ color: opts.wallColor ?? p.wall, roughness: 0.88, metalness: 0.03 }),
    stair: new THREE.MeshStandardMaterial({ color: opts.stairColor ?? p.stair, roughness: 0.78, metalness: 0.1 }),
    trim: new THREE.MeshStandardMaterial({ color: opts.trimColor ?? p.trim, roughness: 0.55, metalness: 0.35 }),
    door: new THREE.MeshStandardMaterial({ color: opts.doorColor ?? p.door, roughness: 0.5, metalness: 0.25 }),
    ext: new THREE.MeshStandardMaterial({ color: opts.extColor ?? 0x222634, roughness: 0.56, metalness: 0.42 }),
  };
  for (const [role, x, y, z, sx, sy, sz] of parts) {
    if (opts.skipExt && role === 'ext') continue;
    const m = new THREE.Mesh(unit, mats[role] || mats.wall);
    m.name = 'int_' + role;
    m.position.set(x, y, z);
    m.scale.set(sx, sy, sz);
    m.receiveShadow = true;
    m.castShadow = role === 'ext' || role === 'wall';
    g.add(m);
  }
  let doorLeaf = null;
  if (hinge) {
    doorLeaf = new THREE.Group();
    doorLeaf.name = 'door_leaf';
    doorLeaf.position.set(hinge.x, hinge.y, hinge.z);
    const slab = new THREE.Mesh(unit, mats.door);
    slab.name = 'door_leaf_panel';
    slab.scale.set(hinge.dw, hinge.dh, hinge.dt);
    slab.position.set(hinge.dw * 0.5, hinge.dh * 0.5, 0);
    slab.receiveShadow = true;
    doorLeaf.add(slab);
    doorLeaf.userData.hinge = hinge;
    g.add(doorLeaf);
  }
  const setDoorOpen = op => {
    if (doorLeaf && hinge) doorLeaf.rotation.y = cubicEaseInOut(op) * hinge.maxAngle;
  };
  return { group: g, doorLeaf, layout, hinge, floorsY, shellH, mats, setDoorOpen };
}

// 统一本地空间门洞 + 内部活动盒碰撞（兼容任意 yaw_mdeg 旋转！）
// c.ux/c.uz 为建筑 +X 轴单位向量，c.vx/c.vz 为建筑 +Z 轴单位向量；无旋转时默认 (1,0)/(0,1)。
export function resolveRotatedDoorCollision(pos, r, c) {
  const e = c.e;
  if (!e) return false;
  const cx = c.cx ?? ((c.minX + c.maxX) * 0.5);
  const cz = c.cz ?? ((c.minZ + c.maxZ) * 0.5);
  const ux = c.ux ?? 1, uz = c.uz ?? 0, vx = c.vx ?? 0, vz = c.vz ?? 1;
  const hx = c.hx ?? ((c.maxX - c.minX) * 0.5);
  const hz = c.hz ?? ((c.maxZ - c.minZ) * 0.5);
  const wt = e.wt ?? 0.26;
  const ihx = Math.max(0.4, hx - wt), ihz = Math.max(0.4, hz - wt);
  const rx = pos.x - cx, rz = pos.z - cz;
  const lx = rx * ux + rz * uz, lz = rx * vx + rz * vz;
  const doorOpen = (e.op || 0) > 0.55;
  const inDoorBand = doorOpen && Math.abs(lx) <= Math.max(0.2, (e.dw || 1.6) * 0.5 - r * (r > 0.5 ? 0.18 : 0.35)) && pos.y < (e.by || 0) + (e.dh || 2.3) - 0.1;
  const insideOuter = Math.abs(lx) < hx && Math.abs(lz) < hz;
  const crossingDoor = inDoorBand && lz >= ihz - r && lz <= hz + r;
  if (!insideOuter && !crossingDoor) return false;
  const nx = Math.max(-ihx + r, Math.min(lx, ihx - r));
  const nz = Math.max(-ihz + r, inDoorBand ? lz : Math.min(lz, ihz - r));
  pos.x = cx + nx * ux + nz * vx;
  pos.z = cz + nx * uz + nz * vz;
  return true;
}

export function getDoorLocalDist2(pos, c) {
  const e = c.e;
  if (!e) return 1e9;
  const cx = c.cx ?? ((c.minX + c.maxX) * 0.5);
  const cz = c.cz ?? ((c.minZ + c.maxZ) * 0.5);
  const ux = c.ux ?? 1, uz = c.uz ?? 0, vx = c.vx ?? 0, vz = c.vz ?? 1;
  const hz = c.hz ?? ((c.maxZ - c.minZ) * 0.5);
  const rx = pos.x - cx, rz = pos.z - cz;
  const lx = rx * ux + rz * uz, lz = rx * vx + rz * vz;
  const dlz = lz - hz;
  return lx * lx + dlz * dlz;
}
export const addStairs=(e,s,h)=>{for(let f=1;e&&f<e.fl;f++){const y=e.by+f*e.fh;s.push({...e,minX:e.maxX-1.3,maxX:e.maxX-.1,y0:y,y1:y-e.fh,axis:'z',stepH:.26});h.push({...e,y});}};
