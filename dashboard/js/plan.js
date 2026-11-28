/* ===================================================================
   plan.js  –  Rechenkern des Missionsplaners (kein DOM)
   -------------------------------------------------------------------
   M.plan:
     resolve(wps, home)        Wegpunkte mit aufgeloestem Home, Einstellungen bleiben erhalten
     legs(wps, home, from)     Abschnitte mit Strecke, Tempo, Wartezeit, Umweg im Fahrgebiet
     estimate(wps, home, from) Strecke, Dauer, Akku (Ah), Rueckweg, Reserve
     timeline(…)               Weg als Linie mit Zeit je Punkt (fuer die Vorschau)
     move / rotate / mirror / reverse / duplicate   Werkzeuge fuer Auswahl
     templates                 Kreis, Acht, Slalom, Rechteck
     survey(opts)              Muster im Suchgebiet: Bahnen, Gitter, Konturen
   Einstellungen je Wegpunkt (Abschnitt ZU diesem Punkt): speed (km/h), radius (m),
   hold (s Warten bei Ankunft), light (0-5). Fehlt ein Wert, gilt die Missions-Voreinstellung.
   Vertrag: docs/schnittstelle.md 5 (setMission) und 6c (Planer).
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS, s = M.state;
  const EARTH = 111320, DEG = Math.PI / 180, TOP = 14;                      // 14 km/h bei 100 % Gas (Annahme, nicht gemessen)
  const frame = o => { const k = Math.cos(o.lat * DEG) * EARTH; return { L: p => [(p.lon - o.lon) * k, (p.lat - o.lat) * EARTH], LL: (x, y) => ({ lat: o.lat + y / EARTH, lon: o.lon + x / k }) }; };
  const EXTRA = ['speed', 'radius', 'hold', 'light'];
  const extras = w => { const o = {}; EXTRA.forEach(k => { if (w[k] != null && w[k] !== '') o[k] = w[k]; }); return o; };
  const isPt = w => w && !w.home && isFinite(w.lat);

  function resolve(wps, home) { return wps.map(w => (w.home ? { lat: home.lat, lon: home.lon, home: true, ...extras(w) } : { ...w })); }

  /* ---------- Schaetzung ---------- */
  const legKmh = w => Math.max(0.5, Math.min(w && w.speed != null ? w.speed : s.params.cruiseSpeed, s.params.maxThrottle / 100 * TOP));
  const ampere = (kmh, light) => 0.9 + (light ? 0.25 : 0) + Math.pow(kmh / TOP, 1.6) * 14;              // gleiches Modell wie die Simulation

  function legs(wps, home, from) {
    const r = resolve(wps, home), out = []; let prev = from || null, light = 0;
    r.forEach((w, i) => {
      if (w.light != null) light = w.light;
      if (prev) {
        let pts = [prev, w], dist = M.geo.dist(prev, w), detour = false;
        if (s.fence && M.fence && M.fence.legOutside(prev, w)) {
          const rt = M.fence.route(prev, w);
          if (rt) { pts = rt.pts; dist = rt.len; detour = true; } else { detour = null; }                // null: kein Weg im Fahrgebiet
        }
        const kmh = legKmh(w), time = dist / (kmh / 3.6);
        out.push({ i, from: prev, to: w, pts, dist, kmh, time, hold: w.hold || 0, detour, a: ampere(kmh, light) });
      }
      prev = w;
    });
    return out;
  }
  function estimate(wps, home, from) {
    const L = legs(wps, home, from), r = resolve(wps, home); let dist = 0, time = 0, hold = 0, ah = 0;
    L.forEach(l => { dist += l.dist; time += l.time; hold += l.hold; ah += l.a * (l.time / 3600) + 0.9 * (l.hold / 3600); });
    const rounds = s.params.loop ? (s.params.loopCount || 0) : 1;
    let closing = null;                                                                                       // Schleife: letzter Punkt zurueck zum ersten
    if (s.params.loop && r.length > 2) closing = legs([r[r.length - 1], r[0]], home, null)[0] || null;
    // Rueckweg vom letzten Punkt nach Home (im Fahrgebiet, falls vorhanden)
    let back = null;
    if (r.length) {
      const last = r[r.length - 1]; let d = M.geo.dist(last, home), ok = true;
      if (s.fence && M.fence) { const rt = M.fence.route(last, home); if (rt) d = rt.len; else ok = false; }
      const kmh = Math.min(s.params.cruiseSpeed, s.params.maxThrottle / 100 * TOP); back = { dist: d, time: d / (kmh / 3.6), ah: ampere(kmh, 0) * (d / (kmh / 3.6) / 3600), ok };
    }
    if (closing) { dist += closing.dist; time += closing.time; ah += closing.a * (closing.time / 3600); }
    const noWay = L.some(l => l.detour === null);
    return { legs: L, dist, time, hold, ah, closing, back, noWay, rounds, total: time + hold };
  }
  /* Akku-Reserve: genug fuer Kurs (alle Runden) + Rueckweg + Reserve in Prozent der Kapazitaet? */
  function battery(est) {
    const have = Math.max(0, s.params.battCap - s.power.mah) / 1000;                                         // Ah
    const rounds = est.rounds === 0 ? 1 : Math.max(1, est.rounds);
    const need = est.ah * rounds + (est.back ? est.back.ah : 0), reserve = s.params.reserve / 100 * (s.params.battCap / 1000);
    return { have, need, reserve, state: have >= need + reserve ? 'ok' : have >= need ? 'warn' : 'fail' };
  }
  /* Weg als Linie mit Zeitstempeln: fuer die Vorschau (Hold = Stillstand) */
  function timeline(wps, home, from) {
    const L = legs(wps, home, from), tl = []; let t = 0, ah = 0, dist = 0;
    if (from) tl.push({ lat: from.lat, lon: from.lon, t: 0, ah: 0, dist: 0, i: -1 });
    L.forEach(l => {
      const v = l.kmh / 3.6; let seg = 0;
      for (let k = 1; k < l.pts.length; k++) {
        const d = M.geo.dist(l.pts[k - 1], l.pts[k]); t += d / v; dist += d; seg += d; ah += l.a * (d / v / 3600);
        tl.push({ lat: l.pts[k].lat, lon: l.pts[k].lon, t, ah, dist, i: l.i, last: k === l.pts.length - 1 });
      }
      if (l.hold) { t += l.hold; ah += 0.9 * (l.hold / 3600); tl.push({ lat: l.to.lat, lon: l.to.lon, t, ah, dist, i: l.i, hold: true, last: true }); }
    });
    return tl;
  }

  /* ---------- Werkzeuge (auf Auswahl; leere Auswahl = alle) ---------- */
  const sel = (wps, idxs) => (idxs && idxs.length ? idxs : wps.map((_, i) => i)).filter(i => isPt(wps[i]));
  function centroid(wps, ids) { let x = 0, y = 0; ids.forEach(i => { x += wps[i].lon; y += wps[i].lat; }); return { lat: y / ids.length, lon: x / ids.length }; }
  function move(wps, idxs, east, north) {
    const ids = sel(wps, idxs); if (!ids.length) return wps;
    return wps.map((w, i) => { if (!ids.includes(i)) return w; const F = frame(w), q = F.LL(east, north); return { ...w, lat: q.lat, lon: q.lon }; });
  }
  function rotate(wps, idxs, deg) {
    const ids = sel(wps, idxs); if (ids.length < 1) return wps; const c = centroid(wps, ids), F = frame(c), a = deg * DEG, ca = Math.cos(a), sa = Math.sin(a);
    return wps.map((w, i) => { if (!ids.includes(i)) return w; const [x, y] = F.L(w), q = F.LL(x * ca + y * sa, -x * sa + y * ca); return { ...w, lat: q.lat, lon: q.lon }; });       // positiv = im Uhrzeigersinn
  }
  function mirror(wps, idxs, axis) {
    const ids = sel(wps, idxs); if (!ids.length) return wps; const c = centroid(wps, ids), F = frame(c);
    return wps.map((w, i) => { if (!ids.includes(i)) return w; const [x, y] = F.L(w), q = axis === 'ns' ? F.LL(-x, y) : F.LL(x, -y); return { ...w, lat: q.lat, lon: q.lon }; });            // 'ns' = an der Nord-Sued-Achse, 'ew' = an der Ost-West-Achse
  }
  const reverse = wps => wps.slice().reverse();
  function duplicate(wps, idxs) {
    const ids = sel(wps, idxs); if (!ids.length) return wps;
    return wps.concat(ids.map(i => { const w = wps[i], F = frame(w), q = F.LL(12, 12); return { ...w, lat: q.lat, lon: q.lon }; }));
  }

  /* ---------- Vorlagen ---------- */
  const rot = (x, y, a) => [x * Math.cos(a) + y * Math.sin(a), -x * Math.sin(a) + y * Math.cos(a)];          // a im Uhrzeigersinn (rad)
  const templates = {
    circle: o => { const F = frame(o.center), n = o.n || 12, out = []; for (let k = 0; k < n; k++) { const a = k / n * 2 * Math.PI, [x, y] = rot(o.r * Math.sin(a), o.r * Math.cos(a), (o.angle || 0) * DEG); out.push(F.LL(x, y)); } return out; },
    eight: o => { const F = frame(o.center), n = o.n || 20, out = []; for (let k = 0; k < n; k++) { const t = k / n * 2 * Math.PI, [x, y] = rot(o.r * Math.sin(2 * t), o.r * Math.sin(t), (o.angle || 0) * DEG); out.push(F.LL(x, y)); } return out; },
    slalom: o => { const F = frame(o.center), k = Math.max(2, o.n || 6), out = []; for (let i = 0; i < k; i++) { const f = k === 1 ? 0 : i / (k - 1) - 0.5, [x, y] = rot((i % 2 ? 1 : -1) * o.w / 2, f * o.h, (o.angle || 0) * DEG); out.push(F.LL(x, y)); } return out; },
    rect: o => { const F = frame(o.center); return [[-1, -1], [1, -1], [1, 1], [-1, 1]].map(([a, b]) => { const [x, y] = rot(a * o.w / 2, b * o.h / 2, (o.angle || 0) * DEG); return F.LL(x, y); }); }
  };

  /* ---------- Muster im Suchgebiet ---------- */
  const pip = (poly, x, y) => { let in_ = false; for (let i = 0, j = poly.length - 1; i < poly.length; j = i++) { const xi = poly[i][0], yi = poly[i][1], xj = poly[j][0], yj = poly[j][1]; if ((yi > y) !== (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) in_ = !in_; } return in_; };
  const area = p => { let a = 0; for (let i = 0, j = p.length - 1; i < p.length; j = i++) a += p[j][0] * p[i][1] - p[i][0] * p[j][1]; return a / 2; };
  function bestAngle(P) {                                                                                         // Richtung der laengsten Kante (Bahnen parallel dazu = wenige Wenden)
    let best = 0, bl = 0; for (let i = 0; i < P.length; i++) { const a = P[i], b = P[(i + 1) % P.length], l = Math.hypot(b[0] - a[0], b[1] - a[1]); if (l > bl) { bl = l; best = Math.atan2(b[0] - a[0], b[1] - a[1]) / DEG; } } return ((best % 180) + 180) % 180;
  }
  function lanes(P, angle, spacing, margin, turnR, ok, startHint) {
    const a = (angle - 90) * DEG, R = P.map(([x, y]) => rot(x, y, a));                                                   // rotiert: Bahnen laufen entlang x
    let ymin = Infinity, ymax = -Infinity; R.forEach(p => { ymin = Math.min(ymin, p[1]); ymax = Math.max(ymax, p[1]); });
    const ln = []; for (let y = ymin + margin; y <= ymax - margin + 1e-6; y += spacing) {
      const xs = []; for (let i = 0, j = R.length - 1; i < R.length; j = i++) { const A = R[j], B = R[i]; if ((A[1] > y) !== (B[1] > y)) xs.push(A[0] + (y - A[1]) * (B[0] - A[0]) / (B[1] - A[1])); }
      xs.sort((p, q) => p - q); const segs = [];
      for (let k = 0; k + 1 < xs.length; k += 2) {
        const x0 = xs[k] + margin, x1 = xs[k + 1] - margin; if (x1 - x0 < 2) continue;
        let cur = null; for (let x = x0; x <= x1 + 1e-6; x += 2) {                                               // am Fahrgebiet und an Sperrflaechen abschneiden
          const [ux, uy] = rot(Math.min(x, x1), y, -a), good = ok(ux, uy);
          if (good) { if (!cur) cur = [Math.min(x, x1), Math.min(x, x1)]; else cur[1] = Math.min(x, x1); } else if (cur) { if (cur[1] - cur[0] >= 3) segs.push(cur); cur = null; }
        }
        if (cur && cur[1] - cur[0] >= 3) segs.push(cur);
      }
      ln.push({ y, segs });
    }
    const step = Math.max(1, Math.ceil(2 * turnR / Math.max(spacing, 0.5))), order = [];                          // enge Bahnen: Bahnen ueberspringen, damit der Wendekreis reicht
    for (let o = 0; o < step; o++) for (let k = o; k < ln.length; k += step) order.push(ln[k]);
    const pts = []; let dir = 1;
    order.forEach(l => { const segs = dir > 0 ? l.segs : l.segs.slice().reverse(); segs.forEach(sg => { const A = [sg[0], l.y], B = [sg[1], l.y]; (dir > 0 ? [A, B] : [B, A]).forEach(q => pts.push(rot(q[0], q[1], -a))); }); if (l.segs.length) dir = -dir; });
    if (startHint && pts.length > 3) {                                                                            // an der Seite beginnen, die dem Startpunkt am naechsten liegt
      const d0 = Math.hypot(pts[0][0] - startHint[0], pts[0][1] - startHint[1]), d1 = Math.hypot(pts[pts.length - 1][0] - startHint[0], pts[pts.length - 1][1] - startHint[1]);
      if (d1 < d0) pts.reverse();
    }
    return pts;
  }

  function dt1d(f, n, d, v, z) {
    let k = 0; v[0] = 0; z[0] = -Infinity; z[1] = Infinity;
    for (let q = 1; q < n; q++) { let sx = ((f[q] + q * q) - (f[v[k]] + v[k] * v[k])) / (2 * q - 2 * v[k]); while (sx <= z[k]) { k--; sx = ((f[q] + q * q) - (f[v[k]] + v[k] * v[k])) / (2 * q - 2 * v[k]); } k++; v[k] = q; z[k] = sx; z[k + 1] = Infinity; }
    k = 0; for (let q = 0; q < n; q++) { while (z[k + 1] < q) k++; d[q] = (q - v[k]) * (q - v[k]) + f[v[k]]; }
  }
  function distFromOutside(inside, W, H) {                                                                        // Abstand (Zellen) jeder Innen-Zelle zur naechsten Aussen-Zelle
    const INF = 1e12, f = new Float64Array(W * H), out = new Float32Array(W * H), n = Math.max(W, H), col = new Float64Array(n), d = new Float64Array(n), v = new Int32Array(n), z = new Float64Array(n + 1);
    for (let i = 0; i < W * H; i++) f[i] = inside[i] ? INF : 0;
    for (let x = 0; x < W; x++) { for (let y = 0; y < H; y++) col[y] = f[y * W + x]; dt1d(col, H, d, v, z); for (let y = 0; y < H; y++) f[y * W + x] = d[y]; }
    for (let y = 0; y < H; y++) { for (let x = 0; x < W; x++) col[x] = f[y * W + x]; dt1d(col, W, d, v, z); for (let x = 0; x < W; x++) out[y * W + x] = Math.sqrt(d[x]); }
    return out;
  }
  const MS_TABLE = { 1: [[3, 0]], 2: [[0, 1]], 3: [[3, 1]], 4: [[1, 2]], 5: [[3, 0], [1, 2]], 6: [[0, 2]], 7: [[3, 2]], 8: [[2, 3]], 9: [[0, 2]], 10: [[0, 1], [2, 3]], 11: [[1, 2]], 12: [[1, 3]], 13: [[0, 1]], 14: [[3, 0]] };
  function contourLoops(F, W, H, level, cell, x0, y0) {                                                          // Marching Squares bei F = level, Schleifen in Metern
    const segs = [], px = i => x0 + (i + 0.5) * cell, py = j => y0 + (j + 0.5) * cell, lerp = (a, b) => (a - level) / ((a - level) - (b - level));
    for (let j = 0; j < H - 1; j++) for (let i = 0; i < W - 1; i++) {
      const a = F[j * W + i], b = F[j * W + i + 1], c = F[(j + 1) * W + i + 1], d = F[(j + 1) * W + i];
      const idx = (a > level ? 1 : 0) | (b > level ? 2 : 0) | (c > level ? 4 : 0) | (d > level ? 8 : 0); if (idx === 0 || idx === 15) continue;
      const xa = px(i), xb = px(i + 1), ya = py(j), yb = py(j + 1);
      const e = [[xa + (xb - xa) * lerp(a, b), ya], [xb, ya + (yb - ya) * lerp(b, c)], [xa + (xb - xa) * lerp(d, c), yb], [xa, ya + (yb - ya) * lerp(a, d)]];
      const T = MS_TABLE[idx];
      for (let m = 0; m < T.length; m++) segs.push([e[T[m][0]], e[T[m][1]]]);
    }
    const key = p => Math.round(p[0] * 20) + ',' + Math.round(p[1] * 20), adj = new Map();
    segs.forEach((sg, i) => sg.forEach(p => { const k = key(p); if (!adj.has(k)) adj.set(k, []); adj.get(k).push(i); }));
    const used = new Uint8Array(segs.length), loops = [];
    for (let i = 0; i < segs.length; i++) {
      if (used[i]) continue; used[i] = 1; const loop = [segs[i][0]]; let cur = segs[i][1];
      for (let g = 0; g < 100000; g++) { loop.push(cur); const nx = (adj.get(key(cur)) || []).find(k => !used[k]); if (nx === undefined) break; used[nx] = 1; cur = key(segs[nx][0]) === key(cur) ? segs[nx][1] : segs[nx][0]; }
      if (loop.length > 6) loops.push(loop.slice(0, -1));
    }
    return loops;
  }
  function dp(pts, tol) {
    if (pts.length < 3) return pts.slice(); const keep = new Uint8Array(pts.length); keep[0] = keep[pts.length - 1] = 1; const st = [[0, pts.length - 1]];
    const sd = (p, a, b) => { const dx = b[0] - a[0], dy = b[1] - a[1], l = dx * dx + dy * dy, t = l ? Math.max(0, Math.min(1, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / l)) : 0; return Math.hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy); };
    while (st.length) { const [a, b] = st.pop(); let m = -1, id = -1; for (let i = a + 1; i < b; i++) { const d = sd(pts[i], pts[a], pts[b]); if (d > m) { m = d; id = i; } } if (m > tol) { keep[id] = 1; st.push([a, id], [id, b]); } }
    return pts.filter((_, i) => keep[i]);
  }
  function contours(P, spacing, margin, ok, startHint) {   // Schleifen im gleichen Abstand zum Rand (Zwischenschritt der Schnecke)
    let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity; P.forEach(p => { x0 = Math.min(x0, p[0]); y0 = Math.min(y0, p[1]); x1 = Math.max(x1, p[0]); y1 = Math.max(y1, p[1]); });
    const cell = Math.max(1, Math.min(8, Math.max(Math.max(x1 - x0, y1 - y0) / 450, spacing / 4))), W = Math.ceil((x1 - x0) / cell) + 2, H = Math.ceil((y1 - y0) / cell) + 2; x0 -= cell; y0 -= cell;
    const inside = new Uint8Array(W * H); for (let j = 0; j < H; j++) for (let i = 0; i < W; i++) { const x = x0 + (i + 0.5) * cell, y = y0 + (j + 0.5) * cell; inside[j * W + i] = pip(P, x, y) && ok(x, y) ? 1 : 0; }
    const D = distFromOutside(inside, W, H).map(v => v * cell), rings = []; let prevC = startHint || null;
    for (let lev = margin + cell * 0.5, k = 0; k < 400; lev += spacing, k++) {                                     // je Stufe die groesste Schleife (bei Einschnuerungen geht die Schnecke in den groessten Teil)
      const loops = contourLoops(D, W, H, lev, cell, x0, y0).map(l => ({ l, a: Math.abs(area(l)) })).filter(o => o.a > spacing * spacing).sort((p, q) => q.a - p.a);
      if (!loops.length) break;
      let r = dp(loops[0].l.concat([loops[0].l[0]]), Math.max(0.8, cell * 0.8)).slice(0, -1); if (area(r) < 0) r = r.reverse();     // alle im Uhrzeigersinn
      let best = 0, bd = Infinity; if (prevC) r.forEach((q, i) => { const d = Math.hypot(q[0] - prevC[0], q[1] - prevC[1]); if (d < bd) { bd = d; best = i; } });
      r = r.slice(best).concat(r.slice(0, best)); rings.push(r); prevC = r[0];                                      // jede Schleife beginnt dort, wo die vorige begann
    }
    return rings;
  }
  /* Schnecke: Schleifen von aussen nach innen, stetig ineinander ueberblendet (kein Absatz zwischen den Runden) */
  function spiral(P, spacing, margin, ok, startHint) {
    const rings = contours(P, spacing, margin, ok, startHint); if (!rings.length) return [];
    const prep = r => { const cum = [0]; for (let i = 0; i < r.length; i++) cum.push(cum[i] + Math.hypot(r[(i + 1) % r.length][0] - r[i][0], r[(i + 1) % r.length][1] - r[i][1])); return { r, cum, tot: cum[r.length] }; };
    const at = (q, tt) => {                                                                                         // Punkt bei Anteil tt (0..1) des Umfangs (binaere Suche)
      const d = tt * q.tot; let lo = 0, hi = q.r.length - 1; while (lo < hi) { const mid = (lo + hi + 1) >> 1; if (q.cum[mid] <= d) lo = mid; else hi = mid - 1; }
      const a = q.r[lo], b = q.r[(lo + 1) % q.r.length], l = q.cum[lo + 1] - q.cum[lo], f = l ? Math.min(1, (d - q.cum[lo]) / l) : 0; return [a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f];
    };
    const Q = rings.map(prep), out = [];
    for (let k = 0; k < rings.length - 1; k++) {
      const m = Math.max(12, Math.min(160, Math.round(Q[k].tot / Math.max(spacing * 1.2, 4))));
      for (let i = 0; i < m; i++) { const tt = i / m, A = at(Q[k], tt), B = at(Q[k + 1], tt); out.push([A[0] + (B[0] - A[0]) * tt, A[1] + (B[1] - A[1]) * tt]); }
    }
    const last = rings[rings.length - 1]; last.forEach(q => out.push(q));
    return dp(out, Math.max(0.6, spacing * 0.08));
  }
  /* Erlaubter Bereich (Fahrgebiet ohne Sperrflaechen, mit Randabstand) als Raster im Muster-Koordinatensystem: danach ist jede Abfrage O(1) */
  function allowedMask(F, fence, P, edge) {
    let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity; P.forEach(p => { x0 = Math.min(x0, p[0]); y0 = Math.min(y0, p[1]); x1 = Math.max(x1, p[0]); y1 = Math.max(y1, p[1]); });
    const cell = Math.max(1, Math.min(6, Math.max(x1 - x0, y1 - y0) / 700)); x0 -= 2 * cell; y0 -= 2 * cell;
    const W = Math.ceil((x1 - x0) / cell) + 3, H = Math.ceil((y1 - y0) / cell) + 3, mask = new Uint8Array(W * H);
    const fill = (ring, val) => {
      const R = ring.map(F.L);
      for (let j = 0; j < H; j++) {
        const y = y0 + (j + 0.5) * cell, xs = [];
        for (let i = 0, k = R.length - 1; i < R.length; k = i++) { const a = R[k], b = R[i]; if ((a[1] > y) !== (b[1] > y)) xs.push(a[0] + (y - a[1]) * (b[0] - a[0]) / (b[1] - a[1])); }
        xs.sort((p, q) => p - q);
        for (let k = 0; k + 1 < xs.length; k += 2) { const i0 = Math.max(0, Math.ceil((xs[k] - x0) / cell - 0.5)), i1 = Math.min(W - 1, Math.floor((xs[k + 1] - x0) / cell - 0.5)); for (let i = i0; i <= i1; i++) mask[j * W + i] = val; }
      }
    };
    fill(fence.poly, 1); (fence.zones || []).forEach(z => fill(z, 0));
    let m = mask;
    if (edge >= cell) { const D = distFromOutside(mask, W, H); m = new Uint8Array(W * H); for (let i = 0; i < W * H; i++) m[i] = mask[i] && D[i] * cell >= edge ? 1 : 0; }
    return (x, y) => { const i = Math.floor((x - x0) / cell), j = Math.floor((y - y0) / cell); return i >= 0 && j >= 0 && i < W && j < H && m[j * W + i] === 1; };
  }
  /* survey({ poly:[{lat,lon}], type:'lanes'|'spiral', spacing, angle|null, margin, turnR, from:{lat,lon}|null }) -> {pts:[{lat,lon}], info} */
  function survey(o) {
    const F = frame(o.poly[0]), P = o.poly.map(F.L), spacing = Math.max(1, o.spacing || 10), margin = Math.max(0, o.margin || 0), turnR = Math.max(0, o.turnR || 0);
    const fence = s.fence && M.fence ? M.fence : null;
    const ok = fence ? allowedMask(F, s.fence, P, Math.min(margin, 3)) : () => true;
    const hint = o.from ? F.L(o.from) : null;
    if (Math.abs(area(P)) < 100) return { pts: [], info: 'Das Suchgebiet ist zu klein' };
    let pts = [], info = '';
    if (o.type === 'spiral') pts = spiral(P, spacing, margin, ok, hint);
    else {
      const a = o.angle == null || o.angle === '' ? bestAngle(P) : +o.angle;
      pts = lanes(P, a, spacing, margin, turnR, ok, hint);
      info = `Bahnrichtung ${Math.round(a)}°` + (spacing < 2 * turnR ? `, jede ${Math.ceil(2 * turnR / spacing)}. Bahn (Wendekreis)` : '');
    }
    let tot = 0, okc = 0; { let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity; P.forEach(p => { x0 = Math.min(x0, p[0]); y0 = Math.min(y0, p[1]); x1 = Math.max(x1, p[0]); y1 = Math.max(y1, p[1]); }); const st = Math.max(3, Math.max(x1 - x0, y1 - y0) / 60); for (let x = x0; x <= x1; x += st) for (let y = y0; y <= y1; y += st) if (pip(P, x, y)) { tot++; if (ok(x, y)) okc++; } }
    const cut = tot ? Math.round((1 - okc / tot) * 100) : 0;
    return { pts: pts.map(p => F.LL(p[0], p[1])), info, cut };
  }

  M.plan = { EXTRA, TOP, frame, extras, isPt, resolve, legs, estimate, battery, timeline, move, rotate, mirror, reverse, duplicate, templates, survey, legKmh, ampere };
})();
