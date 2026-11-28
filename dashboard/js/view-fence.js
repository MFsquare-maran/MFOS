/* ===================================================================
   view-fence.js  –  Fahrgebiet und Sperrflaechen zeichnen und senden (Missionsplaner)
   Karte: M.missionMap(). Rechnung: fence.js. Polygon-Bearbeitung: M.editRing (view-plan.js).
   Vertrag: docs/schnittstelle.md 6b.
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS, s = M.state, $ = q => document.querySelector(q), KEY = 'mfos-fencedraft';
  let fd = [], zd = [], target = null, layer = null;              // target: null (nichts), 'outer' oder Nummer einer Sperrflaeche
  try { const k = JSON.parse(localStorage.getItem(KEY) || 'null'); if (Array.isArray(k)) fd = k; else if (k) { fd = k.poly || []; zd = k.zones || []; } } catch (e) { /* ignore */ }
  if (!fd.length && s.fence) { fd = M.clone(s.fence.poly); zd = M.clone(s.fence.zones || []); }
  const keep = () => { try { localStorage.setItem(KEY, JSON.stringify({ poly: fd, zones: zd })); } catch (e) { /* ignore */ } };
  const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
  const msg = t => { const e = $('#fcMsg'); e.hidden = !t; e.textContent = t || ''; };
  const ring = () => (target === 'outer' ? fd : target != null ? zd[target] : null);

  function issues() {
    const ul = $('#fcIssues'); ul.innerHTML = '';
    const li = t => { const l = document.createElement('li'); l.textContent = t; ul.appendChild(l); };
    if (fd.length < 3) return;
    const err = M.fence.validate(fd, M.missionHome ? M.missionHome() : s.home, zd);
    if (err) return li(err);
    const wps = M.missionWps ? M.missionWps() : [], old = s.fence; s.fence = { poly: fd, zones: zd };
    try {
      wps.forEach((w, i) => { if (!M.fence.inside(w)) li(`Wegpunkt ${i + 1} liegt ausserhalb des Fahrgebiets oder in einer Sperrfläche`); else if (i && M.fence.legOutside(wps[i - 1], w)) li(`Strecke WP ${i} → WP ${i + 1} führt aus dem Gebiet (das Boot fährt einen Umweg)`); });
      const home = M.missionHome ? M.missionHome() : s.home, rt = M.fence.route(s.pos, home);
      if (M.fence.inside(s.pos) && !rt) li('Kein Rückweg vom Boot nach Home im Fahrgebiet');
      else if (!M.fence.inside(s.pos)) li('Das Boot steht gerade ausserhalb des neuen Fahrgebiets');
    } finally { s.fence = old; }
  }
  function refresh() {
    const act = !!s.fence, dirty = act ? !same(fd, s.fence.poly) || !same(zd, s.fence.zones || []) : fd.length > 0, tag = $('#fcState');
    tag.textContent = !act ? 'FEHLT (Pflicht)' : dirty ? 'Entwurf, nicht gesendet' : `Auf Boot aktiv · ${s.fence.poly.length} Punkte${(s.fence.zones || []).length ? ' · ' + s.fence.zones.length + ' Sperrfläche(n)' : ''}`;
    tag.className = 'tag ' + (!act ? 'crit' : dirty ? 'warn' : 'ok');
    $('#fcSend').disabled = fd.length < 3 || (act && !dirty);
    $('#fcDraw').classList.toggle('armed', target === 'outer'); $('#fcDraw').textContent = target === 'outer' ? 'Fertig' : 'Punkte setzen';
    $('#fcUndo').disabled = !(ring() || fd).length;
    $('#zoNew').disabled = zd.length >= M.fence.MAX_ZONES || fd.length < 3;
    $('#zoList').innerHTML = zd.map((z, i) => `<li data-i="${i}"><span>Sperrfläche ${i + 1} · ${z.length} Punkte</span><button class="btn ${target === i ? 'armed' : ''}" data-act="draw">${target === i ? 'Fertig' : 'Zeichnen'}</button><button class="btn ghost" data-act="del">✕</button></li>`).join('') || '<li class="muted small">keine</li>';
  }
  function draw() {
    const map = M.missionMap && M.missionMap(); if (!map) return;
    if (!layer) layer = L.layerGroup().addTo(map);
    layer.clearLayers();
    const onChange = () => { keep(); refresh(); draw(); issues(); };
    M.editRing(layer, fd, onChange, { color: '#ff5c6c', fill: 0.1, max: M.fence.MAX_POLY });
    zd.forEach((z, i) => M.editRing(layer, z, () => { if (z.length < 3 && target !== i) zd.splice(i, 1); onChange(); }, { color: '#ff9f43', fill: 0.3, max: M.fence.MAX_ZONE_PTS }));
  }
  function setTarget(t) {
    target = t;
    M.setPick('fence', t == null ? null : (e => {
      const r = ring(); if (!r) return; const max = target === 'outer' ? M.fence.MAX_POLY : M.fence.MAX_ZONE_PTS;
      if (r.length >= max) return msg(`Höchstens ${max} Punkte`);
      r.push({ lat: e.lat, lon: e.lng }); keep(); refresh(); draw(); issues();
    }));
    msg(t == null ? '' : t === 'outer' ? 'Klicke die Punkte des Fahrgebiets nacheinander auf die Karte, dann «Fertig».' : 'Klicke die Punkte der Sperrfläche (innerhalb des Fahrgebiets), dann «Fertig».'); refresh();
  }
  M.on('pickoff', o => { if (o === 'fence') { target = null; refresh(); } });

  $('#fcDraw').addEventListener('click', () => { if (!M.missionMap || !M.missionMap()) return; setTarget(target === 'outer' ? null : 'outer'); });
  $('#zoNew').addEventListener('click', () => { if (!M.missionMap || !M.missionMap()) return; zd.push([]); setTarget(zd.length - 1); });
  $('#zoList').addEventListener('click', e => {
    const b = e.target.closest('button'), li = e.target.closest('li[data-i]'); if (!b || !li) return; const i = Number(li.dataset.i);
    if (b.dataset.act === 'del') { zd.splice(i, 1); setTarget(null); keep(); refresh(); draw(); issues(); }
    else setTarget(target === i ? null : i);
  });
  $('#fcUndo').addEventListener('click', () => { const r = ring() || fd; r.pop(); keep(); refresh(); draw(); issues(); });
  $('#fcClear').addEventListener('click', () => { fd = s.fence ? M.clone(s.fence.poly) : []; zd = s.fence ? M.clone(s.fence.zones || []) : []; setTarget(null); keep(); refresh(); draw(); issues(); });
  $('#fcSend').addEventListener('click', async () => {
    zd = zd.filter(z => z.length >= 3);
    const err = M.fence.validate(fd, M.missionHome ? M.missionHome() : s.home, zd); if (err) return msg(err);
    const ok = await M.confirm({ title: 'Fahrgebiet senden', text: `Das Boot darf sich danach nur noch in dieser Fläche (${fd.length} Punkte${zd.length ? ', ' + zd.length + ' Sperrfläche(n)' : ''}) bewegen, auch beim Return Home. Prüfe, dass sie ganz im Wasser liegt und genug Abstand zum Ufer hat.`, confirmLabel: 'Senden' });
    if (!ok) return;
    setTarget(null); if (M.actions.setFence(fd, zd)) msg('');
  });
  M.on('fence', () => { fd = s.fence ? M.clone(s.fence.poly) : fd; zd = s.fence ? M.clone(s.fence.zones || []) : zd; keep(); refresh(); draw(); issues(); });
  M.on('draft', issues);
  M.on('missionmap', () => { draw(); refresh(); issues(); });
  M.on('view', id => { if (id === 'mission') setTimeout(() => { draw(); refresh(); issues(); }, 100); else if (target != null) setTarget(null); });
  refresh();
})();
