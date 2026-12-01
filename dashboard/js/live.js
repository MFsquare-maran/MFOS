/* ===================================================================
   live.js  –  Echte Daten vom Boot (MQTT über WebSocket mit TLS)
   -------------------------------------------------------------------
   Nur aktiv, wenn «Datenquelle: Echte Daten» gewählt ist. Dann liefert diese Datei den Zustand (MFOS.state) aus der
   Telemetrie, und die Befehle gehen ueber MQTT an das Boot (docs/schnittstelle.md). Die Simulation steht still.
   Zugang: eigener Dashboard-Benutzer am Broker (nur lesen + Befehle senden), NICHT die Zugangsdaten des Boots.
   Das Passwort steht nie in den ausgelieferten Dateien: man tippt es unter Einstellungen → Datenquelle ein.
   Es bleibt in sessionStorage (bis zum Schliessen des Tabs), nur mit «merken» in localStorage.
   Befehle, die das Boot noch nicht kann, werden im Dashboard abgewiesen (statt zu tun, als ginge es).
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS, s = M.state;
  const KEY = 'mfos-live', PWKEY = 'mfos-live-pw';

  const L = (M.live = { state: 'off', error: '', boatOnline: null, lastTel: 0, rtt: 0, client: null, cfg: {}, sd: null, fw: '' });
  const pending = new Map();
  L.seen = { cmd: false, mah: false, data: false };      // welche Werte das Boot wirklich schickt

  /* Was das Boot (noch) nicht meldet, zeigt das Dashboard im Echtbetrieb als «–», damit keine Simulationswerte wie echt aussehen */
  M.isUnknown = id => M.source === 'real' && ({ light: false, data: !L.seen.data, rud: !L.seen.cmd, prop: !L.seen.cmd, rem: !L.seen.mah, used: !L.seen.mah }[id] || false);

  let simBackup = null;
  function enterReal() {
    if (!simBackup) simBackup = { mission: M.clone(s.mission), light: s.light, data: M.clone(s.data), home: { ...s.home }, track: s.track, history: s.history, mah: s.power.mah, wh: s.power.wh, eventLog: s.eventLog };
    s.mission = { wps: [], active: 0, round: 1, sync: 'none', name: '–', courseId: null };
    s.light = 0; s.data = { today: 0, sinceReset: 0, total: 0, resetAt: Date.now(), dayKey: new Date().toDateString() };
    L.homeSet = false;                       // Home = erste GPS-Position (das Boot kennt noch keinen Home-Punkt)
    s.track = []; s.history = []; s.eventLog = []; s.power.mah = 0; s.power.wh = 0; s.alarms = [];
    M.emit('mission'); M.emit('alarms'); M.emit('tick');
  }
  function leaveReal() {
    if (!simBackup) return;
    s.home = simBackup.home;
    Object.assign(s, { mission: simBackup.mission, light: simBackup.light, data: simBackup.data, track: simBackup.track, history: simBackup.history, eventLog: simBackup.eventLog });
    s.power.mah = simBackup.mah; s.power.wh = simBackup.wh; simBackup = null;
    M.emit('mission'); M.emit('tick');
  }

  /* ---------- Zugang (Adresse, Benutzer, Kennung gemerkt; Passwort nur auf Wunsch) ---------- */
  function loadCfg() {
    let c = {};
    try { c = JSON.parse(localStorage.getItem(KEY) || '{}') || {}; } catch (e) { /* ignore */ }
    L.cfg = {
      url: c.url || (location.protocol === 'https:' ? `wss://${location.host}/mqtt` : ''),
      user: c.user || 'mfos-dash', id: c.id || 'mfos', remember: !!c.remember
    };
  }
  L.saveCfg = (cfg, pw) => {
    L.cfg = { ...L.cfg, ...cfg };
    try {
      localStorage.setItem(KEY, JSON.stringify(L.cfg));
      sessionStorage.removeItem(PWKEY); localStorage.removeItem(PWKEY);
      if (pw) (L.cfg.remember ? localStorage : sessionStorage).setItem(PWKEY, pw);
    } catch (e) { /* ignore */ }
  };
  const getPw = () => { try { return sessionStorage.getItem(PWKEY) || localStorage.getItem(PWKEY) || ''; } catch (e) { return ''; } };
  L.hasPw = () => !!getPw();
  loadCfg();

  const topic = leaf => `mfos/${L.cfg.id}/${leaf}`;
  const setState = (st, err = '') => { L.state = st; L.error = err; M.emit('live'); };

  /* ---------- Verbindung ---------- */
  L.connect = function () {
    L.disconnect(true);
    if (!window.mqtt) return setState('error', 'MQTT-Bibliothek nicht geladen');
    const pw = getPw();
    if (!L.cfg.url || !/^wss:\/\//.test(L.cfg.url)) return setState('error', 'Adresse muss mit wss:// beginnen (nur verschlüsselt)');
    if (!L.cfg.user || !pw) return setState('error', 'Benutzer und Passwort fehlen');
    if (!/^[a-z0-9][a-z0-9_-]{2,31}$/.test(L.cfg.id)) return setState('error', 'Boots-Kennung ungültig');
    setState('connecting');
    // keepalive 90 s (Mosquitto erlaubt bis 120): Browser bremsen Zeitgeber im Hintergrund auf etwa 1 pro Minute, bei 30 s kam der Ping zu spaet («exceeded timeout»)
    const c = window.mqtt.connect(L.cfg.url, {
      username: L.cfg.user, password: pw, protocolVersion: 4, clean: true,
      clientId: 'mfos-dash-' + Math.random().toString(36).slice(2, 10),
      keepalive: 90, reconnectPeriod: 1000, connectTimeout: 10000
    });
    L.client = c;
    c.on('connect', () => {
      setState('connected');
      // Herzschlag: das Boot braucht ein Lebenszeichen innerhalb von linkTimeout, sonst greift dort der Verbindungs-Failsafe (Stopp).
      // Browser bremsen Zeitgeber in verdeckten Tabs: waehrend einer Fahrt das Dashboard sichtbar lassen oder linkTimeout hoch setzen.
      clearInterval(L.hb); L.hb = setInterval(() => { if (L.state === 'connected') L.cmd('ping', {}, 4000); }, 2000);
      [['telemetry', 0], ['status', 1], ['event', 1], ['ack', 1], ['tune', 1], ['console', 0]].forEach(([leaf, qos]) => c.subscribe(topic(leaf), { qos }));
      M.log('Dashboard mit dem Server verbunden', 'ok');
      setTimeout(L.fetchParams, 800);
    });
    c.on('reconnect', () => M.log('Dashboard: Verbindung zum Server wird neu aufgebaut', 'warn'));
    c.on('offline', () => M.log('Dashboard: Browser meldet «offline» (Netz weg oder Tab im Hintergrund)', 'warn'));
    c.on('close', () => { if (L.state === 'connected') M.log('Verbindung zum Server getrennt', 'warn'); if (L.state !== 'error') setState('connecting'); L.boatOnline = null; });
    c.on('error', e => { const m = String((e && e.message) || e); setState('error', /not authorized|bad user/i.test(m) ? 'Server lehnt Benutzer oder Passwort ab' : m); });
    c.on('message', (t, buf) => { let d; try { d = JSON.parse(buf.toString()); } catch (e) { return; } onMessage(t.split('/')[2], d); });
  };
  L.disconnect = function (silent) {
    clearInterval(L.hb);
    if (L.client) { try { L.client.end(true); } catch (e) { /* ignore */ } L.client = null; }
    pending.forEach(p => p.done({ ok: false, error: 'offline' })); pending.clear();
    L.boatOnline = null;
    s.rc.known = false;
    if (!silent) setState('off');
  };

  /* ---------- Eingehende Nachrichten ---------- */
  const LEVEL = { info: 'info', ok: 'ok', warn: 'warn', crit: 'crit' };
  let lastPow = 0;
  function onMessage(leaf, d) {
    if (leaf === 'telemetry') return onTel(d);
    if (leaf === 'console') { if (typeof d.l === 'string') M.emit('console', d.l); return; }
    if (leaf === 'status') {
      const was = L.boatOnline; L.boatOnline = d.online !== false;
      if (was !== L.boatOnline) { M.log(L.boatOnline ? 'Boot ist online' : 'Boot ist offline', L.boatOnline ? 'ok' : 'crit'); M.emit('tick'); }
      if (L.boatOnline && was !== true) setTimeout(L.fetchParams, 500);
      return;
    }
    if (leaf === 'event') {
      const text = d.text || d.code || 'Ereignis';
      M.log(text, LEVEL[d.level] || 'info');
      if (d.code === 'wifi_result') {
        const wf = s.net.wifi, ok = d.args && d.args.ok;
        if (ok) { wf.state = 'ok'; wf.saved = true; wf.error = ''; } else { wf.state = wf.saved ? 'ok' : 'none'; wf.error = 'Das Boot konnte sich nicht verbinden, der alte Zugang bleibt.'; }
        M.toast(text, ok ? 'ok' : 'crit'); M.emit('net');
      }
      if (d.code === 'estop') s.endReason = 'NOT-AUS';
      if (d.code === 'stopped') s.endReason = 'Manuell gestoppt';
      if (d.code === 'disarmed') s.endReason = 'Entschärft';
      if (d.code === 'failsafe') s.endReason = 'Verbindungsverlust';
      M.emit('tick'); return;
    }
    if (leaf === 'ack') {
      const p = pending.get(d.id); if (p) p.done(d);
    }
  }
  const num = (o, k) => (typeof o[k] === 'number' && isFinite(o[k]));
  function onTel(d) {
    const now = Date.now(), dt = L.lastTel ? Math.min(5, (now - L.lastTel) / 1000) : 0;
    // Diagnose: Luecken und verlorene Pakete sichtbar machen (Laufnummer `seq` vom Boot)
    if (L.lastTel && now - L.lastTel > 3000) M.log(`Telemetrie: ${((now - L.lastTel) / 1000).toFixed(1)} s Pause (Server-Verbindung stand: ${L.state === 'connected' ? 'ja' : 'nein'})`, 'warn');
    if (typeof d.seq === 'number') { if (L.seq != null && d.seq > L.seq + 1) M.log(`Telemetrie: ${d.seq - L.seq - 1} Paket(e) fehlen`, 'warn'); L.seq = d.seq; }
    L.lastTel = now;
    if (num(d, 'lat') && num(d, 'lon')) {
      s.pos = { lat: d.lat, lon: d.lon };
      // Die 3D-Szene misst alles ab Home. Das Boot kennt noch keinen Home-Punkt, und der Platzhalter liegt oft hunderte km entfernt (Szene leer):
      // darum gilt die erste GPS-Position als Home, bis es einen echten Home-Punkt im Boot gibt.
      if (!L.homeSet && d.fix !== false) { L.homeSet = true; s.home = { lat: d.lat, lon: d.lon }; M.log('Home = erste GPS-Position (das Boot kennt noch keinen Home-Punkt)', 'info'); M.emit('home'); }
    }
    if (num(d, 'speed')) s.speed = d.speed;
    if (num(d, 'cmd_throttle') || num(d, 'cmd_rudder')) L.seen.cmd = true;
    if (num(d, 'cmd_throttle')) s.cmd.throttle = d.cmd_throttle;
    if (num(d, 'cmd_rudder')) s.cmd.rudder = d.cmd_rudder;
    if (num(d, 'heading')) s.heading = d.heading;
    if (num(d, 'roll')) s.roll = d.roll;
    if (num(d, 'pitch')) s.pitch = d.pitch;
    if (num(d, 'bat_v')) s.power.v = d.bat_v;
    if (num(d, 'bat_a')) s.power.a = d.bat_a;
    if (num(d, 'bat_w')) s.power.w = d.bat_w;
    if (num(d, 'bat_mah')) { s.power.mah = d.bat_mah; L.seen.mah = true; } else if (dt) s.power.mah += Math.max(0, s.power.a) * 1000 * dt / 3600;   // sonst lokal aufsummiert (nur seit dem Öffnen)
    if (num(d, 'bat_wh')) { s.power.wh = d.bat_wh; L.seen.mah = true; } else if (dt) s.power.wh += Math.max(0, s.power.w) * dt / 3600;
    if (num(d, 'temp_hull')) s.temps.hull = d.temp_hull;
    if (num(d, 'temp_esc')) s.temps.esc = d.temp_esc;
    if (num(d, 'pressure')) s.pressure = d.pressure;
    if (typeof d.leak === 'boolean') s.leak = d.leak;
    if (typeof d.mode === 'string' && M.MODES[d.mode]) s.mode = d.mode;
    if (typeof d.armed === 'boolean') s.armed = d.armed;
    if (typeof d.workshop === 'boolean') s.workshop = d.workshop;
    if (typeof d.rc_signal === 'boolean') { s.rc.known = true; s.rc.signal = d.rc_signal; if (num(d, 'rc_quality')) s.rc.quality = d.rc_quality; }
    if (num(d, 'light_mode')) s.light = d.light_mode; else if (d.light_mode === 0) s.light = 0;
    if (typeof d.pump_mode === 'string') s.pump.mode = d.pump_mode;
    if (num(d, 'pump_speed')) s.pump.speed = d.pump_speed;
    if (num(d, 'home_lat') && num(d, 'home_lon')) { s.home = { lat: d.home_lat, lon: d.home_lon }; L.homeSet = true; s.homeSync = 'ok'; }
    syncMission(d);
    syncFence(d);
    if (typeof d.fix === 'boolean') s.gps.fix = d.fix;
    if (num(d, 'sats')) s.gps.sats = d.sats;
    if (num(d, 'hdop')) s.gps.hdop = d.hdop;
    if (typeof d.pump_on === 'boolean') s.pump.on = d.pump_on;
    if (typeof d.sd === 'boolean') L.sd = d.sd;
    if (typeof d.fw === 'string') L.fw = d.fw;
    if (d.link === 'wifi' || d.link === 'lte') s.net.active = d.link;
    if (num(d, 'lte_dbm')) s.lte.dbm = d.lte_dbm;
    if (typeof d.lte_operator === 'string') s.lte.operator = d.lte_operator;
    if (typeof d.lte_tech === 'string') s.lte.tech = d.lte_tech;
    if (num(d, 'data_lte_mb_reset') || num(d, 'data_lte_mb_total')) { L.seen.data = true; if (num(d, 'data_lte_mb_reset')) s.data.sinceReset = d.data_lte_mb_reset; if (num(d, 'data_lte_mb_total')) s.data.total = d.data_lte_mb_total; }
    if (typeof d.wifi_ssid === 'string') Object.assign(s.net.wifi, { ssid: d.wifi_ssid, saved: !!d.wifi_ssid, state: d.wifi_ssid ? 'ok' : 'none', rssi: num(d, 'wifi_rssi') ? d.wifi_rssi : s.net.wifi.rssi, ip: d.wifi_ip || s.net.wifi.ip });
    if (L.boatOnline === null) L.boatOnline = true;
    liveTick();
  }

  /* ---------- Kurs und Fahrgebiet des Boots in den Zustand uebernehmen ---------- */
  function syncMission(d) {
    if (typeof d.mission_id !== 'string') return;
    const same = s.mission.courseId === d.mission_id;
    if (!same || (d.mission_name && s.mission.name !== d.mission_name)) {
      const c = M.courses && M.courses.get(d.mission_id);                          // gleicher Kurs im Browser gespeichert: dessen Punkte zeigen
      s.mission.courseId = d.mission_id; s.mission.name = d.mission_name || (c && c.name) || d.mission_id;
      if (!same) s.mission.wps = c ? M.clone(c.wps) : [];
      s.mission.sync = 'ok'; M.emit('mission');
    }
    if (num(d, 'wp_active') && s.mission.active !== d.wp_active - 1) { s.mission.active = Math.max(0, d.wp_active - 1); M.emit('mission'); }
    if (num(d, 'round')) s.mission.round = d.round;
  }
  function syncFence(d) {
    if (!num(d, 'fence')) return;
    if (d.fence === 0) { if (s.fence) { s.fence = null; M.emit('fence'); } return; }
    if (!s.fence || s.fence.poly.length !== d.fence) L.fetchFence();
  }
  let fenceBusy = false;
  L.fetchFence = function () {
    if (fenceBusy) return; fenceBusy = true;
    L.cmd('getFence').then(r => {
      fenceBusy = false;
      if (r.ok && Array.isArray(r.poly) && r.poly.length >= 3) { s.fence = { poly: r.poly, zones: r.zones || [], sync: Date.now() }; s.rthRoute = null; M.log('Fahrgebiet vom Boot gelesen', 'info'); M.emit('fence'); }
    });
  };

  /* ---------- Takt (1 Hz, aus state.js step()) ---------- */
  function liveTick() {
    const now = Date.now(), m = /([\d.]+)\s*(ms|s)/.exec(String(s.params.telemetry)), iv = m ? (m[2] === 'ms' ? m[1] / 1000 : +m[1]) : 1;
    const fresh = now - L.lastTel < Math.max(6000, iv * 4000);
    const was = s.online;
    // Kurze Unterbrechungen der Server-Verbindung (Neuaufbau) nicht sofort als «Boot offline» zeigen: bis 8 s Gnadenfrist, solange die Telemetrie nicht zu alt ist
    if (L.state === 'connected') L.lastUp = now;
    const linkOk = L.state === 'connected' || (L.state === 'connecting' && now - (L.lastUp || 0) < 8000);
    s.online = linkOk && L.boatOnline !== false && fresh;
    if (was && !s.online) M.log(`Boot gilt als offline: ${L.state !== 'connected' ? 'Dashboard nicht mit dem Server verbunden' : L.boatOnline === false ? 'Boot hat «offline» gemeldet' : 'keine Telemetrie seit ' + ((now - L.lastTel) / 1000).toFixed(1) + ' s'}`, 'warn');
    s.now = now;
    if (s.online) s.lastSeen = L.lastTel;
    s.latency = L.rtt;
    // Modus SOFT: das Tempo gilt im Boot nur 3 s lang, darum jede Sekunde erneuern
    if (s.online && s.mode === 'SOFT' && s.soft && s.soft.speed > 0 && now - (L.softSent || 0) >= 1000) { L.softSent = now; L.cmd('setSoftSpeed', { kmh: s.soft.speed }, 3000); }
  }
  L.tick = function () {
    liveTick();
    if (!s.online) return;
    if (s.gps.fix && s.pos) {
      s.track.push({ lat: s.pos.lat, lon: s.pos.lon }); if (s.track.length > 4000) s.track.shift();
    }
    s.history.push({ t: s.now, v: s.power.v, a: s.power.a, w: s.power.w, esc: s.temps.esc, hull: s.temps.hull, p: s.pressure, roll: s.roll, pitch: s.pitch, speed: s.speed });
    if (s.history.length > 18000) s.history.shift();
  };

  /* ---------- Befehle mit Quittung ---------- */
  const ERR = {
    expired: 'Befehl abgelaufen', not_armed: 'Boot ist nicht scharf', armed: 'Boot ist scharf', estop_active: 'NOT-AUS ist aktiv', wrong_mode: 'falscher Modus',
    invalid_arg: 'Wert ungültig', unsupported: 'im Boot noch nicht eingebaut', busy: 'Boot ist beschäftigt', no_fence: 'kein Fahrgebiet', offline: 'keine Verbindung',
    timeout: 'keine Antwort vom Boot', no_run: 'nicht möglich', not_stopped: 'Boot ist nicht gestoppt', offline_link: 'braucht Verbindung', no_wifi: 'kein WLAN'
  };
  L.cmd = function (name, args = {}, ttl = 8000) {
    return new Promise(res => {
      if (!L.client || L.state !== 'connected') return res({ ok: false, error: 'offline' });
      const id = 'c-' + Date.now().toString(36) + Math.random().toString(36).slice(2, 5), t0 = Date.now();
      const timer = setTimeout(() => { pending.delete(id); res({ ok: false, error: 'timeout' }); }, 4000);
      pending.set(id, { done: r => { clearTimeout(timer); pending.delete(id); L.rtt = Date.now() - t0; res(r); } });
      L.client.publish(topic('cmd'), JSON.stringify({ id, cmd: name, args, ts: Date.now(), ttl_ms: ttl }), { qos: 1 });
    });
  };
  const report = (label, r) => {
    if (r.ok) { M.toast(`${label} – vom Boot bestätigt`, 'ok'); M.log(`Befehl: ${label} – bestätigt`, 'ok'); }
    else { const t = (ERR[r.error] || r.error) + (r.msg ? ` (${r.msg})` : ''); M.toast(`${label}: ${t}`, 'crit'); M.log(`Befehl: ${label} – ${t}`, 'crit'); }
    return r.ok;
  };

  /* ---------- Parameter vom Boot holen und umrechnen ---------- */
  const TEL = ['100 ms', '200 ms', '500 ms', '1 s', '2 s', '5 s', '10 s'];
  const telMs = v => { const m = /([\d.]+)\s*(ms|s)/.exec(String(v)); return m ? Math.round(m[2] === 'ms' ? +m[1] : +m[1] * 1000) : 1000; };
  L.fetchParams = function () {
    if (L.state !== 'connected') return;
    L.cmd('getParams').then(r => {
      if (!r.ok || !r.params) return;
      M.PARAM_DEFS.forEach(d => {
        const v = r.params[d.key]; if (v == null) return;
        if (d.key === 'telemetry') { const lbl = TEL.find(x => telMs(x) === Math.round(v)); if (lbl) s.params.telemetry = lbl; }
        else if (d.type === 'bool') s.params[d.key] = !!v;
        else if (d.type !== 'select') s.params[d.key] = v;
      });
      if (r.netMode) s.net.mode = r.netMode;
      if (typeof r.sd === 'boolean') L.sd = r.sd;
      s.paramSync = 'ok'; M.log('Einstellungen vom Boot gelesen', 'info'); M.emit('params'); M.emit('net');
    });
  };

  /* ---------- Aktionen im Echtbetrieb ---------- */
  const real = {
    sendParams(p) {
      const args = {};
      M.PARAM_DEFS.forEach(d => {
        const v = p[d.key]; if (v == null) return;
        if (d.key === 'telemetry') args.telemetry = telMs(v);
        else if (d.type === 'bool') args[d.key] = !!v;
        else if (d.type === 'select') return;                 // Text-Auswahl (Verbindungsverlust-Aktion) gehört heute dem Dashboard
        else args[d.key] = Number(v);
      });
      s.paramSync = 'pending'; M.emit('params');
      return L.cmd('setParams', args).then(r => {
        s.paramSync = 'ok';
        if (r.ok) { s.params = { ...M.clone(p) }; if (r.saved === false) M.toast('Übernommen, aber das Boot konnte nicht auf die SD-Karte speichern', 'warn'); }
        M.emit('params'); return report('Einstellungen', r);
      });
    },
    setNetMode(mode) {
      return L.cmd('setNetMode', { mode }, 8000).then(r => { if (r.ok) { s.net.mode = mode; M.emit('net'); if (mode === 'lte') M.toast('LTE startet, das Modem braucht bis zu 2 Minuten. Das Dashboard verliert kurz die Verbindung.', 'warn'); } return report('Verbindungsart', r); });
    },
    setWifi(ssid, pass) {
      if (!ssid) return M.toast('Bitte den WLAN-Namen eingeben', 'warn');
      if (pass.length < 8) return M.toast('WLAN-Passwort: mindestens 8 Zeichen (WPA2)', 'warn');
      s.net.wifi.state = 'connecting'; s.net.wifi.error = ''; M.emit('net');
      return L.cmd('setWifi', { ssid, password: pass }).then(r => {
        if (!r.ok) { s.net.wifi.state = s.net.wifi.saved ? 'ok' : 'none'; M.emit('net'); }
        return report('WLAN senden', r);                       // das Ergebnis kommt später als Ereignis wifi_result
      });
    },
    forgetWifi() { return L.cmd('forgetWifi').then(r => { if (r.ok) { s.net.wifi = { ssid: '', saved: false, state: 'none', rssi: -60, ip: '', error: '' }; M.emit('net'); } return report('WLAN vergessen', r); }); },
    stop() { return L.cmd('stop', {}, 5000).then(r => report('Stopp', r)); },
    disarm() { return L.cmd('disarm', {}, 5000).then(r => report('Entschärfen', r)); },
    estop() { return L.cmd('estop', {}, 5000).then(r => report('NOT-AUS', r)); },
    manual() { return L.cmd('manual').then(r => report('Manuell (Funke)', r)); },
    release() { return L.cmd('release').then(r => report('NOT-AUS freigeben', r)); },
    arm() { return L.cmd('arm').then(r => report('Scharf schalten', r)); },
    start() { return L.cmd('start').then(r => { if (r.ok) { s.endReason = ''; } return report('Mission starten', r); }); },
    rth() { return L.cmd('rth').then(r => report('Return Home', r)); },
    soft() { return L.cmd('soft').then(r => { if (r.ok) s.soft = { speed: 0 }; return report('Manuell Soft', r); }); },
    setSoftSpeed(kmh) { s.soft = { speed: kmh }; L.softSent = Date.now(); return L.cmd('setSoftSpeed', { kmh }, 3000).then(r => { if (!r.ok) report('Soft-Tempo', r); return r.ok; }); },
    setActive(i) { return L.cmd('setActive', { index: i }).then(r => { if (r.ok) { s.mission.active = i; M.emit('mission'); } return report('Wegpunkt ' + (i + 1) + ' aktiv', r); }); },
    skip() { return L.cmd('skip').then(r => report('Punkt überspringen', r)); },
    setLight(id) { return L.cmd('setLight', { mode: id }).then(r => { if (r.ok) s.light = id; return report('Licht-Modus ' + id, r); }); },
    setPumpMode(mode) { return L.cmd('setPumpMode', { mode }).then(r => { if (r.ok) { s.pump.mode = mode; M.emit('tick'); } return report('Pumpe ' + mode, r); }); },
    setPumpSpeed(p) { return L.cmd('setPumpSpeed', { percent: p }).then(r => { if (r.ok) s.pump.speed = p; return report('Pumpe ' + p + ' %', r); }); },
    resetConsumption() { return L.cmd('resetConsumption').then(r => { if (r.ok) { s.power.mah = 0; s.power.wh = 0; s.power.resetAt = Date.now(); } return report('Verbrauchszähler zurücksetzen', r); }); },
    sendHome(p) {
      s.homeSync = 'pending'; M.emit('home');
      return L.cmd('setHome', { lat: p.lat, lon: p.lon }).then(r => { s.homeSync = 'ok'; if (r.ok) { s.home = { lat: p.lat, lon: p.lon }; L.homeSet = true; } M.emit('home'); return report('Home-Position', r); });
    },
    setFence(poly, zones = []) {
      const err = M.fence.validate(poly, s.home, zones);
      if (err) { M.toast('Fahrgebiet abgelehnt: ' + err, 'crit'); return false; }
      return L.cmd('setFence', { poly: poly.map(p => ({ lat: p.lat, lon: p.lon })), zones: zones.map(z => z.map(p => ({ lat: p.lat, lon: p.lon }))) }).then(r => {
        if (r.ok) { s.fence = { poly: M.clone(poly), zones: M.clone(zones), sync: Date.now() }; s.rthRoute = null; M.emit('fence'); if (r.saved === false) M.toast('Übernommen, aber nicht auf der SD-Karte gespeichert', 'warn'); }
        return report('Fahrgebiet setzen (' + poly.length + ' Punkte)', r);
      });
    },
    sendMission(wps, meta = {}) {
      if (!wps.length) return M.toast('Keine Wegpunkte', 'warn');
      if (wps.length > 500) return M.toast('Höchstens 500 Wegpunkte', 'warn');
      const mid = String(meta.id || 'kurs-' + Date.now().toString(36)).toLowerCase().replace(/[^a-z0-9_-]/g, '-').slice(0, 32);
      const conv = w => { if (w.home) { const o = { home: true }; ['speed', 'radius', 'hold', 'light'].forEach(k => { if (w[k] != null) o[k] = w[k]; }); return o; } const o = { lat: w.lat, lon: w.lon }; ['speed', 'radius', 'hold', 'light'].forEach(k => { if (w[k] != null) o[k] = w[k]; }); return o; };
      const CH = 50, parts = Math.ceil(wps.length / CH);
      s.mission.sync = 'pending'; M.emit('mission');
      let chain = Promise.resolve({ ok: true });
      for (let p = 1; p <= parts; p++) {
        chain = chain.then(prev => prev.ok ? L.cmd('setMission', { id: mid, name: meta.name || '', wps: wps.slice((p - 1) * CH, p * CH).map(conv), part: p, parts }, 8000) : prev);
      }
      return chain.then(r => {
        s.mission.sync = 'ok';
        if (r.ok) { s.mission.wps = M.clone(wps); s.mission.active = 0; s.mission.round = 1; s.mission.name = meta.name || null; s.mission.courseId = mid; if (meta.id && M.courses) M.courses.markSent(meta.id); if (r.saved === false) M.toast('Übernommen, aber nicht auf der SD-Karte gespeichert', 'warn'); }
        M.emit('mission');
        return report('Kurs «' + (meta.name || mid) + '» (' + wps.length + ' Punkte)', r);
      });
    }
  };
  // LTE-Zugang (APN und PIN der SIM-Karte) ans Boot. Die PIN geht nur dorthin und wird nie angezeigt.
  M.actions.setLte = function (apn, pin) {
    if (M.source !== 'real') return M.toast('Nur im Echtbetrieb', 'warn');
    return L.cmd('setLte', { apn, pin: pin || '' }).then(r => report('LTE-Zugang speichern', r));
  };
  // Konsole des Boots: eine Zeile ausfuehren (das Boot erlaubt nur Anzeigen und harmlose Einstellungen) oder die Ausgabe mitschneiden
  L.console = (line) => L.cmd('console', line ? { line } : { on: 300 }, 5000);
  const QUIET = ['testEnd', 'tuneLeave', 'tuneEnter'];     // werden beim Seitenwechsel automatisch gerufen: im Echtbetrieb nichts tun, keine Meldung
  const KEEP = ['setSource', 'simSetPos'];
  Object.keys(M.actions).forEach(k => {
    if (KEEP.includes(k)) return;
    const orig = M.actions[k];
    M.actions[k] = function (...a) {
      if (M.source !== 'real') return orig.apply(this, a);
      if (real[k]) return real[k](...a);
      if (QUIET.includes(k)) return false;
      M.toast('Dieser Befehl ist im Boot noch nicht eingebaut (Echtbetrieb)', 'warn');
      return false;
    };
  });

  /* ---------- Start ---------- */
  M.on('source', src => { if (src === 'real') { enterReal(); if (L.hasPw()) L.connect(); } else { L.disconnect(); leaveReal(); } });
  if (M.source === 'real') { enterReal(); if (L.hasPw()) setTimeout(L.connect, 0); }
})();
