// Boot-GLB fuers Dashboard verkleinern, NACH TEILEGROESSE und ROLLE:
//   gross und sichtbar  → fast voll erhalten (Rumpf, Deck, Mast, Ruder, Antrieb ...)
//   mittel              → deutlich vereinfacht
//   klein               → stark vereinfacht
//   winzig (Schrauben)  → entfernt
// Aufruf: node optimize.mjs <in.glb> <out.glb>
import { NodeIO } from '@gltf-transform/core';
import { ALL_EXTENSIONS } from '@gltf-transform/extensions';
import { dedup, prune, weld, simplifyPrimitive, textureCompress } from '@gltf-transform/functions';
import { MeshoptSimplifier } from 'meshoptimizer';
import sharp from 'sharp';
import fs from 'node:fs';

const [, , inp, out] = process.argv;
// Schwellen (Diagonale des Teils in Metern) und Anteil der behaltenen Dreiecke
const TIERS = [
  { name: 'entfernt', maxDiag: 0.006, ratio: 0 },
  { name: 'klein', maxDiag: 0.025, ratio: 0.12 },
  { name: 'mittel', maxDiag: 0.08, ratio: 0.35 },
  { name: 'gross', maxDiag: Infinity, ratio: 0.9 }
];
// Rolle: diese Teile (und alles darunter) bleiben «voll», auch wenn sie klein sind
const FULL = [/^MFOS_1\.1/, /^Deck_/, /^Uder_Deck/, /^Silikon/, /^Battery_Deck/, /^Mast/, /^Deck_c_Abd/, /^Rudder/, /^Hülse/, /^Kiel/, /^Akku/, /^Carbon_Rod/, /^LED/];
// Innenleben (im Rumpf, nur im «Innen sichtbar»-Modus zu sehen): hoechstens diese Dreiecksanteile
const INNER = [[/^MainBoard/, 0.15], [/^XT90/, 0.3], [/^MG 996R/, 0.3], [/^370A/, 0.5], [/^Flycolor/, 0.6], [/^Waterpump/, 0.5], [/^Servo_hold/, 0.5], [/^Underwater|^Thruster/, 0.45]];
const innerRatio = chain => { for (const [re, r] of INNER) if (chain.some(n => re.test(n))) return r; return null; };
const isFull = chain => chain.some(n => FULL.some(r => r.test(n)));

const io = new NodeIO().registerExtensions(ALL_EXTENSIONS);
const doc = await io.read(inp);
const root = doc.getRoot();
await MeshoptSimplifier.ready;

const triCount = p => { const i = p.getIndices(); return (i ? i.getCount() : p.getAttribute('POSITION').getCount()) / 3; };
function diagOf(node) {
  const m = node.getMesh(); if (!m) return 0; const W = node.getWorldMatrix();
  const min = [1e9, 1e9, 1e9], max = [-1e9, -1e9, -1e9];
  for (const p of m.listPrimitives()) { const a = p.getAttribute('POSITION'), lo = a.getMin([0, 0, 0]), hi = a.getMax([0, 0, 0]);
    for (const x of [lo[0], hi[0]]) for (const y of [lo[1], hi[1]]) for (const z of [lo[2], hi[2]]) {
      const v = [W[0]*x+W[4]*y+W[8]*z+W[12], W[1]*x+W[5]*y+W[9]*z+W[13], W[2]*x+W[6]*y+W[10]*z+W[14]];
      for (let k = 0; k < 3; k++) { min[k] = Math.min(min[k], v[k]); max[k] = Math.max(max[k], v[k]); } } }
  return Math.hypot(max[0] - min[0], max[1] - min[1], max[2] - min[2]);
}
const chainOf = node => { const c = []; for (let n = node; n; n = n.getParentNode()) c.push(n.getName()); return c; };

// Bericht je oberstem Teil
const report = new Map();
const topOf = node => { let n = node; while (n.getParentNode()) n = n.getParentNode(); return n.getName(); };
const before = () => { let t = 0; for (const m of root.listMeshes()) for (const p of m.listPrimitives()) t += triCount(p); return Math.round(t); };
console.log('vorher: Dreiecke', before());

