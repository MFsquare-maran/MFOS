/* ===================================================================
   view-mission.js  –  Missionsplaner
   Wegpunkte per Klick setzen, ziehen, auf der Linie einfuegen, sortieren;
   Einstellungen je Abschnitt (Tempo, Radius, Warten, Licht); Auswahl,
   Rueckgaengig, Werkzeuge; senden und als Kurs speichern.
   Rechnung: plan.js. Muster, Vorlagen, Vorschau: view-plan.js.
   Fahrgebiet: view-fence.js.  Vertrag: docs/schnittstelle.md 5 und 6c.
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS, s = M.state, $ = M.$, P = () => M.plan;
  const MAX_WPS = 500;
  let map, homeMk, markers = [], rg, legLayer;
  let draft = M.clone(s.mission.wps);
  let loaded = s.mission.courseId ? { id: s.mission.courseId, name: s.mission.name } : null;   // Kurs, aus dem der Entwurf stammt
  let pendingFit = false, expanded = -1;
  const selected = new Set(), hist = { undo: [], redo: [] };
  const PKEY = 'mfos-planner';
  try { const k = JSON.parse(localStorage.getItem(PKEY) || 'null'); if (k && Array.isArray(k.draft)) { draft = k.draft; loaded = k.loaded || null; } } catch (e) { /* ignore */ }
  const keepPlanner = () => { try { localStorage.setItem(PKEY, JSON.stringify({ draft, loaded, name: $('#mName') ? $('#mName').value : '', home: homeDraft })); } catch (e) { /* ignore */ } };
  const dirty = () => JSON.stringify(draft) !== JSON.stringify(s.mission.wps);
  const fromDisp = v => (M.spdUnit() === 'm/s' ? v * 3.6 : v);

  /* ---------- Verlauf (Rueckgaengig / Wiederholen) ---------- */
  const snap = () => JSON.stringify(draft);
  function pushUndo() { hist.undo.push(snap()); if (hist.undo.length > 60) hist.undo.shift(); hist.redo.length = 0; }
  function mut(fn) { pushUndo(); fn(); selected.forEach(i => { if (i >= draft.length) selected.delete(i); }); render(); M.emit('draft'); }
  function undo() { if (!hist.undo.length) return; hist.redo.push(snap()); draft = JSON.parse(hist.undo.pop()); selected.clear(); expanded = -1; render(); M.emit('draft'); }
  function redo() { if (!hist.redo.length) return; hist.undo.push(snap()); draft = JSON.parse(hist.redo.pop()); selected.clear(); expanded = -1; render(); M.emit('draft'); }

  /* ---------- Home-Position ---------- */
  let homeDraft = { ...s.home }, picking = false;
  try { const k = JSON.parse(localStorage.getItem(PKEY) || 'null'); if (k && k.home && isFinite(k.home.lat)) homeDraft = k.home; } catch (e) { /* ignore */ }
  const homeDirty = () => homeDraft.lat !== s.home.lat || homeDraft.lon !== s.home.lon;
  function renderHome() {
    ['hLat', 'hLon'].forEach(id => {
      const el = $('#' + id), v = homeDraft[id === 'hLat' ? 'lat' : 'lon'];
      if (document.activeElement !== el) el.value = v.toFixed(5);
      el.closest('.field').classList.toggle('changed', homeDirty());
    });
    const tag = $('#hSync');
    if (s.homeSync === 'pending') { tag.textContent = 'Wird übertragen…'; tag.className = 'tag warn'; }
    else if (homeDirty()) { tag.textContent = 'Entwurf – nicht gesendet'; tag.className = 'tag warn'; }
    else { tag.textContent = 'Auf Boot aktiv'; tag.className = 'tag ok'; }
    $('#hSend').disabled = !homeDirty() || s.homeSync === 'pending';
    $('#hPick').classList.toggle('armed', picking);
    $('#hPick').textContent = picking ? 'Karte anklicken…' : 'Auf Karte wählen';
    if (map) { homeMk.setLatLng([homeDraft.lat, homeDraft.lon]); map.getContainer().style.cursor = picking ? 'crosshair' : ''; }
  }
  function setHomeDraft(lat, lon) {
    if (isNaN(lat) || isNaN(lon) || Math.abs(lat) > 90 || Math.abs(lon) > 180) return M.toast('Ungültige Koordinaten', 'warn');
    homeDraft = { lat, lon }; picking = false; renderHome(); render(); M.emit('draft');
  }

  // Entwurf mit aufgeloesten Home-Wegpunkten (Vorschau nutzt den Home-Entwurf)
  const resolved = () => M.resolveWps(draft, homeDraft);
  M.missionMap = () => map; M.missionWps = resolved; M.missionHome = () => homeDraft; M.on('mission', () => M.emit('draft'));

  /* ---------- Liste ---------- */
  const LIGHT_OPTS = () => '<option value="">–</option>' + M.LIGHT_MODES.map(m => `<option value="${m.id}">${m.name}</option>`).join('');
  function badges(w) {
    const b = [];
    if (w.speed != null) b.push(`${M.fmtSpd(w.speed)} ${M.spdUnit()}`);
    if (w.hold) b.push(`wartet ${w.hold} s`);
    if (w.radius != null) b.push(`Radius ${w.radius} m`);
    if (w.light != null) b.push('Licht ' + (M.LIGHT_MODES[w.light] ? M.LIGHT_MODES[w.light].name : w.light));
    return b.length ? `<em class="wp-badges">${b.join(' · ')}</em>` : '';
  }
  function detail(w, i) {
    const home = !!w.home;
    return `<div class="wp-detail" data-i="${i}">
      ${home ? '' : `<label>Breite<input type="number" data-f="lat" step="0.00001" value="${w.lat.toFixed(6)}"></label><label>Länge<input type="number" data-f="lon" step="0.00001" value="${w.lon.toFixed(6)}"></label>`}
      <label>Tempo (${M.spdUnit()})<input type="number" data-f="speed" step="${M.spdUnit() === 'm/s' ? 0.1 : 0.5}" min="0.1" placeholder="Standard" value="${w.speed != null ? Math.round(M.spd(w.speed) * 100) / 100 : ''}"></label>
      <label>Ankunftsradius (m)<input type="number" data-f="radius" step="1" min="1" max="50" placeholder="Standard" value="${w.radius != null ? w.radius : ''}"></label>
      <label>Warten (s)<input type="number" data-f="hold" step="1" min="0" max="3600" placeholder="0" value="${w.hold ? w.hold : ''}"></label>
      <label>Licht<select data-f="light">${LIGHT_OPTS().replace(`value="${w.light}"`, `value="${w.light}" selected`)}</select></label>
      <button class="btn ghost" data-act="reset" type="button">Einstellungen zurücksetzen</button>
    </div>`;
  }
  function render() {
    keepPlanner();
    const list = $('#wpList'), r = resolved();
    if (!draft.length) list.innerHTML = '<li class="empty">Noch keine Wegpunkte – Karte anklicken</li>';
    else list.innerHTML = draft.map((dw, i) => {
      const w = r[i], leg = i ? M.fmtDist(M.geo.dist(r[i - 1], w)) + ' vom vorigen' : 'Start';
      return `<li data-i="${i}" class="${selected.has(i) ? 'sel' : ''}${expanded === i ? ' open' : ''}">
        <input type="checkbox" class="wp-chk" data-act="sel" ${selected.has(i) ? 'checked' : ''} aria-label="Auswählen">
        <span class="wp-num ${dw.home ? 'home' : ''}" data-act="open" title="Einstellungen">${dw.home ? 'H' : i + 1}</span>
        <span class="wp-meta" data-act="open"><b class="${dw.home ? '' : 'mono'}">${dw.home ? 'Home-Position' : w.lat.toFixed(5) + ', ' + w.lon.toFixed(5)}</b>${leg}${badges(dw)}</span>
        <span class="wp-btns">
          <button data-act="up" title="Nach oben">▲</button><button data-act="down" title="Nach unten">▼</button>
          <button data-act="del" title="Löschen">✕</button></span>
        ${expanded === i ? detail(dw, i) : ''}</li>`;
    }).join('');
    $('#mUndo').disabled = !hist.undo.length; $('#mRedo').disabled = !hist.redo.length;
    $('#toSel').textContent = selected.size ? `${selected.size} ausgewählt` : 'alle';
    $('#toSel').className = 'tag' + (selected.size ? ' warn' : '');

    // Summen und Schaetzung
    const est = draft.length > 1 ? P().estimate(r, homeDraft, null) : null;
    $('#mDist').textContent = est ? M.fmtDist(est.dist) : '–';
    $('#mDur').textContent = est ? M.fmtDur(est.total) + (est.hold ? ` (davon ${M.fmtDur(est.hold)} warten)` : '') : '–';
    const box = $('#mEst');
    if (!est) box.innerHTML = '';
    else {
      const bt = P().battery(est), pct = v => Math.round(v / (s.params.battCap / 1000) * 100);
      box.innerHTML = `<span class="pill-s ${bt.state}">Akku ${pct(est.ah)} % für den Kurs${est.back ? ` + ${pct(est.back.ah)} % Rückweg (${M.fmtDist(est.back.dist)})` : ''}, frei ${pct(bt.have)} %, Reserve ${s.params.reserve} %</span>`
        + (est.noWay ? ' <span class="pill-s fail">Eine Strecke hat keinen Weg im Fahrgebiet</span>' : '')
        + (draft.length > MAX_WPS ? ` <span class="pill-s fail">Höchstens ${MAX_WPS} Wegpunkte</span>` : '');
    }

    // Sync-Status
    const tag = $('#mSync');
    if (s.mission.sync === 'pending') { tag.textContent = 'Wird übertragen…'; tag.className = 'tag warn'; }
    else if (dirty()) { tag.textContent = 'Entwurf – nicht gesendet'; tag.className = 'tag warn'; }
    else { tag.textContent = 'Auf Boot aktiv' + (s.mission.name ? ': ' + s.mission.name : ''); tag.className = 'tag ok'; }
    $('#mSend').disabled = !draft.length || !dirty() || s.mission.sync === 'pending' || draft.length > MAX_WPS;
    $('#mSave').disabled = !draft.length;
    renderFlow();
    drawMap();
  }

  /* ---------- Karte ---------- */
  const speedColor = kmh => `hsl(${Math.round(210 - Math.min(1, kmh / 14) * 200)}, 85%, 55%)`;
  function nearestSeg(pts, ll) {                                                   // naechste Teilstrecke zum Klickpunkt (Meter-Naeherung)
    const F = P().frame(ll), q = [0, 0]; let best = 0, bd = Infinity;
    for (let i = 1; i < pts.length; i++) {
      const a = F.L(pts[i - 1]), b = F.L(pts[i]), dx = b[0] - a[0], dy = b[1] - a[1], l = dx * dx + dy * dy, t = l ? Math.max(0, Math.min(1, ((q[0] - a[0]) * dx + (q[1] - a[1]) * dy) / l)) : 0, d = Math.hypot(q[0] - a[0] - t * dx, q[1] - a[1] - t * dy);
      if (d < bd) { bd = d; best = i; }
    }
    return best;
  }
  function drawMap() {
    if (!map) return;
    markers.forEach(m => m.remove()); markers = [];
    const r = resolved();
    draft.forEach((w, i) => {
      if (w.home) return;                                // Home-Wegpunkt: der H-Marker genuegt
      const m = L.marker([w.lat, w.lon], { icon: M.mapIcons.wp(i + 1, selected.has(i) ? 'sel' : (w.speed != null || w.hold || w.radius != null ? 'cfg' : '')), draggable: true }).addTo(map);
      m.on('dragend', () => { const p = m.getLatLng(); mut(() => { draft[i] = { ...draft[i], lat: p.lat, lon: p.lng }; }); });
      m.on('click', e => {
        const oe = e.originalEvent;
        if (oe && (oe.shiftKey || oe.ctrlKey || oe.metaKey)) { selected.has(i) ? selected.delete(i) : selected.add(i); } else { expanded = expanded === i ? -1 : i; }
        render();
        const li = $(`#wpList li[data-i="${i}"]`); if (li) li.scrollIntoView({ block: 'nearest' });
      });
      markers.push(m);
    });
    // Abschnitte: Farbe nach Tempo, Umwege im Fahrgebiet gepunktet; Klick auf die Linie fuegt einen Punkt ein
    legLayer.clearLayers();
    const L_ = r.length > 1 ? P().legs(r, homeDraft, null) : [], anySpeed = draft.some(w => w.speed != null);
    L_.forEach(l => {
      const pl = L.polyline(l.pts.map(p => [p.lat, p.lon]), { color: l.detour ? '#2cb9f5' : (anySpeed ? speedColor(l.kmh) : '#ffb74d'), weight: l.detour ? 3 : 4, dashArray: l.detour ? '2 6' : '8 6', opacity: .95 }).addTo(legLayer);
      pl.on('click', e => { L.DomEvent.stopPropagation(e); const k = nearestSeg(l.pts.length > 1 ? l.pts : [l.from, l.to], { lat: e.latlng.lat, lon: e.latlng.lng }); mut(() => { draft.splice(l.i, 0, { lat: e.latlng.lat, lon: e.latlng.lng }); }); void k; });
    });
    if (s.params.loop && r.length > 2) L.polyline([[r[r.length - 1].lat, r[r.length - 1].lon], [r[0].lat, r[0].lon]], { color: '#ffb74d', weight: 2, dashArray: '2 8', opacity: .6, interactive: false }).addTo(legLayer);
    // Ankunftsradius um jeden Wegpunkt (Punkt-Wert vor Voreinstellung), Warten als Markierung
    rg.clearLayers();
    r.forEach((p, i) => {
      const rad = draft[i].radius != null ? draft[i].radius : s.params.arriveRadius;
      L.circle([p.lat, p.lon], { radius: rad, color: '#ffb74d', weight: 1.5, fillColor: '#ffb74d', fillOpacity: .16, interactive: false }).addTo(rg);
      if (draft[i].hold) L.circleMarker([p.lat, p.lon], { radius: 18, color: '#ffffff', weight: 2, dashArray: '3 4', fill: false, interactive: false }).addTo(rg);
    });
  }

  function initMap() {
    map = M.maps.create('missionMap', { center: s.home, zoom: 16 });
    map.doubleClickZoom.disable();
    rg = L.layerGroup().addTo(map); legLayer = L.layerGroup().addTo(map);
    homeMk = L.marker([homeDraft.lat, homeDraft.lon], { icon: M.mapIcons.home(), draggable: true, zIndexOffset: 500 }).addTo(map);
    homeMk.on('dragend', () => { const p = homeMk.getLatLng(); setHomeDraft(p.lat, p.lng); });
    map.on('click', e => {
      if (M.missionPick) return M.missionPick(e.latlng);
      if (picking) return setHomeDraft(e.latlng.lat, e.latlng.lng);
      if (draft.length >= MAX_WPS) return M.toast(`Höchstens ${MAX_WPS} Wegpunkte`, 'warn');
      mut(() => { draft.push({ lat: e.latlng.lat, lon: e.latlng.lng }); });
    });
    if (draft.length) map.fitBounds(resolved().map(w => [w.lat, w.lon]), { padding: [60, 60], maxZoom: 17 });
    render(); M.emit('missionmap');
  }

  /* ---------- Parameter-Block (gleiche Werte wie Steuerung) ---------- */
  function renderParams() {
    M.updateLimitNote($('#mLimit'));
    const keys = ['cruiseSpeed', 'maxThrottle', 'arriveRadius', 'loop', 'loopCount', 'reserve'];
    $('#mParams').innerHTML = keys.map(k => M.paramField(M.PARAM_DEFS.find(d => d.key === k), s.params[k])).join('');
    $('#mParams').querySelectorAll('[data-key]').forEach(inp => inp.addEventListener('change', () => {
      const def = M.PARAM_DEFS.find(d => d.key === inp.dataset.key);
      const p = M.clone(s.params);
      p[def.key] = M.readParam(def, inp);
      M.actions.sendParams(p);
    }));
  }

  /* ---------- Ablauf (auf der Mission, die auf dem Boot aktiv ist) ---------- */
  function renderFlow() {
    const n = s.mission.wps.length, sel = $('#fwFrom'), cur = sel.value;
    if (sel.options.length !== n) { sel.innerHTML = s.mission.wps.map((w, i) => `<option value="${i}">${w.home ? 'Home' : 'WP ' + (i + 1)}</option>`).join(''); }
    if (document.activeElement !== sel) sel.value = String(Math.min(s.mission.active, Math.max(0, n - 1)));
    else sel.value = cur;
    const tag = $('#fwState'); tag.textContent = n ? `aktiv: Punkt ${s.mission.active + 1} von ${n}${s.params.loop ? ' · Runde ' + (s.mission.round || 1) + (s.params.loopCount > 0 ? ' von ' + s.params.loopCount : '') : ''}` : 'keine Mission'; tag.className = 'tag' + (s.mode === 'AUTO' ? ' ok' : '');
    ['fwGo', 'fwSkip', 'fwReset'].forEach(id => { $('#' + id).disabled = !n; });
  }
  $('#fwGo').addEventListener('click', () => M.actions.setActive(Number($('#fwFrom').value)));
  $('#fwSkip').addEventListener('click', () => M.actions.skip());
  $('#fwReset').addEventListener('click', () => M.actions.setActive(0));

  /* ---------- Events: Liste ---------- */
  $('#wpList').addEventListener('click', e => {
    const li = e.target.closest('li[data-i]'); if (!li) return;
    const i = Number(li.dataset.i), act = e.target.closest('[data-act]'), name = act && act.dataset.act;
    if (e.target.closest('.wp-detail') && name !== 'reset') return;
    if (name === 'sel') { selected.has(i) ? selected.delete(i) : selected.add(i); return render(); }
    if (name === 'open') { expanded = expanded === i ? -1 : i; return render(); }
    if (name === 'reset') return mut(() => { const w = draft[i], o = w.home ? { home: true } : { lat: w.lat, lon: w.lon }; draft[i] = o; });
    if (name === 'del') { if (expanded === i) expanded = -1; return mut(() => { draft.splice(i, 1); selected.clear(); }); }
    if (name === 'up' && i > 0) return mut(() => { [draft[i - 1], draft[i]] = [draft[i], draft[i - 1]]; selected.clear(); });
    if (name === 'down' && i < draft.length - 1) return mut(() => { [draft[i + 1], draft[i]] = [draft[i], draft[i + 1]]; selected.clear(); });
  });
  $('#wpList').addEventListener('change', e => {
    const f = e.target.dataset && e.target.dataset.f, d = e.target.closest('.wp-detail'); if (!f || !d) return;
    const i = Number(d.dataset.i), raw = e.target.value.trim();
    mut(() => {
      const w = { ...draft[i] };
      if (raw === '') delete w[f];
      else {
        let v = parseFloat(raw); if (!isFinite(v)) return;
        if (f === 'speed') v = Math.max(0.1, Math.min(14, fromDisp(v)));
        if (f === 'light') v = Math.round(v);
        if (f === 'radius') v = Math.max(1, Math.min(50, v));
        if (f === 'hold') { v = Math.max(0, Math.min(3600, Math.round(v))); if (!v) { delete w.hold; draft[i] = w; return; } }
        if ((f === 'lat' && Math.abs(v) > 90) || (f === 'lon' && Math.abs(v) > 180)) return;
        w[f] = v;
      }
      draft[i] = w;
    });
  });
  $('#mHome').addEventListener('click', () => mut(() => { draft.push({ home: true }); }));
  $('#mClear').addEventListener('click', () => mut(() => { draft = []; selected.clear(); expanded = -1; }));
  $('#mSample').addEventListener('click', () => {
    const c = map ? map.getCenter() : { lat: s.home.lat, lng: s.home.lon };
    mut(() => { draft = [0, 1, 2, 3, 4, 5].map(i => { const a = i / 6 * 2 * Math.PI; return { lat: c.lat + Math.sin(a) * 0.0025, lon: c.lng + Math.cos(a) * 0.0038 }; }); selected.clear(); });
  });
  $('#mUndo').addEventListener('click', undo); $('#mRedo').addEventListener('click', redo);
  document.addEventListener('keydown', e => {
    if (M.currentView !== 'mission' || !(e.ctrlKey || e.metaKey) || /input|select|textarea/i.test((e.target.tagName || ''))) return;
    if (e.key === 'z' || e.key === 'Z') { e.preventDefault(); e.shiftKey ? redo() : undo(); }
    else if (e.key === 'y' || e.key === 'Y') { e.preventDefault(); redo(); }
  });

  /* ---------- Werkzeuge ---------- */
  const ids = () => [...selected].sort((a, b) => a - b);
  const num = (id, d) => { const v = parseFloat($(id).value); return isFinite(v) ? v : d; };
  const tool = fn => () => { if (!draft.length) return; mut(() => { draft = fn(draft, ids()); }); };
  $('#toAll').addEventListener('click', () => { draft.forEach((_, i) => selected.add(i)); render(); });
  $('#toNone').addEventListener('click', () => { selected.clear(); render(); });
  $('#toDel').addEventListener('click', () => { if (!selected.size) return M.toast('Erst Punkte auswählen', 'warn'); mut(() => { draft = draft.filter((_, i) => !selected.has(i)); selected.clear(); expanded = -1; }); });
  $('#toDup').addEventListener('click', tool((d, s_) => P().duplicate(d, s_)));
  $('#toRev').addEventListener('click', () => { if (draft.length) mut(() => { draft = P().reverse(draft); selected.clear(); expanded = -1; }); });
  [['toN', 0, 1], ['toS', 0, -1], ['toE', 1, 0], ['toW', -1, 0]].forEach(([id, dx, dy]) => $('#' + id).addEventListener('click', tool((d, s_) => P().move(d, s_, dx * num('#toStep', 10), dy * num('#toStep', 10)))));
  $('#toRotR').addEventListener('click', tool((d, s_) => P().rotate(d, s_, num('#toRot', 15))));
  $('#toRotL').addEventListener('click', tool((d, s_) => P().rotate(d, s_, -num('#toRot', 15))));
  $('#toMirNS').addEventListener('click', tool((d, s_) => P().mirror(d, s_, 'ns')));
  $('#toMirEW').addEventListener('click', tool((d, s_) => P().mirror(d, s_, 'ew')));

  /* ---------- Senden und speichern ---------- */
  $('#mSend').addEventListener('click', () => {
    const c = loaded && M.courses.get(loaded.id);
    let meta = {};
    if (c) meta = JSON.stringify(c.wps) === JSON.stringify(draft) ? { id: c.id, name: c.name } : { name: c.name + ' (geändert)' };
    else if ($('#mName').value.trim()) meta = { name: $('#mName').value.trim() };
    M.actions.sendMission(draft, meta);
  });
  $('#mSave').addEventListener('click', () => {
    const name = $('#mName').value.trim();
    if (!name) { $('#mName').focus(); return M.toast('Bitte einen Kursnamen eingeben', 'warn'); }
    const c = loaded && M.courses.get(loaded.id);
    if (c && c.name === name) { M.courses.update(c.id, { wps: draft, home: homeDraft }); M.toast(`Kurs «${name}» aktualisiert`, 'ok'); }
    else { const n = M.courses.add(name, draft, homeDraft); loaded = { id: n.id, name: n.name }; M.toast(`Kurs «${name}» gespeichert`, 'ok'); }
  });

  /* Von aussen nutzbar: Kurs laden (null = leer), Entwurf lesen und setzen (mit Verlauf) */
  M.planner = {
    load(c) {
      draft = c ? M.clone(c.wps) : [];
      loaded = c ? { id: c.id, name: c.name } : null;
      if (c && c.home) { homeDraft = { lat: c.home.lat, lon: c.home.lon }; picking = false; renderHome(); }      // Home gehoert zum Kurs
      $('#mName').value = c ? c.name : '';
      hist.undo.length = hist.redo.length = 0; selected.clear(); expanded = -1;
      pendingFit = !!c; render(); M.emit('draft');
    },
    get: () => M.clone(draft),
    set(arr, o = {}) { mut(() => { draft = M.clone(arr); selected.clear(); expanded = -1; }); if (o.fit && map && draft.length) map.fitBounds(resolved().map(w => [w.lat, w.lon]), { padding: [60, 60], maxZoom: 18 }); },
    append(arr) { mut(() => { draft = draft.concat(M.clone(arr)); }); },
    selected: ids, center: () => (map ? map.getCenter() : { lat: s.home.lat, lng: s.home.lon }), render
  };

  $('#hPick').addEventListener('click', () => { picking = !picking; renderHome(); });
  $('#hBoat').addEventListener('click', () => setHomeDraft(s.pos.lat, s.pos.lon));
  const fromInputs = () => setHomeDraft(parseFloat($('#hLat').value), parseFloat($('#hLon').value));
  $('#hLat').addEventListener('change', fromInputs);
  $('#hLon').addEventListener('change', fromInputs);
  $('#hSend').addEventListener('click', () => M.actions.sendHome(homeDraft));
  M.on('home', () => { if (s.homeSync === 'ok') homeDraft = { ...s.home }; renderHome(); render(); });

  /* ---------- Reiter ---------- */
  let tab = 'course'; try { tab = localStorage.getItem('mfos-planner-tab') || 'course'; } catch (e) { /* ignore */ }
  function showTab(t) {
    tab = t; try { localStorage.setItem('mfos-planner-tab', t); } catch (e) { /* ignore */ }
    document.querySelectorAll('#mTabs .tab').forEach(b => b.classList.toggle('active', b.dataset.mt === t));
    document.querySelectorAll('.mt-pane').forEach(p => p.classList.toggle('active', p.dataset.mpane === t));
    M.emit('plantab', t);
  }
  $('#mTabs').addEventListener('click', e => { const b = e.target.closest('[data-mt]'); if (b) showTab(b.dataset.mt); });
  showTab(tab);

  M.on('mission', () => { render(); });
  M.on('params', () => { renderParams(); render(); });
  M.on('units', () => { renderParams(); render(); });
  M.on('view', id => {
    if (id !== 'mission') return;
    if (!map) initMap();
    setTimeout(() => {
      map.invalidateSize();
      if (pendingFit && draft.length) { map.fitBounds(resolved().map(w => [w.lat, w.lon]), { padding: [60, 60], maxZoom: 17 }); }
      pendingFit = false;
    }, 30);
  });

  $('#mName').value = loaded ? loaded.name : '';
  renderParams();
  render();
  renderHome();
})();
