// Deterministic 256m x 256m 5x5 Infinite World Chunk Streamer + Shared Geometry InstancedMesh + Queue(1/frame) + 36-Chunk LRU Pool
export function createInfiniteWorldChunks(THREE, scene, opts = {}) {
  const CHUNK_SIZE = opts.chunkSize || 256, RADIUS = opts.radius || 2, POOL_CAP = 36, MAX_BUILD_PER_FRAME = 1;
  const CORE_HALF_X = opts.coreHalfX || 520, CORE_HALF_Z = opts.coreHalfZ || 420, BLEND_M = opts.blendM || 180;
  const group = new THREE.Group(); group.name = 'InfiniteWorldChunks'; scene.add(group);
  const groundMat = new THREE.MeshStandardMaterial({ color: 0x5c8a47, roughness: 0.92, metalness: 0.02 });
  const roadMat = new THREE.MeshStandardMaterial({ color: 0x35393f, roughness: 0.88, metalness: 0.05 });
  const trunkMat = new THREE.MeshStandardMaterial({ color: 0x6b4f35, roughness: 0.9 });
  const leafMat = new THREE.MeshStandardMaterial({ color: 0x3f7a44, roughness: 0.85 });
  const sharedTrunkGeo = new THREE.CylinderGeometry(0.28, 0.38, 3.2, 6);
  const sharedCrownGeo = new THREE.ConeGeometry(2.2, 5.4, 7);
  const chunks = new Map(), queue = [], queuedSet = new Set();
  const _m = new THREE.Matrix4(), _q = new THREE.Quaternion(), _p = new THREE.Vector3(), _s = new THREE.Vector3(1, 1, 1);
  let disposedCount = 0, builtCount = 0, pooledReuses = 0;

  const hash2 = (ix, iz) => { let h = (ix * 374761393 + iz * 668265263) | 0; h = (h ^ (h >> 13)) * 1274126177; return ((h ^ (h >> 16)) >>> 0) / 4294967295; };
  const smooth = (a, b, x) => { const t = Math.max(0, Math.min(1, (x - a) / Math.max(1e-5, b - a))); return t * t * (3 - 2 * t); };
  const outsideBlend = (x, z) => smooth(0, BLEND_M, Math.hypot(Math.max(0, Math.abs(x) - CORE_HALF_X), Math.max(0, Math.abs(z) - CORE_HALF_Z)));
  const getHeightAt = (x, z) => { const b = outsideBlend(x, z); return b <= 1e-4 ? 0 : Math.max(0, (Math.sin(x * .0085) * Math.cos(z * .0075) * 8.5 + Math.sin((x + z) * .004) * 5.2 + 3.2) * b); };
  const isInsideCore = (cx, cz) => Math.abs(cx * CHUNK_SIZE) < CORE_HALF_X - 40 && Math.abs(cz * CHUNK_SIZE) < CORE_HALF_Z - 40;

  function buildChunk(cx, cz) {
    const cg = new THREE.Group(), ox = cx * CHUNK_SIZE, oz = cz * CHUNK_SIZE;
    cg.position.set(ox, 0, oz);
    const geo = new THREE.PlaneGeometry(CHUNK_SIZE, CHUNK_SIZE, 12, 12); geo.rotateX(-Math.PI / 2);
    const pos = geo.attributes.position;
    for (let i = 0; i < pos.count; i++) pos.setY(i, getHeightAt(ox + pos.getX(i), oz + pos.getZ(i)) - 0.08);
    geo.computeVertexNormals();
    const mesh = new THREE.Mesh(geo, groundMat); mesh.receiveShadow = true; mesh.userData.ownGeo = true; cg.add(mesh);
    const seed = hash2(cx, cz);
    if (seed > 0.35 && !(opts.isBlocked && opts.isBlocked(ox, oz))) {
      const road = new THREE.Mesh(new THREE.BoxGeometry(CHUNK_SIZE, 0.08, 14), roadMat);
      road.position.set(0, getHeightAt(ox, oz) + 0.02, 0); road.userData.ownGeo = true; cg.add(road);
    }
    const pts = [], treeCount = 6 + Math.floor(seed * 8);
    for (let i = 0; i < treeCount; i++) {
      const rx = (hash2(cx * 31 + i, cz * 17) - 0.5) * (CHUNK_SIZE - 24), rz = (hash2(cx * 19, cz * 29 + i) - 0.5) * (CHUNK_SIZE - 24);
      if (Math.abs(rz) >= 12 && !(opts.isBlocked && opts.isBlocked(ox + rx, oz + rz))) pts.push([rx, getHeightAt(ox + rx, oz + rz), rz]);
    }
    if (pts.length) {
      const trunks = new THREE.InstancedMesh(sharedTrunkGeo, trunkMat, pts.length), crowns = new THREE.InstancedMesh(sharedCrownGeo, leafMat, pts.length);
      pts.forEach(([rx, ty, rz], i) => {
        _p.set(rx, ty + 1.6, rz); _m.compose(_p, _q, _s); trunks.setMatrixAt(i, _m);
        _p.set(rx, ty + 5.2, rz); _m.compose(_p, _q, _s); crowns.setMatrixAt(i, _m);
      });
      trunks.instanceMatrix.needsUpdate = crowns.instanceMatrix.needsUpdate = true;
      cg.add(trunks, crowns);
    }
    group.add(cg); builtCount++; return cg;
  }

  function evictChunk(cg) {
    cg.traverse(o => { if (o.isInstancedMesh) o.dispose(); else if (o.isMesh && o.userData?.ownGeo && o.geometry) o.geometry.dispose(); });
    group.remove(cg); disposedCount++;
  }

  function update(x, z, vx = 0, vz = 0) {
    const cx = Math.round(x / CHUNK_SIZE), cz = Math.round(z / CHUNK_SIZE);
    const sp = Math.hypot(vx, vz), dirX = sp > 0.2 ? vx / sp : 0, dirZ = sp > 0.2 ? vz / sp : 0;
    const needed = new Set();
    for (let dx = -RADIUS; dx <= RADIUS; dx++) for (let dz = -RADIUS; dz <= RADIUS; dz++) {
      const nx = cx + dx, nz = cz + dz;
      if (isInsideCore(nx, nz)) continue;
      const key = `${nx},${nz}`; needed.add(key);
      if (chunks.has(key)) {
        const cg = chunks.get(key); if (!cg.visible) pooledReuses++;
        cg.visible = true; chunks.delete(key); chunks.set(key, cg);
      } else if (!queuedSet.has(key)) {
        const d = Math.hypot(dx, dz) || 1, dot = dirX * (dx / d) + dirZ * (dz / d);
        queue.push({ key, nx, nz, prio: d - dot * 1.4 }); queuedSet.add(key);
      }
    }
    for (const [k, cg] of chunks) if (!needed.has(k)) cg.visible = false;
    while (chunks.size > POOL_CAP) {
      const [fk, fcg] = chunks.entries().next().value;
      if (needed.has(fk)) break;
      evictChunk(fcg); chunks.delete(fk);
    }
    if (queue.length) {
      queue.sort((a, b) => a.prio - b.prio);
      for (let b = 0; b < MAX_BUILD_PER_FRAME && queue.length; b++) {
        const it = queue.shift(); queuedSet.delete(it.key);
        if (!chunks.has(it.key) && needed.has(it.key)) chunks.set(it.key, buildChunk(it.nx, it.nz));
      }
    }
  }

  return {
    update, getHeightAt,
    stats: () => ({ activeChunks: [...chunks.values()].filter(c => c.visible).length, pooledTotal: chunks.size, pooledHidden: [...chunks.values()].filter(c => !c.visible).length, queueLen: queue.length, builtCount, disposedCount, pooledReuses, builtPerFrameCap: MAX_BUILD_PER_FRAME, instancedTrees: true, chunkSize: CHUNK_SIZE })
  };
}