await doc.transform(weld({ tolerance: 0.00002 }));

// Korrektur: beim Rumpfsegment «MFOS_1.1_d» ist der obere Rand (oberste 2,4 mm) nur teilweise schwarz.
// Alle Flaechen darin bekommen das schwarze Material (GlossyBlack): eigene Primitive, die dieselben Eckpunkte benutzen.
for (const node of root.listNodes()) {
  if (!/^MFOS_1\.1_d/.test(node.getParentNode()?.getName() || node.getName())) continue;
  const mesh = node.getMesh(); if (!mesh) continue;
  const prims = mesh.listPrimitives(), black = prims.find(p => p.getMaterial()?.getName() === 'GlossyBlack'); if (!black) continue;
  const blackMat = black.getMaterial(); let moved = 0;
  for (const p of prims) {
    if (p === black) continue;
    const pos = p.getAttribute('POSITION'), idx = p.getIndices(), keep = [], rim = [], v = [0, 0, 0];
    for (let t = 0; t < idx.getCount(); t += 3) {
      const tri = [0, 1, 2].map(k => idx.getScalar(t + k)); let ymax = -1e9;
      tri.forEach(i => { pos.getElement(i, v); ymax = Math.max(ymax, v[1]); });
      (ymax > -0.25 ? rim : keep).push(...tri);                           // Mesh-Einheit ist cm, 0 = Oberkante
    }
    if (!rim.length) continue;
    idx.setArray(new Uint32Array(keep)); moved += rim.length / 3;
    const np = doc.createPrimitive().setMaterial(blackMat).setIndices(doc.createAccessor().setType('SCALAR').setArray(new Uint32Array(rim)).setBuffer(idx.getBuffer()));
    for (const sem of p.listSemantics()) np.setAttribute(sem, p.getAttribute(sem));
    mesh.addPrimitive(np);
  }
  console.log('MFOS_1.1_d: Rand schwarz gefärbt, Dreiecke:', moved);
}
const done = new Set();
for (const node of root.listNodes()) {
  const mesh = node.getMesh(); if (!mesh) continue;
  const top = topOf(node), diag = diagOf(node), chain = chainOf(node), full = isFull(chain);
  let tier = TIERS.find(t => diag <= t.maxDiag), ratio = tier.ratio, name = tier.name;
  if (full && diag > 0.006) { tier = TIERS[3]; ratio = 0.9; name = 'gross (Rolle)'; }
  const inner = innerRatio(chain);
  if (inner !== null && ratio > 0 && ratio > inner) { ratio = inner; name = 'innen, vereinfacht'; }
  const r = report.get(top) || { vorher: 0, nachher: 0, tiers: new Set() }; report.set(top, r);
  const tri0 = mesh.listPrimitives().reduce((t, p) => t + triCount(p), 0);
  r.vorher += tri0; r.tiers.add(name);
  if (ratio === 0) { node.setMesh(null); continue; }                  // winzig: entfernen
  if (done.has(mesh)) continue; done.add(mesh);                       // geteilte Meshes nur einmal
  for (const p of mesh.listPrimitives()) simplifyPrimitive(p, { simplifier: MeshoptSimplifier, ratio, error: ratio >= 0.9 ? 0.0005 : 0.02, lockBorder: false });
}
for (const m of root.listMaterials()) m.setNormalTexture(null);
await doc.transform(dedup(), prune(), textureCompress({ encoder: sharp, resize: [256, 256] }));
// nachher je Teil
for (const node of root.listNodes()) { const m = node.getMesh(); if (!m) continue; const r = report.get(topOf(node)); if (r) r.nachher += m.listPrimitives().reduce((t, p) => t + triCount(p), 0); }
console.log('nachher: Dreiecke', before());
console.log('\nTeil | Stufen | Dreiecke vorher → nachher');
[...report.entries()].sort((a, b) => b[1].vorher - a[1].vorher).forEach(([k, r]) => console.log(`${k} | ${[...r.tiers].join(', ')} | ${Math.round(r.vorher)} → ${Math.round(r.nachher)}`));
await io.write(out, doc);
console.log('\nDatei', Math.round(fs.statSync(out).size / 1024) + ' KB');
