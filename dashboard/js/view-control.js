/* ===================================================================
   view-control.js  –  Ansicht «Einstellungen»
   Verbindung (LTE/WLAN, WLAN-Zugang), alle Parameter, Zaehler-Resets
   (Licht und Kuehlpumpe werden in Live → Einstellungen geschaltet)
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS, s = M.state, $ = M.$;
  let draft = M.clone(s.params);
  const fmtDate = ms => new Date(ms).toLocaleString('de-CH', { day: '2-digit', month: '2-digit', hour: '2-digit', minute: '2-digit' });

  /* =================== Verbindung =================== */
  function renderNet() {
    const n = s.net, wf = n.wifi;
    const tag = $('#netTag');
    tag.textContent = n.active === 'wifi' ? `Verbunden über WLAN «${wf.ssid}»` : n.active === 'lte' ? 'Verbunden über LTE' : 'Keine Verbindung';
    tag.className = 'tag ' + (n.active === 'none' ? 'warn' : 'ok');

    $('#netMode').querySelectorAll('.chip').forEach(b => {
      b.classList.toggle('active', b.dataset.nm === n.mode);
      if (b.dataset.nm === 'wifi') b.disabled = !(wf.saved && wf.state === 'ok');
    });
    $('#netHint').textContent = {
      auto: 'Empfohlen: Zuhause über WLAN, unterwegs automatisch LTE. Fällt das WLAN aus, wechselt das Boot selbst auf LTE.',
      lte: 'Das Boot nutzt immer LTE, auch wenn ein WLAN bekannt ist.',
      wifi: 'Achtung: Ohne WLAN-Empfang ist das Boot nicht erreichbar (kein LTE-Fallback).'
    }[n.mode];

    const row = (k, v) => `<div><span>${k}</span><b>${v}</b></div>`;
    $('#netInfo').innerHTML =
      row('Aktiv', n.active === 'wifi' ? 'WLAN' : n.active === 'lte' ? 'LTE' : 'keine') +
      row('WLAN', wf.saved ? `${wf.ssid} · ${wf.ip} · ${wf.rssi.toFixed(0)} dBm` : 'nicht eingerichtet') +
      row('LTE', `${s.lte.operator} · ${s.lte.tech} · ${s.lte.dbm.toFixed(0)} dBm`) +
      row('Zuletzt gewechselt', n.switchedAt ? fmtDate(n.switchedAt) : '–');

    const ssid = $('#wSsid');
    if (document.activeElement !== ssid && !ssid.value) ssid.value = wf.ssid;
    $('#wPass').placeholder = wf.saved ? '•••••••• (gespeichert)' : 'Passwort';
    $('#wConnect').disabled = wf.state === 'connecting';
    $('#wConnect').textContent = wf.state === 'connecting' ? 'Verbinde …' : 'Speichern & verbinden';
    $('#wForget').disabled = !wf.saved;
    const msg = $('#wMsg');
    if (wf.error) { msg.textContent = wf.error; msg.className = 'warn-txt small'; }
    else if (wf.saved) { msg.textContent = `«${wf.ssid}» ist im Boot gespeichert. Das Passwort wird nie wieder angezeigt.`; msg.className = 'muted small'; }
    else { msg.textContent = 'Noch kein WLAN eingerichtet. Der ESP32 kann nur 2,4-GHz-Netze (kein 5 GHz).'; msg.className = 'muted small'; }
  }

  $('#netMode').addEventListener('click', async e => {
    const b = e.target.closest('[data-nm]'); if (!b || b.disabled || b.dataset.nm === s.net.mode) return;
    if (b.dataset.nm === 'wifi') {
      const ok = await M.confirm({
        title: 'Nur WLAN verwenden?',
        text: 'Ohne WLAN-Empfang ist das Boot dann nicht mehr erreichbar. Es gibt keinen automatischen Wechsel auf LTE.',
        check: 'Ich habe verstanden, dass das Boot ohne WLAN unerreichbar ist.', confirmLabel: 'Nur WLAN', danger: true
      });
      if (!ok) return;
    }
    if (b.dataset.nm === 'lte' && M.source === 'real') {
      const ok = await M.confirm({
        title: 'Auf LTE umschalten?',
        text: 'Das Boot nutzt die SIM-Karte und verbraucht Datenvolumen. Die Verbindung bricht kurz ab, das Modem braucht bis zu 2 Minuten. Die USB-Konsole am Boot ist dann aus (die Konsole im Dashboard bleibt). Nach einem Neustart ist das Boot wieder auf WLAN.',
        check: 'Ich weiss, dass LTE Daten kostet.', confirmLabel: 'LTE einschalten', danger: false
      });
      if (!ok) return;
    }
    M.actions.setNetMode(b.dataset.nm);
  });
  $('#lSave').addEventListener('click', () => {
    const apn = $('#lAp').value.trim(), pin = $('#lPin').value.trim();
    if (!apn) { $('#lAp').focus(); return M.toast('Bitte die APN eingeben', 'warn'); }
    if (pin && !/^\d{4,8}$/.test(pin)) { $('#lPin').focus(); return M.toast('PIN: 4 bis 8 Ziffern', 'warn'); }
    M.actions.setLte(apn, pin);
    $('#lPin').value = '';                         // die PIN bleibt nirgends im Dashboard stehen
  });
  $('#wShow').addEventListener('click', () => {
    const p = $('#wPass'), show = p.type === 'password';
    p.type = show ? 'text' : 'password'; $('#wShow').textContent = show ? 'Verbergen' : 'Zeigen';
  });
  $('#wConnect').addEventListener('click', () => {
    const ssid = $('#wSsid').value.trim(), pass = $('#wPass').value;
    if (!ssid) { $('#wSsid').focus(); return M.toast('Bitte den WLAN-Namen eingeben', 'warn'); }
    if (pass.length < 8) { $('#wPass').focus(); return M.toast('WLAN-Passwort: mindestens 8 Zeichen (WPA2)', 'warn'); }
    M.actions.setWifi(ssid, pass);
    $('#wPass').value = '';                         // das Passwort bleibt nirgends im Dashboard stehen
    $('#wPass').type = 'password'; $('#wShow').textContent = 'Zeigen';
  });
  $('#wForget').addEventListener('click', async () => {
    const ok = await M.confirm({ title: 'WLAN vergessen?', text: `Das Boot löscht «${s.net.wifi.ssid}» und nutzt danach nur noch LTE.`, confirmLabel: 'Vergessen', danger: true });
    if (ok) { M.actions.forgetWifi(); $('#wSsid').value = ''; }
  });
  M.on('net', renderNet);

  /* =================== Parameter =================== */
  function renderParams() {
    const groups = {};
    M.PARAM_DEFS.forEach(d => (groups[d.group] = groups[d.group] || []).push(d));
    const consume = `
      <div class="consume">
        <div class="kv">
          <div><span>Verbraucht</span><b id="pcUsed">–</b></div>
          <div><span>Zähler seit</span><b id="pcSince">–</b></div>
        </div>
        <button class="btn" data-reset="consume">Verbrauchszähler zurücksetzen</button>
        <p class="muted small">Nach dem Laden oder bei neuem Akku auf 0 setzen, sonst stimmen Restlaufzeit und Verbrauch nicht.</p>
      </div>`;
    const cells = `
      <div class="consume">
        <div class="lc-label">Voreinstellung LiPo (füllt Warnung, kritisch, leer und voll aus)</div>
        <div class="chips" id="cellChips">${[3, 4, 5, 6].map(n => `<button class="chip" data-cells="${n}">${n}S</button>`).join('')}</div>
        <p class="muted small">Pro Zelle: voll 4,2 V, leer 3,3 V, Warnung 3,6 V, kritisch 3,4 V. Danach «Senden» drücken. Das sind Schätzwerte, unter Last sinkt die Spannung.</p>
      </div>`;
    const lte = `
      <div class="consume">
        <div class="kv">
          <div><span>Heute</span><b id="pdToday">–</b></div>
          <div><span>Seit Reset</span><b id="pdSince">–</b></div>
          <div><span>Gesamt</span><b id="pdTotal">–</b></div>
          <div><span>Zähler seit</span><b id="pdReset">–</b></div>
        </div>
        <button class="btn" data-reset="lte">LTE-Datenzähler zurücksetzen</button>
        <p class="muted small">Schätzung des Boots (Nutzdaten plus Zuschlag). Verbindlich ist die Anzeige deines SIM-Anbieters. Über WLAN wird nichts gezählt.</p>
      </div>`;
    $('#paramGroups').innerHTML = Object.entries(groups).map(([g, defs]) => `
      <div class="param-group"><h4>${g}</h4><div class="form">
        ${defs.map(d => M.paramField(d, draft[d.key], draft[d.key] !== s.params[d.key])).join('')}
      </div>${g === 'Akku' ? cells + consume : g === 'LTE-Daten' ? lte : ''}</div>`).join('');
    updateCounters();
    const n = M.PARAM_DEFS.filter(d => draft[d.key] !== s.params[d.key]).length;
    const tag = $('#pSync');
    if (s.paramSync === 'pending') { tag.textContent = 'Wird übertragen…'; tag.className = 'tag warn'; }
    else if (n) { tag.textContent = `${n} Änderung${n > 1 ? 'en' : ''} – nicht gesendet`; tag.className = 'tag warn'; }
    else { tag.textContent = 'Auf Boot aktiv'; tag.className = 'tag ok'; }
    $('#pSend').disabled = !n || s.paramSync === 'pending';
    $('#pReset').disabled = !n;
  }

  function updateCounters() {
    const u = $('#pcUsed');
    if (u) {
      u.textContent = `${s.power.mah.toFixed(0)} mAh · ${s.power.wh.toFixed(1)} Wh`;
      $('#pcSince').textContent = s.power.resetAt ? fmtDate(s.power.resetAt) : 'Start des Boots';
    }
    if ($('#pdToday')) {
      $('#pdToday').textContent = s.data.today.toFixed(1) + ' MB';
      $('#pdSince').textContent = `${s.data.sinceReset.toFixed(1)} MB (${(s.data.sinceReset / s.params.dataLimit * 100).toFixed(0)} %)`;
      $('#pdTotal').textContent = s.data.total.toFixed(0) + ' MB';
      $('#pdReset').textContent = fmtDate(s.data.resetAt);
    }
  }
  $('#paramGroups').addEventListener('click', async e => {
    const cb = e.target.closest('[data-cells]');
    if (cb) {
      const n = Number(cb.dataset.cells), r = x => Math.round(x * 10) / 10;
      Object.assign(draft, { battFull: r(4.2 * n), battEmpty: r(3.3 * n), battWarn: r(3.6 * n), battCrit: r(3.4 * n) });
      return renderParams();
    }
    const b = e.target.closest('[data-reset]'); if (!b) return;
    if (b.dataset.reset === 'consume') {
      const ok = await M.confirm({
        title: 'Verbrauchszähler zurücksetzen?',
        text: 'Setzt die verbrauchten mAh und Wh auf 0. Die Restlaufzeit rechnet dann wieder mit vollem Akku.',
        confirmLabel: 'Zurücksetzen', danger: true
      });
      if (ok) M.actions.resetConsumption();
    } else {
      const ok = await M.confirm({
        title: 'LTE-Datenzähler zurücksetzen?',
        text: 'Setzt den Verbrauch «seit Reset» auf 0, zum Beispiel zum Monatsanfang. «Gesamt» bleibt erhalten.',
        confirmLabel: 'Zurücksetzen', danger: true
      });
      if (ok) M.actions.resetLteData();
    }
  });
  M.on('tick', () => { if (M.currentView === 'control') { updateCounters(); renderNet(); } });
  $('#paramGroups').addEventListener('change', e => {
    const inp = e.target.closest('[data-key]'); if (!inp) return;
    const d = M.PARAM_DEFS.find(x => x.key === inp.dataset.key);
    draft[d.key] = M.readParam(d, inp);
    renderParams();
  });
  $('#pSend').addEventListener('click', () => {
    if (draft.battFull <= draft.battEmpty + 1) return M.toast('Akku «voll» muss mindestens 1 V über «leer» liegen', 'warn');
    if (draft.battCrit >= draft.battWarn) return M.toast('Akku «kritisch» muss unter «Warnschwelle» liegen', 'warn');
    if (draft.pumpOff >= draft.pumpOn) return M.toast('Pumpe «aus unter» muss kleiner sein als «ein ab»', 'warn');
    M.actions.sendParams(draft);
  });
  $('#pReset').addEventListener('click', () => { draft = M.clone(s.params); renderParams(); });

  M.on('units', () => { if (M.currentView === 'control') renderParams(); });
  M.on('params', () => { if (s.paramSync === 'ok') draft = M.clone(s.params); renderParams(); });

  /* =================== Datenquelle: Simulation oder echte Daten =================== */
  function renderSrc() {
    const sim = M.source === 'sim';
    document.querySelectorAll('#srcMode .chip').forEach(b => b.classList.toggle('active', b.dataset.src === M.source));
    const tag = $('#srcTag'); tag.textContent = sim ? 'Simulation' : 'Echte Daten (offline)'; tag.className = 'tag ' + (sim ? 'warn' : '');
    $('#srcHint').textContent = sim
      ? 'Alle Werte sind simuliert. Der Standort des Boots lässt sich unten setzen.'
      : 'Echte Werte vom Boot, über den Server. Befehle, die das Boot noch nicht kann, werden abgewiesen.';
    $('#srcSim').hidden = !sim;
    $('#srcReal').hidden = sim;
    if (!sim) renderLive();
    const wp = $('#sWp'), n = s.mission.wps.length, html = n ? s.mission.wps.map((w, i) => `<option value="${i}">WP ${i + 1}${w.home ? ' (Home)' : ''}</option>`).join('') : '<option value="">(kein Kurs)</option>';
    if (wp.dataset.h !== html) { wp.innerHTML = html; wp.dataset.h = html; }
    $('#sWpGo').disabled = !n;
    [['sLat', s.pos.lat], ['sLon', s.pos.lon]].forEach(([id, v]) => { const el = $('#' + id); if (document.activeElement !== el && !el.dataset.dirty) el.value = v.toFixed(5); });
  }
  /* ---- Echte Daten: Zugang und Verbindungsstatus ---- */
  const LV = { off: 'Nicht verbunden. Zugang eintragen und «Verbinden» drücken.', connecting: 'Verbindung wird aufgebaut …', connected: 'Mit dem Server verbunden.', error: '' };
  function renderLive() {
    const L = M.live; if (!L) return;
    [['lvUrl', L.cfg.url], ['lvUser', L.cfg.user], ['lvId', L.cfg.id]].forEach(([id, v]) => { const el = $('#' + id); if (document.activeElement !== el && !el.dataset.dirty) el.value = v || ''; });
    if (document.activeElement !== $('#lvRemember')) $('#lvRemember').checked = !!L.cfg.remember;
    $('#lvPw').placeholder = L.hasPw() ? '(gespeichert, leer lassen = behalten)' : 'Passwort des Dashboard-Benutzers';
    let t = L.state === 'error' ? 'Fehler: ' + L.error : LV[L.state];
    if (L.state === 'connected') t += s.online ? ` Boot ist online${L.fw ? ' (Firmware ' + L.fw + ')' : ''}${L.sd === false ? ', aber ohne SD-Karte: Einstellungen werden nicht gespeichert' : ''}.` : (L.boatOnline === false ? ' Das Boot ist offline.' : ' Warte auf Telemetrie vom Boot …');
    $('#lvStatus').textContent = t;
    $('#lvDisconnect').disabled = L.state === 'off';
  }
  ['lvUrl', 'lvUser', 'lvId'].forEach(id => $('#' + id).addEventListener('input', e => { e.target.dataset.dirty = '1'; }));
  $('#lvConnect').addEventListener('click', () => {
    const L = M.live, pw = $('#lvPw').value || '';
    const old = pw ? '' : (function () { try { return sessionStorage.getItem('mfos-live-pw') || localStorage.getItem('mfos-live-pw') || ''; } catch (e) { return ''; } })();
    L.saveCfg({ url: $('#lvUrl').value.trim(), user: $('#lvUser').value.trim(), id: $('#lvId').value.trim().toLowerCase(), remember: $('#lvRemember').checked }, pw || old);
    $('#lvPw').value = '';
    ['lvUrl', 'lvUser', 'lvId'].forEach(id => { delete $('#' + id).dataset.dirty; });
    L.connect(); renderLive();
  });
  $('#lvDisconnect').addEventListener('click', () => { M.live.disconnect(); renderLive(); });
  M.on('live', () => { if (M.currentView === 'control') renderLive(); });
  const num = id => { const v = $('#' + id).value.trim(); return v === '' ? NaN : Number(v); };
  $('#srcMode').addEventListener('click', e => { const b = e.target.closest('[data-src]'); if (b && b.dataset.src !== M.source) { M.actions.setSource(b.dataset.src); renderSrc(); } });
  ['sLat', 'sLon'].forEach(id => $('#' + id).addEventListener('input', e => { e.target.dataset.dirty = '1'; }));
  $('#sLat').addEventListener('paste', e => {                    // «47.35, 8.68» einfuegen: beide Felder fuellen
    const t = (e.clipboardData || window.clipboardData).getData('text'), m = t.match(/(-?\d+(?:[.,]\d+)?)\s*[,;\s]\s*(-?\d+(?:[.,]\d+)?)/);
    if (m) { e.preventDefault(); $('#sLat').value = m[1].replace(',', '.'); $('#sLon').value = m[2].replace(',', '.'); $('#sLat').dataset.dirty = $('#sLon').dataset.dirty = '1'; }
  });
  const setPos = (lat, lon, hdg) => { M.actions.simSetPos(lat, lon, hdg); ['sLat', 'sLon'].forEach(id => { delete $('#' + id).dataset.dirty; }); renderSrc(); };
  $('#sSet').addEventListener('click', () => setPos(num('sLat'), num('sLon'), num('sHdg')));
  $('#sHome').addEventListener('click', () => setPos(s.home.lat, s.home.lon, NaN));
  $('#sCur').addEventListener('click', () => { ['sLat', 'sLon'].forEach(id => { delete $('#' + id).dataset.dirty; }); $('#sLat').value = s.pos.lat.toFixed(5); $('#sLon').value = s.pos.lon.toFixed(5); });
  $('#sWpGo').addEventListener('click', () => {                  // 30 m vor den Wegpunkt, mit Blick darauf
    const w = M.resolveWps(s.mission.wps, s.home)[Number($('#sWp').value)]; if (!w) return;
    const prev = M.resolveWps(s.mission.wps, s.home)[Number($('#sWp').value) - 1] || s.home, brg = M.geo.bearing(prev, w);
    const p = M.geo.move(w, (brg + 180) % 360, 30); setPos(p.lat, p.lon, brg);
  });
  M.on('source', renderSrc); M.on('simpos', renderSrc); M.on('mission', () => { if (M.currentView === 'control') renderSrc(); });
  M.on('tick', () => { if (M.currentView === 'control') renderSrc(); });
  renderSrc();
  M.on('view', id => { if (id === 'control') { renderParams(); renderNet(); renderSrc(); } });
})();
