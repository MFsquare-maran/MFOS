/* ===================================================================
   map.js  –  Leaflet-Hilfen: Karten mit Dunkel/Hell/Satellit,
              Boots-, Wegpunkt- und Home-Marker
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS;

  // Esri-Kacheln (ohne API-Key). OSM-Tiles sind für Apps ohne eigene
  // Tile-Policy-Konformität gesperrt (403) und werden bewusst nicht genutzt.
  const ESRI = 'https://server.arcgisonline.com/ArcGIS/rest/services/';
  const ATTR = 'Tiles &copy; Esri';
  const mk = () => ({
    dark: L.tileLayer(ESRI + 'Canvas/World_Dark_Gray_Base/MapServer/tile/{z}/{y}/{x}', { attribution: ATTR, maxNativeZoom: 16, maxZoom: 22 }),
    light: L.tileLayer(ESRI + 'World_Street_Map/MapServer/tile/{z}/{y}/{x}', { attribution: ATTR, maxNativeZoom: 19, maxZoom: 22 }),
    sat: L.tileLayer(ESRI + 'World_Imagery/MapServer/tile/{z}/{y}/{x}', { attribution: ATTR, maxNativeZoom: 19, maxZoom: 22 })
  });

  const entries = [];
  // Das Boot ist schwarz/weiss und passt sich der Karte an (Farben in style.css: .map-dark / .map-light / .map-sat)
  const setKind = (map, kind) => {
    const el = map.getContainer();
    el.classList.remove('map-dark', 'map-light', 'map-sat');
    el.classList.add('map-' + kind);
  };
  M.setMapKind = (map, kind) => {                       // Grundkarte wechseln ('dark' | 'light' | 'sat'), z. B. Satellit fuer die Verschmelzung mit 3D
    const e = entries.find(x => x.map === map); if (!e) return;
    Object.entries(e.layers).forEach(([k, l]) => { if (k !== kind && map.hasLayer(l)) map.removeLayer(l); });
    if (!map.hasLayer(e.layers[kind])) e.layers[kind].addTo(map);
    setKind(map, kind);
  };
  M.maps = {
    create(id, opts = {}) {
      const c = opts.center || M.state.home;
      const map = L.map(id, { zoomControl: true, attributionControl: true }).setView([c.lat, c.lon], opts.zoom || 16);
      const layers = mk();
      layers[M.theme()].addTo(map);
      setKind(map, M.theme());
      map.on('baselayerchange', e => {
        const kind = e.layer === layers.sat ? 'sat' : e.layer === layers.dark ? 'dark' : 'light';
        setKind(map, kind);
      });
      L.control.layers({ 'Dunkel': layers.dark, 'Hell': layers.light, 'Satellit': layers.sat }, null, { collapsed: true, position: 'topright' }).addTo(map);
      entries.push({ map, layers });
      return map;
    }
  };
  M.on('theme', t => entries.forEach(({ map, layers }) => {
    if (map.hasLayer(layers.sat)) return;
    map.removeLayer(layers.dark); map.removeLayer(layers.light);
    layers[t].addTo(map);
  }));

  /* ---------- Marker ---------- */
  M.mapIcons = {
    boat(lamps = true) {
      // Boot von oben: Bug zeigt nach oben (wird per CSS auf den Kurs gedreht), Lampen folgen dem Lichtmodus
      return L.divIcon({
        className: 'boat-icon' + (lamps ? ' lamp-host' : ''), iconSize: [26, 64], iconAnchor: [13, 32],
        html: M.boatTop('10 0 40 100')
      });
    },
    wp(n, state = '') {
      return L.divIcon({ className: '', iconSize: [0, 0], html: `<div class="wp-pin ${state}">${n}</div>` });
    },
    home() {
      return L.divIcon({ className: '', iconSize: [0, 0], html: '<div class="wp-pin home">H</div>' });
    }
  };
  M.setBoatHeading = (marker, deg) => {
    const el = marker.getElement && marker.getElement();
    const svg = el && el.querySelector('svg');
    if (svg) svg.style.transform = `rotate(${deg}deg)`;
  };

  /* Karten neu zeichnen, wenn die Ansicht sichtbar wird */
  M.invalidateOnShow = (viewId, getMap) => M.on('view', id => {
    if (id !== viewId) return;
    const m = getMap(); if (m) setTimeout(() => m.invalidateSize(), 30);
  });
})();
