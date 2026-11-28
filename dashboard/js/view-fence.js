/* ===================================================================
   view-fence.js  –  Fahrgebiet zeichnen und senden (Missionsplaner)
   Karte: M.missionMap(). Rechnung: fence.js. Vertrag: docs/schnittstelle.md 6b.
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS, s = M.state, $ = q => document.querySelector(q), KEY = 'mfos-fencedraft';
  let fd = [], drawing = false, layer = null;
  try { const k = JSON.parse(localStorage.getItem(KEY) || 'null'); if (Array.isArray(k)) fd = k; } catch (e) { /* ignore */ }
  if (!fd.length && s.fence) fd = M.clone(s.fence.poly);
  const keep = () => { try { localStorage.setItem(KEY, JSON.stringify(fd)); } catch (e) { /* ignore */ } };
  const ll = p => [p.lat, p.lon];
  const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
  const msg = t => { const e = $('#fcMsg'); e.hidden = !t; e.textContent = t || ''; };

  function issues() {
    const ul = $('#fcIssues'); ul.innerHTML = '';
    const li = t => { const l = document.createElement('li'); l.textContent = t; ul.appendChild(l); };
    if (fd.length < 3) return;
    const err = M.fence.validate(fd, M.missionHome ? M.missionHome() : s.home);
    if (err) return li(err);
    const wps = M.missionWps ? M.missionWps() : [], old = s.fence; s.fence = { poly: fd };
    try {
      wps.forEach((w, i) => { if (!M.fence.inside(w)) li(`Wegpunkt ${i + 1} liegt ausserhalb des Fahrgebiets`); else if (i && M.fence.legOutside(wps[i - 1], w)) li(`Strecke WP ${i} → WP ${i + 1} führt aus dem Fahrgebiet`); });
      const home = M.missionHome ? M.missionHome() : s.home, rt = M.fence.route(s.pos, home);
      if (M.fence.inside(s.pos) && !rt) li('Kein Rückweg vom Boot nach Home im Fahrgebiet');
      else if (!M.fence.inside(s.pos)) li('Das Boot steht gerade ausserhalb des neuen Fahrgebiets');
    } finally { s.fence = old; }
  }
  function refresh() {
    const act = !!s.fence, dirty = act ? !same(fd, s.fence.poly) : fd.length > 0, tag = $('#fcState');
    tag.textContent = !act ? 'FEHLT (Pflicht)' : dirty ? 'Entwurf, nicht gesendet' : `Auf Boot aktiv · ${s.fence.poly.length} Punkte`;
    tag.className = 'tag ' + (!act ? 'crit' : dirty ? 'warn' : 'ok');
    $('#fcSend').disabled = fd.length < 3 || (act && !dirty);
    $('#fcDraw').classList.toggle('armed', drawing); $('#fcDraw').textContent = drawing ? 'Fertig' : 'Punkte setzen';
    $('#fcUndo').disabled = !fd.length;
  }
  function draw() {
    const map = M.missionMap && M.missionMap(); if (!map) return;
    if (!layer) layer = L.layerGroup().addTo(map);
    layer.clearLayers();
    if (fd.length >= 3) L.polygon(fd.map(ll), { color: '#ff5c6c', weight: 3, fillColor: '#ff5c6c', fillOpacity: 0.1, interactive: false }).addTo(layer);
    else if (fd.length) L.polyline(fd.map(ll), { color: '#ff5c6c', weight: 3, dashArray: '6 6', interactive: false }).addTo(layer);
    fd.forEach((p, i) => {
      const mk = L.marker(ll(p), { draggable: true, icon: L.divIcon({ className: '', iconSize: [0, 0], html: '<div class="fc-v"></div>' }), zIndexOffset: 800 }).addTo(layer);
      mk.on('drag', () => { const q = mk.getLatLng(); fd[i] = { lat: q.lat, lon: q.lng }; });
      mk.on('dragend', () => { keep(); refresh(); draw(); issues(); });
      mk.on('dblclick', e => { L.DomEvent.stopPropagation(e); fd.splice(i, 1); keep(); refresh(); draw(); issues(); });
    });
    if (fd.length >= 2) for (let i = 0; i < fd.length; i++) {
      if (fd.length < 3 && i === fd.length - 1) break;
      const a = fd[i], b = fd[(i + 1) % fd.length], mid = { lat: (a.lat + b.lat) / 2, lon: (a.lon + b.lon) / 2 };
      const mk = L.marker(ll(mid), { icon: L.divIcon({ className: '', iconSize: [0, 0], html: '<div class="fc-m"></div>' }), zIndexOffset: 700 }).addTo(layer);
      mk.on('click', e => { L.DomEvent.stopPropagation(e); fd.splice(i + 1, 0, mid); keep(); refresh(); draw(); issues(); });
    }
  }
  function setDrawing(on) {
    drawing = on;
    M.missionPick = on ? (e => { if (fd.length >= M.fence.MAX_POLY) return msg('Höchstens 100 Punkte'); fd.push({ lat: e.lat, lon: e.lng }); keep(); refresh(); draw(); issues(); }) : null;
    const m = M.missionMap && M.missionMap(); if (m) m.getContainer().style.cursor = on ? 'crosshair' : '';
    msg(on ? 'Klicke die Punkte des Fahrgebiets nacheinander auf die Karte, dann «Fertig».' : ''); refresh();
  }

  $('#fcDraw').addEventListener('click', () => { if (!M.missionMap || !M.missionMap()) return; setDrawing(!drawing); });
  $('#fcUndo').addEventListener('click', () => { fd.pop(); keep(); refresh(); draw(); issues(); });
  $('#fcClear').addEventListener('click', () => { fd = s.fence ? M.clone(s.fence.poly) : []; setDrawing(false); keep(); refresh(); draw(); issues(); });
  $('#fcSend').addEventListener('click', async () => {
    const err = M.fence.validate(fd, M.missionHome ? M.missionHome() : s.home); if (err) return msg(err);
    const ok = await M.confirm({ title: 'Fahrgebiet senden', text: `Das Boot darf sich danach nur noch in dieser Fläche (${fd.length} Punkte) bewegen, auch beim Return Home. Prüfe, dass sie ganz im Wasser liegt und genug Abstand zum Ufer hat.`, confirmLabel: 'Senden' });
    if (!ok) return;
    setDrawing(false); if (M.actions.setFence(fd)) msg('');
  });
  M.on('fence', () => { fd = s.fence ? M.clone(s.fence.poly) : fd; keep(); refresh(); draw(); issues(); });
  M.on('draft', issues);
  M.on('view', id => { if (id === 'mission') setTimeout(() => { draw(); refresh(); issues(); }, 100); else if (drawing) setDrawing(false); });
  refresh();
})();
