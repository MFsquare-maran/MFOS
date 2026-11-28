/* ===================================================================
   view-plan.js  –  Missionsplaner: Vorlagen, Muster im Suchgebiet, Vorschau
   Rechnung: plan.js (M.plan). Karte und Entwurf: view-mission.js (M.planner).
   Gemeinsame Hilfen: M.setPick (ein Klick-Modus auf der Karte zur Zeit),
   M.editRing (Polygon mit ziehbaren Punkten, wird auch vom Fahrgebiet genutzt).
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS, s = M.state, $ = q => document.querySelector(q), P = () => M.plan;
  const ll = p => [p.lat, p.lon];
  const num = (id, d) => { const v = parseFloat($(id).value); return isFinite(v) ? v : d; };

  /* ---------- Klick-Modus auf der Karte (immer nur einer) ---------- */
  let pickOwner = null;
  M.setPick = (owner, fn) => {
    if (fn) { if (pickOwner && pickOwner !== owner) M.emit('pickoff', pickOwner); pickOwner = owner; M.missionPick = fn; }
    else if (pickOwner === owner) { pickOwner = null; M.missionPick = null; }
    const m = M.missionMap && M.missionMap(); if (m) m.getContainer().style.cursor = pickOwner ? 'crosshair' : '';
  };

  /* ---------- Polygon mit Punkten bearbeiten ----------
     ring: Array {lat, lon} (wird veraendert), onChange(): nach jeder Aenderung, opt: {color, fill, min, max, closed} */
  M.editRing = (layer, ring, onChange, opt = {}) => {
    const col = opt.color || '#ff5c6c', min = opt.min || 3, max = opt.max || 100, vcls = opt.cls || 'fc-v';
    if (ring.length >= 3) L.polygon(ring.map(ll), { color: col, weight: opt.weight || 3, fillColor: col, fillOpacity: opt.fill == null ? 0.1 : opt.fill, interactive: false }).addTo(layer);
    else if (ring.length) L.polyline(ring.map(ll), { color: col, weight: 3, dashArray: '6 6', interactive: false }).addTo(layer);
    ring.forEach((p, i) => {
      const mk = L.marker(ll(p), { draggable: true, icon: L.divIcon({ className: '', iconSize: [0, 0], html: `<div class="${vcls}" style="--c:${col}"></div>` }), zIndexOffset: 800 }).addTo(layer);
      mk.on('drag', () => { const q = mk.getLatLng(); ring[i] = { lat: q.lat, lon: q.lng }; });
      mk.on('dragend', () => onChange(true));
      mk.on('dblclick', e => { L.DomEvent.stopPropagation(e); if (ring.length <= 1) return; ring.splice(i, 1); onChange(true); });
    });
    if (ring.length >= 2 && ring.length < max) for (let i = 0; i < ring.length; i++) {
      if (ring.length < 3 && i === ring.length - 1) break;
      const a = ring[i], b = ring[(i + 1) % ring.length], mid = { lat: (a.lat + b.lat) / 2, lon: (a.lon + b.lon) / 2 };
      const mk = L.marker(ll(mid), { icon: L.divIcon({ className: '', iconSize: [0, 0], html: `<div class="fc-m" style="--c:${col}"></div>` }), zIndexOffset: 700 }).addTo(layer);
      mk.on('click', e => { L.DomEvent.stopPropagation(e); ring.splice(i + 1, 0, mid); onChange(true); });
    }
    void min;
  };

  /* ---------- Vorlagen ---------- */
  const TPL = {
    circle: { a: 'Radius', def: 40, b: null, n: 12 },
    eight: { a: 'Radius', def: 40, b: null, n: 20 },
    slalom: { a: 'Breite', def: 30, b: 'Länge', bdef: 120, n: 6 },
    rect: { a: 'Breite', def: 100, b: 'Höhe', bdef: 60, n: null }
  };
  function tplUi() {
    const t = TPL[$('#tpType').value];
    $('#tpALbl').textContent = t.a; $('#tpA').value = t.def;
    $('#tpBf').style.display = t.b ? '' : 'none'; if (t.b) { $('#tpBf').querySelector('label').textContent = t.b; $('#tpB').value = t.bdef; }
    $('#tpNf').style.display = t.n ? '' : 'none'; if (t.n) $('#tpN').value = t.n;
  }
  function tplPoints() {
    const type = $('#tpType').value, at = $('#tpAt').value, c = at === 'boat' ? s.pos : at === 'home' ? M.missionHome() : (() => { const k = M.planner.center(); return { lat: k.lat, lon: k.lng }; })();
    const o = { center: c, angle: num('#tpAng', 0), n: Math.round(num('#tpN', 12)) };
    if (type === 'circle' || type === 'eight') o.r = num('#tpA', 40); else { o.w = num('#tpA', 50); o.h = num('#tpB', 50); }
    return P().templates[type](o);
  }
  $('#tpType').addEventListener('change', tplUi); tplUi();
  const tpAdd = replace => {
    const pts = tplPoints(), cur = M.planner.get().length;
    if (!replace && cur + pts.length > 500) return M.toast('Höchstens 500 Wegpunkte', 'warn');
    replace ? M.planner.set(pts, { fit: true }) : M.planner.append(pts);
    M.toast(`${pts.length} Punkte ${replace ? 'als neuer Kurs' : 'angehängt'}`, 'ok');
  };
  $('#tpAdd').addEventListener('click', () => tpAdd(false)); $('#tpRep').addEventListener('click', () => tpAdd(true));

  /* ---------- Suchgebiet mit Muster ---------- */
  const PKEY = 'mfos-pattern';
  let pd = [], pgDrawing = false, pgLayer = null, pgPrev = null, result = null, timer = 0;
  try { const k = JSON.parse(localStorage.getItem(PKEY) || 'null'); if (k) { pd = k.poly || []; Object.entries(k.f || {}).forEach(([id, v]) => { const e = $('#' + id); if (e) e.value = v; }); } } catch (e) { /* ignore */ }
  const FIELDS = ['pgType', 'pgSpace', 'pgAngle', 'pgMargin', 'pgTurn', 'pgSpeed'];
  const keepPg = () => { try { const f = {}; FIELDS.forEach(id => { f[id] = $('#' + id).value; }); localStorage.setItem(PKEY, JSON.stringify({ poly: pd, f })); } catch (e) { /* ignore */ } };
  const pgMsg = t => { const e = $('#pgMsg'); e.hidden = !t; e.textContent = t || ''; };
  function pgUi() {
    const t = $('#pgType').value; $('#pgAngF').style.display = t === 'spiral' ? 'none' : ''; $('#pgTurnF').style.display = t === 'spiral' ? 'none' : '';
    $('#pgDraw').classList.toggle('armed', pgDrawing); $('#pgDraw').textContent = pgDrawing ? 'Fertig' : 'Punkte setzen'; $('#pgUndo').disabled = !pd.length;
    $('#pgState').textContent = pd.length >= 3 ? `${pd.length} Punkte` : 'kein Gebiet'; $('#pgState').className = 'tag' + (pd.length >= 3 ? ' ok' : '');
  }
  function pgWaypoints() {
    const sp = parseFloat($('#pgSpeed').value);
    return (result ? result.pts : []).map(p => (isFinite(sp) ? { lat: p.lat, lon: p.lon, speed: Math.max(0.5, Math.min(14, sp)) } : { lat: p.lat, lon: p.lon }));
  }
  function pgDraw() {
    const map = M.missionMap && M.missionMap(); if (!map) return;
    if (!pgLayer) pgLayer = L.layerGroup().addTo(map); pgLayer.clearLayers();
    M.editRing(pgLayer, pd, () => { keepPg(); pgUi(); schedule(); pgDraw(); }, { color: '#2cb9f5', fill: 0.08, max: 60, cls: 'fc-v' });
    if (result && result.pts.length) {
      L.polyline(result.pts.map(ll), { color: '#35e0d0', weight: 2, opacity: .9, interactive: false }).addTo(pgLayer);
      result.pts.forEach(p => L.circleMarker(ll(p), { radius: 2.5, color: '#35e0d0', weight: 1, fillOpacity: 1, interactive: false }).addTo(pgLayer));
    }
  }
  function pgCalc() {
    result = null; pgMsg('');
    if (pd.length >= 3) {
      const r = P().survey({ poly: pd, type: $('#pgType').value, spacing: num('#pgSpace', 15), angle: $('#pgAngle').value === '' ? null : num('#pgAngle', 0), margin: num('#pgMargin', 8), turnR: num('#pgTurn', 0), from: s.pos });
      if (!r.pts.length) pgMsg(r.info || 'Es entsteht kein Muster (Gebiet zu klein oder liegt ausserhalb des Fahrgebiets).');
      else {
        result = r; const est = P().estimate(r.pts.map((p, i) => ({ ...p, ...(parseFloat($('#pgSpeed').value) ? { speed: parseFloat($('#pgSpeed').value) } : {}) })), M.missionHome ? M.missionHome() : s.home, null);
        const pct = Math.round(est.ah / (s.params.battCap / 1000) * 100);
        pgMsg((r.cut > 5 ? `ACHTUNG: ${r.cut} % des Suchgebiets liegen ausserhalb des Fahrgebiets oder in Sperrflächen und werden nicht gefahren. ` : '') + `${r.pts.length} Punkte, ${M.fmtDist(est.dist)}, etwa ${M.fmtDur(est.total)}, Akku ${pct} %${r.info ? ' · ' + r.info : ''}` + (r.pts.length > 500 ? ' · ZU VIELE PUNKTE (höchstens 500): Bahnabstand vergrössern' : '') + (est.noWay ? ' · eine Strecke hat keinen Weg im Fahrgebiet' : '') + (num('#pgSpace', 15) < s.params.arriveRadius ? ` · Bahnabstand unter dem Ankunftsradius (${s.params.arriveRadius} m): das Boot kürzt die Wenden ab` : ''));
        if (/Bahnabstand vergr/.test($('#pgMsg').textContent)) result.tooMany = true;
      }
    }
    $('#pgApply').disabled = $('#pgAppend').disabled = !result || result.tooMany; pgDraw();
  }
  const schedule = () => { clearTimeout(timer); timer = setTimeout(pgCalc, 200); };
  FIELDS.forEach(id => $('#' + id).addEventListener('input', () => { keepPg(); pgUi(); schedule(); }));
  function setPgDrawing(on) {
    pgDrawing = on;
    M.setPick('pattern', on ? (e => { if (pd.length >= 60) return pgMsg('Höchstens 60 Punkte'); pd.push({ lat: e.lat, lon: e.lng }); keepPg(); pgUi(); schedule(); pgDraw(); }) : null);
    pgUi();
  }
  M.on('pickoff', o => { if (o === 'pattern') { pgDrawing = false; pgUi(); } });
  $('#pgDraw').addEventListener('click', () => { if (!M.missionMap || !M.missionMap()) return; setPgDrawing(!pgDrawing); });
  $('#pgUndo').addEventListener('click', () => { pd.pop(); keepPg(); pgUi(); schedule(); pgDraw(); });
  $('#pgClear').addEventListener('click', () => { pd = []; setPgDrawing(false); keepPg(); result = null; pgMsg(''); pgUi(); $('#pgApply').disabled = $('#pgAppend').disabled = true; pgDraw(); });
  $('#pgApply').addEventListener('click', () => { const w = pgWaypoints(); if (!w.length) return; M.planner.set(w, { fit: true }); M.toast(`${w.length} Punkte als Kurs übernommen`, 'ok'); });
  $('#pgAppend').addEventListener('click', () => { const w = pgWaypoints(); if (!w.length) return; if (M.planner.get().length + w.length > 500) return M.toast('Höchstens 500 Wegpunkte', 'warn'); M.planner.append(w); M.toast(`${w.length} Punkte angehängt`, 'ok'); });
  M.on('fence', schedule);

  /* ---------- Vorschau (Zeitraffer) ---------- */
  let pv = null;                                                                   // { tl, total, t, raf, marker, last }
  function pvStop() { if (pv) { if (pv.raf) cancelAnimationFrame(pv.raf); pv.marker.remove(); pv = null; } $('#pvPlay').textContent = '▶ Vorschau'; }
  function pvAt(t) {
    const tl = pv.tl; let i = 1; while (i < tl.length - 1 && tl[i].t < t) i++;
    const a = tl[i - 1], b = tl[i], f = b.t > a.t ? Math.max(0, Math.min(1, (t - a.t) / (b.t - a.t))) : 1;
    return { lat: a.lat + (b.lat - a.lat) * f, lon: a.lon + (b.lon - a.lon) * f, ah: a.ah + (b.ah - a.ah) * f, dist: a.dist + (b.dist - a.dist) * f, brg: M.geo.bearing(a, b), hold: b.hold && t >= a.t };
  }
  function pvDraw() {
    const p = pvAt(pv.t), pct = Math.round(p.ah / (s.params.battCap / 1000) * 100);
    pv.marker.setLatLng([p.lat, p.lon]); if (!p.hold && M.setBoatHeading) M.setBoatHeading(pv.marker, p.brg);
    $('#pvInfo').textContent = `${M.fmtDur(pv.t)} von ${M.fmtDur(pv.total)} · ${M.fmtDist(p.dist)} · Akku ${pct} %${p.hold ? ' · wartet' : ''}`;
    $('#pvPos').value = String(Math.round(pv.t / pv.total * 1000));
  }
  function pvFrame(now) {
    if (!pv) return; const dt = pv.last ? (now - pv.last) / 1000 : 0; pv.last = now; pv.t = Math.min(pv.total, pv.t + dt * Number($('#pvSpeed').value));
    pvDraw(); if (pv.t >= pv.total) { pv.raf = 0; $('#pvPlay').textContent = '▶ Vorschau'; return; } pv.raf = requestAnimationFrame(pvFrame);
  }
  function pvStart() {
    const map = M.missionMap && M.missionMap(); if (!map) return;
    const wps = M.missionWps(), tl = wps.length > 1 ? P().timeline(M.planner.get(), M.missionHome(), null) : [];
    if (tl.length < 2 || tl[tl.length - 1].t <= 0) return M.toast('Zum Abspielen braucht der Kurs mindestens zwei Punkte', 'warn');
    pvStop();
    pv = { tl, total: tl[tl.length - 1].t, t: 0, last: 0, raf: 0, marker: L.marker([tl[0].lat, tl[0].lon], { icon: M.mapIcons.boat(false), interactive: false, zIndexOffset: 1200 }).addTo(map) };
    $('#pvPlay').textContent = '■ Stopp'; pvDraw(); pv.raf = requestAnimationFrame(pvFrame);
  }
  $('#pvPlay').addEventListener('click', () => { if (pv && pv.raf) pvStop(); else pvStart(); });
  $('#pvPos').addEventListener('input', () => { if (!pv) { pvStart(); if (pv) { cancelAnimationFrame(pv.raf); pv.raf = 0; $('#pvPlay').textContent = '▶ Vorschau'; } } if (!pv) return; pv.t = Number($('#pvPos').value) / 1000 * pv.total; pvDraw(); });
  M.on('draft', () => { if (pv) pvStop(); $('#pvInfo').textContent = '–'; $('#pvPos').value = '0'; });

  M.on('missionmap', () => { pgDraw(); pgUi(); schedule(); });
  M.on('view', id => { if (id === 'mission') setTimeout(() => { pgDraw(); }, 120); else { if (pgDrawing) setPgDrawing(false); if (pv) pvStop(); } });
  pgUi();
})();
