// Deterministic 256m x 256m 5x5 Infinite World Chunk Streamer + Auto-Dispose (Zero Edge Air Walls)
export function createInfiniteWorldChunks(THREE, scene, opts = {}) {
  const CHUNK_SIZE = opts.chunkSize || 256;
  const RADIUS = opts.radius || 2; // 5x5 grid around player
  const CORE_HALF_X = opts.coreHalfX || 520;
  const CORE_HALF_Z = opts.coreHalfZ || 420;
  const BLEND_M = opts.blendM || 180;

  const group = new THREE.Group();
  group.name = 'InfiniteWorldChunks';
  scene.add(group);

  const groundMat = new THREE.MeshStandardMaterial({ color: 0x5c8a47, roughness: 0.92, metalness: 0.02 });
  const roadMat = new THREE.MeshStandardMaterial({ color: 0x35393f, roughness: 0.88, metalness: 0.05 });
  const trunkMat = new THREE.MeshStandardMaterial({ color: 0x6b4f35, roughness: 0.9 });
  const leafMat = new THREE.MeshStandardMaterial({ color: 0x3f7a44, roughness: 0.85 });

  const chunks = new Map();
  let lastCx = null, lastCz = null, disposedCount = 0;

  function hash2(ix, iz) {
    let h = (ix * 374761393 + iz * 668265263) | 0;
    h = (h ^ (h >> 13)) * 1274126177;
    return ((h ^ (h >> 16)) >>> 0) / 4294967295;
  }

  function smoothstep(edge0, edge1, x) {
    const t = Math.max(0, Math.min(1, (x - edge0) / Math.max(1e-5, edge1 - edge0)));
    return t * t * (3 - 2 * t);
  }

  function outsideBlend(x, z) {
    const dx = Math.max(0, Math.abs(x) - CORE_HALF_X);
    const dz = Math.max(0, Math.abs(z) - CORE_HALF_Z);
    const d = Math.hypot(dx, dz);
    return smoothstep(0, BLEND_M, d);
  }

  function getHeightAt(x, z) {
    const b = outsideBlend(x, z);
    if (b <= 0.0001) return 0;
    const h = Math.sin(x * 0.0085) * Math.cos(z * 0.0075) * 8.5 + Math.sin((x + z) * 0.004) * 5.2 + 3.2;
    return Math.max(0, h * b);
  }

  function isInsideCoreChunk(cx, cz) {
    const wx = cx * CHUNK_SIZE, wz = cz * CHUNK_SIZE;
    return Math.abs(wx) < CORE_HALF_X - 40 && Math.abs(wz) < CORE_HALF_Z - 40;
  }

  function buildChunk(cx, cz) {
    const cg = new THREE.Group();
    const ox = cx * CHUNK_SIZE, oz = cz * CHUNK_SIZE;
    cg.position.set(ox, 0, oz);
    const segs = 12;
    const geo = new THREE.PlaneGeometry(CHUNK_SIZE, CHUNK_SIZE, segs, segs);
    geo.rotateX(-Math.PI / 2);
    const pos = geo.attributes.position;
    for (let i = 0; i < pos.count; i++) {
      const lx = pos.getX(i), lz = pos.getZ(i);
      pos.setY(i, getHeightAt(ox + lx, oz + lz) - 0.08);
    }
    geo.computeVertexNormals();
    const mesh = new THREE.Mesh(geo, groundMat);
    mesh.receiveShadow = true;
    cg.add(mesh);

    // Occasional rural highway ribbon + deterministic tree groves
    const seed = hash2(cx, cz);
    if (seed > 0.35) {
      const roadGeo = new THREE.BoxGeometry(CHUNK_SIZE, 0.08, 14);
      const ry = getHeightAt(ox, oz) + 0.02;
      const road = new THREE.Mesh(roadGeo, roadMat);
      road.position.set(0, ry, 0);
      cg.add(road);
    }
    const treeCount = 6 + Math.floor(seed * 8);
    for (let i = 0; i < treeCount; i++) {
      const rx = (hash2(cx * 31 + i, cz * 17) - 0.5) * (CHUNK_SIZE - 24);
      const rz = (hash2(cx * 19, cz * 29 + i) - 0.5) * (CHUNK_SIZE - 24);
      if (Math.abs(rz) < 12) continue;
      const ty = getHeightAt(ox + rx, oz + rz);
      const trunk = new THREE.Mesh(new THREE.CylinderGeometry(0.28, 0.38, 3.2, 6), trunkMat);
      trunk.position.set(rx, ty + 1.6, rz);
      const crown = new THREE.Mesh(new THREE.ConeGeometry(2.2, 5.4, 7), leafMat);
      crown.position.set(rx, ty + 5.2, rz);
      cg.add(trunk, crown);
    }
    group.add(cg);
    return cg;
  }

  function disposeChunk(cg) {
    cg.traverse(o => {
      if (o.isMesh && o.geometry) o.geometry.dispose();
    });
    group.remove(cg);
    disposedCount++;
  }

  function update(x, z) {
    const cx = Math.round(x / CHUNK_SIZE);
    const cz = Math.round(z / CHUNK_SIZE);
    if (cx === lastCx && cz === lastCz) return;
    lastCx = cx; lastCz = cz;

    const needed = new Set();
    for (let dx = -RADIUS; dx <= RADIUS; dx++) {
      for (let dz = -RADIUS; dz <= RADIUS; dz++) {
        const nx = cx + dx, nz = cz + dz;
        if (isInsideCoreChunk(nx, nz)) continue;
        const key = `${nx},${nz}`;
        needed.add(key);
        if (!chunks.has(key)) chunks.set(key, buildChunk(nx, nz));
      }
    }
    for (const [key, cg] of chunks.entries()) {
      if (!needed.has(key)) {
        disposeChunk(cg);
        chunks.delete(key);
      }
    }
  }

  return {
    update,
    getHeightAt,
    stats: () => ({ activeChunks: chunks.size, disposedCount, chunkSize: CHUNK_SIZE, grid: `${RADIUS * 2 + 1}x${RADIUS * 2 + 1}` })
  };
}
