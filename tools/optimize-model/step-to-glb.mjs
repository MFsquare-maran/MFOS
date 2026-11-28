// STEP → GLB (Meter, Y oben) mit occt-import-js. Farben und Namen der Teile bleiben erhalten.
// Aufruf: node step-to-glb.mjs <in.step> <out.glb> [Genauigkeit, Standard 0.004] [Dreiecks-Anteil, Standard 0.1]
import { Document, NodeIO } from '@gltf-transform/core';
import { simplify, weld, prune, dedup } from '@gltf-transform/functions';
import { MeshoptSimplifier } from 'meshoptimizer';
import occtimportjs from 'occt-import-js';
import fs from 'node:fs';

const [, , inp, out, defl = '0.004', ratio = '0.1'] = process.argv;
const occt = await occtimportjs();
const res = occt.ReadStepFile(new Uint8Array(fs.readFileSync(inp)), { linearUnit: 'meter', linearDeflectionType: 'bounding_box_ratio', linearDeflection: Number(defl), angularDeflection: 0.5 });
if (!res.success) { console.error('STEP konnte nicht gelesen werden'); process.exit(1); }
console.log('Teile im STEP:', res.meshes.length);

const doc = new Document(); const buf = doc.createBuffer(); const scene = doc.createScene('Scene');
const mats = new Map(); const mat = c => { const k = (c || [0.6, 0.6, 0.6]).map(x => x.toFixed(3)).join(','); if (!mats.has(k)) mats.set(k, doc.createMaterial('M' + mats.size).setBaseColorFactor([...(c || [0.6, 0.6, 0.6]), 1]).setMetallicFactor(0.1).setRoughnessFactor(0.6)); return mats.get(k); };
let total = 0;
res.meshes.forEach((m, i) => {
  const pos = new Float32Array(m.attributes.position.array), nor = m.attributes.normal ? new Float32Array(m.attributes.normal.array) : null, idx = new Uint32Array(m.index.array);
  const P = doc.createAccessor().setType('VEC3').setArray(pos).setBuffer(buf), mesh = doc.createMesh(m.name || ('Teil' + i));
  const N = nor ? doc.createAccessor().setType('VEC3').setArray(nor).setBuffer(buf) : null;
  const faces = m.brep_faces || [];
  // Flaechen gleicher Farbe zu EINER Primitive zusammenfassen (sonst Tausende Primitive)
  const groups = new Map();
  if (faces.length) for (const f of faces) {
    const c = f.color || m.color || [0.6, 0.6, 0.6], k = c.map(x => x.toFixed(3)).join(',');
    if (!groups.has(k)) groups.set(k, { c, parts: [] });
    groups.get(k).parts.push(idx.slice(f.first * 3, (f.last + 1) * 3));
  } else groups.set('all', { c: m.color, parts: [idx] });
  for (const g of groups.values()) {
    const n = g.parts.reduce((t, p) => t + p.length, 0), sub = new Uint32Array(n); let o = 0; for (const p of g.parts) { sub.set(p, o); o += p.length; }
    const I = doc.createAccessor().setType('SCALAR').setArray(sub).setBuffer(buf);
    const p = doc.createPrimitive().setIndices(I).setAttribute('POSITION', P).setMaterial(mat(g.c)); if (N) p.setAttribute('NORMAL', N); mesh.addPrimitive(p);
  }
  total += idx.length / 3;
  scene.addChild(doc.createNode(m.name || ('Teil' + i)).setMesh(mesh));
});
console.log('Dreiecke roh:', total, 'Materialien:', mats.size);
await MeshoptSimplifier.ready;
await doc.transform(weld({ tolerance: 0.00001 }), simplify({ simplifier: MeshoptSimplifier, ratio: Number(ratio), error: 0.05 }), dedup(), prune());
let t2 = 0; for (const m of doc.getRoot().listMeshes()) for (const p of m.listPrimitives()) { const i = p.getIndices(); t2 += (i ? i.getCount() : 0) / 3; }
await new NodeIO().write(out, doc);
console.log('Dreiecke danach:', Math.round(t2), 'Datei', Math.round(fs.statSync(out).size / 1024), 'KB');
