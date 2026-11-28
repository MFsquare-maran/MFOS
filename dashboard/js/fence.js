/* ===================================================================
   fence.js  –  Fahrgebiet («Netz»): Pflichtgrenze, in der sich das Boot bewegen darf
   -------------------------------------------------------------------
   Der Besitzer zeichnet das Polygon selbst im Missionsplaner (js/view-fence.js).
   Reine Rechnung, kein DOM. M.fence:
     validate(poly, home, zones)  Fehlertext oder null (3 bis 100 Punkte, keine Selbstueberschneidung, Home drin, bis 5 Sperrflaechen)
     inside(p)              Punkt im Fahrgebiet und ausserhalb der Sperrflaechen? (ohne Fahrgebiet: false)
     legOutside(a, b)       fuehrt die Gerade a-b aus dem Fahrgebiet?
     route(from, to)        kuerzester Weg, der im Fahrgebiet bleibt (Return Home), oder null
   Rechnung in Metern um den ersten Punkt. Das Boot setzt das Fahrgebiet selbst durch,
   das Dashboard zeigt es und prueft vorab. Vertrag: docs/schnittstelle.md 6b.
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS, s = M.state;
  const EARTH = 111320, DEG = Math.PI / 180, MAX_POLY = 100, MARGIN = 6;

  const frame = o => { const k = Math.cos(o.lat * DEG) * EARTH; return { L: p => [(p.lon - o.lon) * k, (p.lat - o.lat) * EARTH], LL: (x, y) => ({ lat: o.lat + y / EARTH, lon: o.lon + x / k }) }; };
  function pip(poly, x, y) {
    let in_ = false;
    for (let i = 0, j = poly.length - 1; i < poly.length; j = i++) {
      const xi = poly[i][0], yi = poly[i][1], xj = poly[j][0], yj = poly[j][1];
      if ((yi > y) !== (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) in_ = !in_;
    }
    return in_;
  }
  const area = p => { let a = 0; for (let i = 0, j = p.length - 1; i < p.length; j = i++) a += p[j][0] * p[i][1] - p[i][0] * p[j][1]; return a / 2; };
  function segDist(px, py, a, b) { const dx = b[0] - a[0], dy = b[1] - a[1], l = dx * dx + dy * dy, t = l ? Math.max(0, Math.min(1, ((px - a[0]) * dx + (py - a[1]) * dy) / l)) : 0; return Math.hypot(px - a[0] - t * dx, py - a[1] - t * dy); }
  function selfIntersects(pts) {
    const n = pts.length, ccw = (a, b, c) => (c[1] - a[1]) * (b[0] - a[0]) > (b[1] - a[1]) * (c[0] - a[0]);
    const inter = (a, b, c, d) => ccw(a, c, d) !== ccw(b, c, d) && ccw(a, b, c) !== ccw(a, b, d);
    for (let i = 0; i < n; i++) for (let j = i + 2; j < n; j++) { if (i === 0 && j === n - 1) continue; if (inter(pts[i], pts[(i + 1) % n], pts[j], pts[(j + 1) % n])) return true; }
    return false;
  }

  const MAX_ZONES = 5, MAX_ZONE_PTS = 24;
  function validate(poly, home, zones) {
    if (!poly || poly.length < 3) return 'Das Fahrgebiet braucht mindestens 3 Punkte';
    if (poly.length > MAX_POLY) return `Höchstens ${MAX_POLY} Punkte (es sind ${poly.length})`;
    const F = frame(poly[0]), P = poly.map(F.L);
    if (selfIntersects(P)) return 'Das Fahrgebiet überschneidet sich selbst';
    if (Math.abs(area(P)) < 100) return 'Das Fahrgebiet ist zu klein (unter 100 m²)';
    const Z = (zones || []).map(z => z.map(F.L));
    if (Z.length > MAX_ZONES) return `Höchstens ${MAX_ZONES} Sperrflächen`;
    for (let i = 0; i < Z.length; i++) {
      if (Z[i].length < 3 || Z[i].length > MAX_ZONE_PTS) return `Sperrfläche ${i + 1}: 3 bis ${MAX_ZONE_PTS} Punkte`;
      if (selfIntersects(Z[i])) return `Sperrfläche ${i + 1} überschneidet sich selbst`;
      if (!Z[i].every(q => pip(P, q[0], q[1]))) return `Sperrfläche ${i + 1} liegt nicht ganz im Fahrgebiet`;
    }
    if (home) { const h = F.L(home); if (!pip(P, h[0], h[1])) return 'Home liegt nicht im Fahrgebiet'; if (Z.some(z => pip(z, h[0], h[1]))) return 'Home liegt in einer Sperrfläche'; }
    return null;
  }

  const cache = { fence: null, F: null, P: null, Z: null };
  function local() {
    if (!s.fence) return null;
    if (cache.fence !== s.fence) { cache.fence = s.fence; cache.F = frame(s.fence.poly[0]); cache.P = s.fence.poly.map(cache.F.L); cache.Z = (s.fence.zones || []).map(z => z.map(cache.F.L)); }
    return cache;
  }
  const allowed = (c, x, y) => pip(c.P, x, y) && !c.Z.some(z => pip(z, x, y));
  function inside(p, poly) {
    if (poly) { const F = frame(poly[0]), q = F.L(p); return pip(poly.map(F.L), q[0], q[1]); }
    const c = local(); if (!c) return false; const q = c.F.L(p); return allowed(c, q[0], q[1]);
  }
  function ringDist(rings, x, y) { let best = 1e9; rings.forEach(R => { for (let i = 0; i < R.length; i++) best = Math.min(best, segDist(x, y, R[i], R[(i + 1) % R.length])); }); return best; }
  function distToEdge(p) { const c = local(); if (!c) return 0; const q = c.F.L(p); return ringDist([c.P].concat(c.Z), q[0], q[1]); }
  function legOutside(a, b) {
    const c = local(); if (!c) return true;
    const pa = c.F.L(a), pb = c.F.L(b), len = Math.hypot(pb[0] - pa[0], pb[1] - pa[1]), n = Math.max(2, Math.ceil(len / 3));
    for (let k = 0; k <= n; k++) { const f = k / n; if (!allowed(c, pa[0] + (pb[0] - pa[0]) * f, pa[1] + (pb[1] - pa[1]) * f)) return true; }
    return false;
  }

  /* Kuerzester Weg im Fahrgebiet (ohne Sperrflaechen): Sichtbarkeitsgraph ueber die um MARGIN versetzten Ecken des Randes und der Sperrflaechen, Dijkstra. */
  function route(from, to) {
    const c = local(); if (!c) return null;
    const rings = [c.P].concat(c.Z), nodes = [c.F.L(from), c.F.L(to)];
    if (!allowed(c, nodes[0][0], nodes[0][1]) || !allowed(c, nodes[1][0], nodes[1][1])) return null;
    rings.forEach(R => {
      const n = R.length;
      for (let i = 0; i < n; i++) {
        const a = R[(i + n - 1) % n], b = R[i], d = R[(i + 1) % n];
        const e1 = [b[0] - a[0], b[1] - a[1]], e2 = [d[0] - b[0], d[1] - b[1]], l1 = Math.hypot(...e1) || 1, l2 = Math.hypot(...e2) || 1;
        const n1 = [-e1[1] / l1, e1[0] / l1], n2 = [-e2[1] / l2, e2[0] / l2];
        let bx = n1[0] + n2[0], by = n1[1] + n2[1]; const bl = Math.hypot(bx, by); if (bl < 1e-6) continue; bx /= bl; by /= bl;
        const k = MARGIN / Math.max(0.35, Math.abs(bx * n1[0] + by * n1[1]));
        [[b[0] + bx * k, b[1] + by * k], [b[0] - bx * k, b[1] - by * k]].forEach(q => { if (allowed(c, q[0], q[1]) && ringDist(rings, q[0], q[1]) >= MARGIN * 0.8) nodes.push(q); });
      }
    });
    const free = (A, B, ends) => {
      const len = Math.hypot(B[0] - A[0], B[1] - A[1]), steps = Math.max(2, Math.min(80, Math.ceil(len / 4)));
      for (let k = 1; k < steps; k++) {
        const f = k / steps, x = A[0] + (B[0] - A[0]) * f, y = A[1] + (B[1] - A[1]) * f;
        if (!allowed(c, x, y)) return false;
        if (!ends && ringDist(rings, x, y) < MARGIN * 0.45) return false;
      }
      return true;
    };
    const N = nodes.length, dist = new Array(N).fill(Infinity), prev = new Array(N).fill(-1), done = new Array(N).fill(false); dist[0] = 0;
    for (let it = 0; it < N; it++) {
      let u = -1; for (let i = 0; i < N; i++) if (!done[i] && (u < 0 || dist[i] < dist[u])) u = i;
      if (u < 0 || dist[u] === Infinity) break; done[u] = true; if (u === 1) break;
      for (let v = 0; v < N; v++) {
        if (done[v]) continue; const d = Math.hypot(nodes[v][0] - nodes[u][0], nodes[v][1] - nodes[u][1]);
        if (dist[u] + d < dist[v] && free(nodes[u], nodes[v], u === 0 || v === 1)) { dist[v] = dist[u] + d; prev[v] = u; }
      }
    }
    if (dist[1] === Infinity) return null;
    const pts = []; for (let v = 1; v >= 0; v = prev[v]) { pts.push(nodes[v]); if (v === 0) break; }
    pts.reverse();
    return { pts: pts.map(q => c.F.LL(q[0], q[1])), len: dist[1] };
  }

  M.fence = { MAX_POLY, MAX_ZONES, MAX_ZONE_PTS, MARGIN, frame, validate, inside, legOutside, distToEdge, route };
})();
