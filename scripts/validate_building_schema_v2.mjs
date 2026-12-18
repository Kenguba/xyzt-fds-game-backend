#!/usr/bin/env node
// 反重力game Round 29 房屋 Phase 1 Schema v2 入库校验脚本（缺项即拒入库，前端运行态 0 B）
import fs from 'fs';
import path from 'path';

export const URBAN_17_CODES = [
  'bld_residential_danchi', 'bld_residential_house', 'bld_residential_mansion',
  'bld_residential_tower', 'bld_residential_apt', 'bld_residential_suburb',
  'bld_mixed_shophouse', 'bld_commercial_shop', 'bld_commercial_mall',
  'bld_commercial_bath', 'bld_office_tower', 'bld_urban_building',
  'bld_warehouse_port', 'bld_warehouse_redbrick', 'bld_landmark_tower',
  'bld_factory_facility', 'bld_custom_placeholder',
];

const REQUIRED_KEYS = [
  'schema_v', 'enterable', 'interior_mode', 'bbox_local',
  'collision_delta', 'floors', 'roof_y_m', 'openings', 'stairs',
];
const VALID_MODES = new Set(['shell_only', 'ground_floor', 'full_multi_floor', 'open_landmark']);

export function validateBuildingSchemaV2(modelCode, sp) {
  const errors = [];
  if (!sp || typeof sp !== 'object') return [`${modelCode}: spatial_spec must be an object`];
  for (const k of REQUIRED_KEYS) {
    if (!(k in sp) || sp[k] === null || sp[k] === undefined) errors.push(`${modelCode}: missing required field "${k}"`);
  }
  if (sp.schema_v !== 2) errors.push(`${modelCode}: schema_v must be 2 (got ${sp.schema_v})`);
  if (typeof sp.enterable !== 'boolean') errors.push(`${modelCode}: enterable must be boolean`);
  if (!VALID_MODES.has(sp.interior_mode)) errors.push(`${modelCode}: invalid interior_mode "${sp.interior_mode}"`);
  if (!sp.bbox_local || !Array.isArray(sp.bbox_local.min) || !Array.isArray(sp.bbox_local.max) || sp.bbox_local.min.length !== 3 || sp.bbox_local.max.length !== 3) {
    errors.push(`${modelCode}: bbox_local must have 3-element min & max arrays`);
  } else {
    for (let i = 0; i < 3; i++) {
      if (!(sp.bbox_local.max[i] > sp.bbox_local.min[i])) errors.push(`${modelCode}: bbox_local max[${i}] <= min[${i}]`);
    }
  }
  if (!sp.collision_delta || typeof sp.collision_delta.tol_m !== 'number' || typeof sp.collision_delta.wall_thickness_m !== 'number') {
    errors.push(`${modelCode}: collision_delta requires numeric tol_m and wall_thickness_m`);
  }
  if (!Number.isInteger(sp.floors) || sp.floors < 1) errors.push(`${modelCode}: floors must be integer >= 1`);
  if (typeof sp.roof_y_m !== 'number' || sp.roof_y_m <= 0) errors.push(`${modelCode}: roof_y_m must be > 0`);
  if (!Array.isArray(sp.openings)) errors.push(`${modelCode}: openings must be array`);
  else if (sp.enterable && sp.openings.length < 1) errors.push(`${modelCode}: enterable building must define >= 1 opening`);
  if (!Array.isArray(sp.stairs)) errors.push(`${modelCode}: stairs must be array`);
  return errors;
}

function runSelfTest() {
  const sqlPath = path.resolve('db/migration_r29_buildings_17_schema_v2.sql');
  const sql = fs.readFileSync(sqlPath, 'utf-8');
  const re = /UPDATE building_models SET spatial_spec = '([^']+)'::jsonb, bbox_spec = '([^']+)'::jsonb[^;]+WHERE model_code = '([^']+)';/g;
  const found = new Map();
  let m;
  while ((m = re.exec(sql)) !== null) {
    found.set(m[3], JSON.parse(m[1]));
  }
  const allErrors = [];
  for (const code of URBAN_17_CODES) {
    if (!found.has(code)) allErrors.push(`Missing urban template in SQL: ${code}`);
  }
  for (const [code, sp] of found.entries()) {
    allErrors.push(...validateBuildingSchemaV2(code, sp));
  }
  if (allErrors.length) {
    console.error('POSITIVE CHECK FAILED:\n' + allErrors.join('\n'));
    process.exit(1);
  }
  // Negative rejection tests (缺项即拒入库)
  const sample = structuredClone(found.get('bld_residential_house'));
  const negCases = [
    ['missing_schema_v', (() => { const x = structuredClone(sample); delete x.schema_v; return x; })()],
    ['missing_bbox_local', (() => { const x = structuredClone(sample); delete x.bbox_local; return x; })()],
    ['missing_collision_delta', (() => { const x = structuredClone(sample); delete x.collision_delta; return x; })()],
    ['missing_openings', (() => { const x = structuredClone(sample); delete x.openings; return x; })()],
    ['invalid_roof_y_m', (() => { const x = structuredClone(sample); x.roof_y_m = 0; return x; })()],
    ['enterable_zero_openings', (() => { const x = structuredClone(sample); x.enterable = true; x.openings = []; return x; })()],
  ];
  let negRejected = 0;
  for (const [name, bad] of negCases) {
    const errs = validateBuildingSchemaV2(name, bad);
    if (errs.length === 0) {
      console.error(`NEGATIVE CHECK FAILED: ${name} was not rejected!`);
      process.exit(1);
    }
    negRejected++;
  }
  console.log(`PASS: ${found.size} building templates validated (all ${URBAN_17_CODES.length}/17 urban classes present, 0 errors); ${negRejected}/${negCases.length} malformed payloads rejected as required.`);
}

if (import.meta.url === `file://${process.argv[1]}`) runSelfTest();
