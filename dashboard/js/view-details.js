/* ===================================================================
   view-details.js  –  Werte-Karten fuer Live → Details (3D-Ansicht)
   -------------------------------------------------------------------
   Liefert die Liste der Werte (M.detail.CARDS) mit Anzeige-Zustand und
   die Bogen-Zeiger (analoge Anzeigen). Gezeichnet werden die Karten von
   view-boat.js, ausserhalb des Bootes, mit Linie zum Bauteil.
   Liest nur den Zustand (MFOS.state), erfindet keine Werte.
   Skalen der Zeiger sind Annahmen (Strom 0 bis 20 A, Innenraum 10 bis
   70 °C, ESC 20 bis 100 °C).
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS, s = M.state;
  const A0 = -120, SPAN = 240, CX = 50, CY = 46, R = 38;               // Bogen von -120° bis +120°, 0° = oben
  const pt = (a, r) => [CX + r * Math.sin(a * Math.PI / 180), CY - r * Math.cos(a * Math.PI / 180)];
  const arc = (a0, a1, r) => {
    const [x0, y0] = pt(a0, r), [x1, y1] = pt(a1, r);
    return `M${x0.toFixed(2)} ${y0.toFixed(2)}A${r} ${r} 0 ${a1 - a0 > 180 ? 1 : 0} 1 ${x1.toFixed(2)} ${y1.toFixed(2)}`;
  };
  const clamp01 = v => Math.min(1, Math.max(0, v));
  const tcls = (v, w, c) => v >= c ? 'crit' : v >= w ? 'warn' : 'ok';

  function gaugeSvg(needle) {
    let ticks = '';
    for (let i = 0; i <= 10; i++) {
      const a = A0 + SPAN * i / 10, [x0, y0] = pt(a, R - 8), [x1, y1] = pt(a, R - (i % 5 === 0 ? 14 : 11));
      ticks += `<line x1="${x0.toFixed(1)}" y1="${y0.toFixed(1)}" x2="${x1.toFixed(1)}" y2="${y1.toFixed(1)}" stroke="currentColor" stroke-width="${i % 5 === 0 ? 1.6 : 1}" opacity=".55"/>`;
    }
    return `<svg viewBox="4 4 92 78" aria-hidden="true">
      <path d="${arc(A0, A0 + SPAN, R)}" class="g-track"/>
      <path d="" class="g-val"/>
      ${ticks}
      ${needle ? `<g class="g-needle"><line x1="${CX}" y1="${CY}" x2="${CX}" y2="${CY - R + 6}"/></g>` : ''}
      <circle cx="${CX}" cy="${CY}" r="${needle ? 4 : 2.5}" class="g-hub"/>
    </svg>`;
  }

  /* Karten: id, Titel, Anker (Bauteil im Modell), Vorrang (kleiner = wichtiger; bei wenig Platz fallen hohe Zahlen weg),
     f() = Anteil 0 bis 1 fuer den Bogen, Zustand, Wert, Zusatzzeile. gauge: 'arc' | 'needle' | 'lamps' | 'none' */
  const CARDS = [
    { id: 'spd', label: 'Tempo', anchor: 'board', prio: 0, gauge: 'needle', f: () => {
      const lim = M.speedLimit().kmh;
      return { frac: s.speed / Math.max(lim * 1.25, 1), st: 'ok', val: `${M.fmtSpd(s.speed)} ${M.spdUnit()}`, sub: `Ziel ${M.fmtSpd(lim)} ${M.spdUnit()}`, tip: 'Geschwindigkeit über Grund' };
    } },
    { id: 'bat', label: 'Akku', anchor: 'battery', prio: 1, gauge: 'arc', f: () => {
      const soc = M.soc(s.power.v), P = s.params;
      return { frac: soc / 100, st: s.power.v <= P.battCrit ? 'crit' : s.power.v <= P.battWarn ? 'warn' : 'ok', val: `${soc.toFixed(0)} %`, sub: `${s.power.v.toFixed(1)} V`, tip: 'Ladezustand aus der Spannung (Schätzung)' };
    } },
    { id: 'esc', label: 'ESC', anchor: 'esc', prio: 2, gauge: 'needle', f: () => ({ frac: (s.temps.esc - 20) / 80, st: tcls(s.temps.esc, s.params.escWarn, s.params.escCrit), val: `${s.temps.esc.toFixed(1)} °C`, sub: `Warnung ${s.params.escWarn} · kritisch ${s.params.escCrit}`, tip: 'Temperatur des Fahrtreglers, Skala 20 bis 100 °C' }) },
    { id: 'cur', label: 'Strom', anchor: 'xt90', prio: 3, gauge: 'needle', f: () => ({ frac: s.power.a / 20, st: 'ok', val: `${s.power.a.toFixed(1)} A`, sub: `${s.power.w.toFixed(0)} W`, tip: 'Strom und Leistung (alles zusammen), Skala 0 bis 20 A' }) },
    { id: 'leak', label: 'Leck', anchor: 'leak', prio: 4, gauge: 'none', f: () => ({ st: s.leak ? 'crit' : 'ok', val: s.leak ? 'WASSER!' : 'trocken', sub: '' }) },
    { id: 'gps', label: 'GPS', anchor: 'gps', prio: 5, gauge: 'none', f: () => ({ st: s.gps.fix ? (s.gps.sats < 8 || s.gps.hdop > 2 ? 'warn' : 'ok') : 'warn', val: s.gps.fix ? `${s.gps.sats} Sat.` : 'kein Fix', sub: s.gps.fix ? `HDOP ${s.gps.hdop.toFixed(1)}` : '' }) },
    { id: 'lte', label: 'Funk', anchor: 'lte', prio: 6, gauge: 'none', f: () => s.net.active === 'wifi'
      ? { st: 'ok', val: `${s.net.wifi.rssi.toFixed(0)} dBm`, sub: `WLAN ${s.net.wifi.ssid}` }
      : { st: s.net.active === 'none' ? 'crit' : s.lte.dbm < -105 ? 'warn' : 'ok', val: s.net.active === 'lte' ? `${s.lte.dbm.toFixed(0)} dBm` : 'keine', sub: s.net.active === 'lte' ? `LTE ${s.lte.operator}` : '' } },
    { id: 'rc', label: 'Sender', anchor: 'board', prio: 6.5, gauge: 'arc', f: () => {
      if (M.source !== 'real' || !s.rc.known) return { st: 'idle', val: '–', sub: M.source === 'real' ? 'Boot meldet das noch nicht' : 'nur im Echtbetrieb', frac: 0 };
      const leading = s.mode === 'MANUAL' || s.mode === 'SOFT';
      const st = !s.rc.signal ? (leading ? 'crit' : 'idle') : leading && s.rc.quality < M.RC_WARN_PCT ? 'warn' : 'ok';
      return { frac: s.rc.signal ? s.rc.quality / 100 : 0, st, val: s.rc.signal ? `${s.rc.quality} %` : 'kein Signal', sub: leading ? (st === 'warn' ? 'Schlechte Funkverbindung' : 'Sender führt') : 'Sender führt nicht', tip: 'Signalqualität der Fernsteuerung. Gewarnt wird nur in Manuell und Manuell Soft.' };
    } },
    { id: 'rud', label: 'Ruder', anchor: 'rudder', prio: 7, gauge: 'none', f: () => { const a = (s.cmd.rudder - 50) / 50 * 60; return { st: 'idle', val: `${a > 0 ? '+' : ''}${a.toFixed(0)}°`, sub: a > 1 ? 'Steuerbord' : a < -1 ? 'Backbord' : 'Mitte' }; } },
    { id: 'prop', label: 'Antrieb', anchor: 'rotor', prio: 8, gauge: 'arc', f: () => ({ frac: s.cmd.throttle / 100, st: s.cmd.throttle > 0 ? 'ok' : 'idle', val: `${s.cmd.throttle.toFixed(0)} %`, sub: 'Soll Gas' }) },
    { id: 'pump', label: 'Kühlpumpe', anchor: 'pump', prio: 9, gauge: 'arc', f: () => {
      const mode = { auto: 'Auto', on: 'Ein', off: 'Aus' }[s.pump.mode];
      return { frac: s.pump.on ? M.pumpSpeed() / 100 : 0, st: s.pump.on ? 'ok' : 'idle', val: s.pump.on ? `${M.pumpSpeed()} %` : 'Aus', sub: `Modus ${mode}` };
    } },
    { id: 'hull', label: 'Innenraum', anchor: 'board', prio: 10, gauge: 'needle', f: () => ({ frac: (s.temps.hull - 10) / 60, st: tcls(s.temps.hull, s.params.hullWarn, 999), val: `${s.temps.hull.toFixed(1)} °C`, sub: `Warnung ab ${s.params.hullWarn}`, tip: 'Temperatur im Rumpf, Skala 10 bis 70 °C' }) },
    { id: 'rem', label: 'Restlaufzeit', anchor: 'battery', prio: 11, gauge: 'arc', f: () => {
      const cap = s.params.battCap, sec = Math.max(0, cap - s.power.mah) / Math.max(s.power.a * 1000, 1) * 3600;
      return { frac: Math.max(0, cap - s.power.mah) / cap, st: sec < 300 ? 'crit' : sec < 900 ? 'warn' : 'ok', val: M.fmtDur(sec), sub: `bei ${s.power.a.toFixed(1)} A` };
    } },
    { id: 'used', label: 'Verbraucht', anchor: 'battery', prio: 12, gauge: 'arc', f: () => {
      const cap = s.params.battCap, f = s.power.mah / cap;
      return { frac: f, st: f >= 1 ? 'crit' : f >= 0.8 ? 'warn' : 'ok', val: `${s.power.mah.toFixed(0)} mAh`, sub: `${s.power.wh.toFixed(1)} Wh` };
    } },
    { id: 'light', label: 'Licht', anchor: 'ledw', prio: 13, gauge: 'lamps', f: () => ({ st: s.light ? 'ok' : 'idle', val: M.LIGHT_MODES[s.light].name, sub: '' }) },
    { id: 'data', label: 'LTE-Daten', anchor: 'lte', prio: 14, gauge: 'arc', f: () => {
      const pct = s.data.sinceReset / s.params.dataLimit * 100;
      return { frac: pct / 100, st: pct >= 100 ? 'crit' : pct >= 80 ? 'warn' : 'ok', val: `${s.data.sinceReset.toFixed(0)} MB`, sub: `${pct.toFixed(0)} % von ${s.params.dataLimit}` };
    } }
  ];

  /* Karte bauen und aktualisieren */
  function build(c) {
    const g = c.gauge === 'lamps' ? M.boatTop('0 0 60 100', '', 'lamp-host') : c.gauge === 'none' ? '<i class="bc-dot"></i>' : gaugeSvg(c.gauge === 'needle');
    const el = document.createElement('div');
    el.className = 'b-card'; el.dataset.id = c.id;
    el.innerHTML = `<div class="bc-g ${c.gauge}">${g}</div><div class="bc-t"><label>${c.label}</label><b></b><small></small></div>`;
    return el;
  }
  function paint(el, c) {
    const d = (M.isUnknown && M.isUnknown(c.id)) ? { st: 'idle', val: '–', sub: 'Boot meldet das noch nicht', frac: 0 } : c.f();   // Echtbetrieb: Unbekanntes nicht erfinden
    el.dataset.st = d.st;
    el.title = d.tip || '';
    el.querySelector('b').textContent = d.val;
    el.querySelector('small').textContent = d.sub || '';
    if (c.gauge === 'arc' || c.gauge === 'needle') {
      const f = clamp01(d.frac);
      el.querySelector('.g-val').setAttribute('d', f > 0.004 ? arc(A0, A0 + SPAN * f, R) : '');
      const n = el.querySelector('.g-needle'); if (n) n.setAttribute('transform', `rotate(${A0 + SPAN * f} ${CX} ${CY})`);
    }
    return d;
  }
  M.detail = { CARDS, build, paint, gaugeSvg };

  /* Alle Werte in der Seitenspalte von Live (Übersicht) */
  const host = document.getElementById('ovData');
  if (host) {
    const side = CARDS.map(c => { const el = build(c); host.appendChild(el); return { c, el }; });
    const draw = () => { if (M.currentView === 'live') side.forEach(k => paint(k.el, k.c)); };
    M.on('tick', draw); M.on('view', id => { if (id === 'live') draw(); });
  }
})();
