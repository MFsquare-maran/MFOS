/* ===================================================================
   fence.js  –  Fahrgebiet («Netz»): Pflichtgrenze, in der sich das Boot bewegen darf
   -------------------------------------------------------------------
   Der Besitzer zeichnet das Polygon selbst im Missionsplaner (js/view-fence.js).
   Reine Rechnung, kein DOM. M.fence:
     validate(poly, home)   Fehlertext oder null (3 bis 100 Punkte, keine Selbstueberschneidung, Home drin)
     inside(p)              Punkt im Fahrgebiet? (ohne Fahrgebiet: false)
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

  function validate(poly, home) {
    if (!poly || poly.length < 3) return 'Das Fahrgebiet braucht mindestens 3 Punkte';
    if (poly.length > MAX_POLY) return `Höchstens ${MAX_POLY} Punkte (es sind ${poly.length})`;
    const F = frame(poly[0]), P = poly.map(F.L);
    if (selfIntersects(P)) return 'Das Fahrgebiet überschneidet sich selbst';
    if (Math.abs(area(P)) < 100) return 'Das Fahrgebiet ist zu klein (unter 100 m²)';
    if (home) { const h = F.L(home); if (!pip(P, h[0], h[1])) return 'Home liegt nicht im Fahrgebiet'; }
    return null;
  }

  const cache = { poly: null, F: null, P: null };
  function local() {
    if (!s.fence) return null;
    if (cache.poly !== s.fence.poly) { cache.poly = s.fence.poly; cache.F = frame(s.fence.poly[0]); cache.P = s.fence.poly.map(cache.F.L); }
    return cache;
  }
  function inside(p, poly) {
    if (poly) { const F = frame(poly[0]), q = F.L(p); return pip(poly.map(F.L), q[0], q[1]); }
    const c = local(); if (!c) return false; const q = c.F.L(p); return pip(c.P, q[0], q[1]);
  }
  function distToEdge(p) {
    const c = local(); if (!c) return 0; const q = c.F.L(p); let best = 1e9;
    for (let i = 0; i < c.P.length; i++) best = Math.min(best, segDist(q[0], q[1], c.P[i], c.P[(i + 1) % c.P.length]));
    return best;
  }
  function legOutside(a, b) {
    const c = local(); if (!c) return true;
    const pa = c.F.L(a), pb = c.F.L(b), len = Math.hypot(pb[0] - pa[0], pb[1] - pa[1]), n = Math.max(2, Math.ceil(len / 3));
    for (let k = 0; k <= n; k++) { const f = k / n; if (!pip(c.P, pa[0] + (pb[0] - pa[0]) * f, pa[1] + (pb[1] - pa[1]) * f)) return true; }
    return false;
  }

  /* Kuerzester Weg im Fahrgebiet: Sichtbarkeitsgraph ueber die um MARGIN nach innen versetzten Eckpunkte, Dijkstra. */
  function route(from, to) {
    const c = local(); if (!c) return null;
    const P = c.P, n = P.length, ori = area(P) > 0 ? 1 : -1, nodes = [c.F.L(from), c.F.L(to)];
    if (!pip(P, nodes[0][0], nodes[0][1]) || !pip(P, nodes[1][0], nodes[1][1])) return null;
    for (let i = 0; i < n; i++) {                                                        // nach innen versetzte Ecken
      const a = P[(i + n - 1) % n], b = P[i], d = P[(i + 1) % n];
      const e1 = [b[0] - a[0], b[1] - a[1]], e2 = [d[0] - b[0], d[1] - b[1]], l1 = Math.hypot(...e1) || 1, l2 = Math.hypot(...e2) || 1;
      const n1 = [-ori * e1[1] / l1, ori * e1[0] / l1], n2 = [-ori * e2[1] / l2, ori * e2[0] / l2];        // nach innen zeigende Normalen
      let bx = n1[0] + n2[0], by = n1[1] + n2[1]; const bl = Math.hypot(bx, by); if (bl < 1e-6) continue; bx /= bl; by /= bl;
      const k = MARGIN / Math.max(0.35, bx * n1[0] + by * n1[1]), q = [b[0] + bx * k, b[1] + by * k];
      if (pip(P, q[0], q[1])) nodes.push(q);
    }
    const free = (A, B) => {                                                              // Strecke bleibt im Gebiet und haelt Abstand zum Rand
      const len = Math.hypot(B[0] - A[0], B[1] - A[1]), steps = Math.max(2, Math.min(60, Math.ceil(len / 4)));
      for (let k = 1; k < steps; k++) {
        const f = k / steps, x = A[0] + (B[0] - A[0]) * f, y = A[1] + (B[1] - A[1]) * f;
        if (!pip(P, x, y)) return false;
        for (let i = 0; i < n; i++) if (segDist(x, y, P[i], P[(i + 1) % n]) < MARGIN * 0.45) return false;
      }
      return true;
    };
    const N = nodes.length, dist = new Array(N).fill(Infinity), prev = new Array(N).fill(-1), done = new Array(N).fill(false); dist[0] = 0;
    for (let it = 0; it < N; it++) {
      let u = -1; for (let i = 0; i < N; i++) if (!done[i] && (u < 0 || dist[i] < dist[u])) u = i;
      if (u < 0 || dist[u] === Infinity) break; done[u] = true; if (u === 1) break;
      for (let v = 0; v < N; v++) {
        if (done[v]) continue; const d = Math.hypot(nodes[v][0] - nodes[u][0], nodes[v][1] - nodes[u][1]);
        if (dist[u] + d < dist[v] && (u === 0 && v === 1 ? legFreeEnds(nodes[u], nodes[v]) : free(nodes[u], nodes[v]))) { dist[v] = dist[u] + d; prev[v] = u; }
      }
    }
    function legFreeEnds(A, B) { const len = Math.hypot(B[0] - A[0], B[1] - A[1]), steps = Math.max(2, Math.min(60, Math.ceil(len / 4))); for (let k = 1; k < steps; k++) { const f = k / steps; if (!pip(P, A[0] + (B[0] - A[0]) * f, A[1] + (B[1] - A[1]) * f)) return false; } return true; }
    if (dist[1] === Infinity) return null;
    const pts = []; for (let v = 1; v >= 0; v = prev[v]) { pts.push(nodes[v]); if (v === 0) break; }
    pts.reverse();
    return { pts: pts.map(q => c.F.LL(q[0], q[1])), len: dist[1] };
  }

  M.fence = { MAX_POLY, MARGIN, frame, validate, inside, legOutside, distToEdge, route };
})();
