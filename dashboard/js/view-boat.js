/* ===================================================================
   view-boat.js  –  Live → «Details»: das Boot im Wasser (3D), alle Bojen,
                    die ganze Strecke und grosse Werte links und rechts
   -------------------------------------------------------------------
   Ersetzt in der Mitte die Karte (Umschalter «Karte | Details»).
   Modell: assets/boat.glb (Inventor, vereinfacht), assets/buoy.glb (STEP).
   Koordinaten im Boots-Modell: Meter, +Y oben, +Z = Bug, +X = Backbord
   (links), Heck bei z = 0, Ruderachse bei x = 0, z = 0.
   WELT (1:1, in Metern, Ursprung = Home): +Z = Norden, +X = Westen, +Y oben.
   Das Boot faehrt und dreht sich in dieser festen Welt; Bojen und Pfad
   stehen an ihrem echten Platz, nichts wird verzerrt. Weit
   entfernte Marken (Bojen, Linien) wachsen mit der Entfernung,
   damit man sie von weitem sieht.
   Nachtszene: dunkler Himmel, dunkles Wasser. Lampen von Boot und Bojen
   (rot blinkend) beleuchten Boot UND Wasser.
   Teile werden nach dem Namen aus Inventor gefunden (PARTS).
   three.js liegt lokal in vendor/three (r147, MIT), wird erst beim ersten
   Oeffnen geladen. Werte kommen aus MFOS.state, nichts wird erfunden.
   =================================================================== */
(function () {
  'use strict';
  const M = window.MFOS, s = M.state, $ = M.$;
  const DEG = Math.PI / 180;
  const RUDDER_TOTAL_DEG = 120;                       // voller Servoweg 0 bis 100 % = 120° insgesamt (Angabe des Besitzers)
  const PROP_DIR = -1;                                // Drehrichtung des Propellers bei Vorwaertsfahrt (Angabe des Besitzers)
  const LEAK_POS = [0, 0.010, 0.373];                 // Leck-Sensor: Inventor x 0, y -373,3 mm, z 10 mm → hier (x, z, -y); Annahme, bitte pruefen
  const WATERLINE = 0.04;                             // Hoehe der Wasserlinie am Rumpf (m, vom Kiel)
  const BUOY_H = 1.3;                                 // Anzeigehoehe der Boje (m)
  const SWAY = { wave: 0.25, state: 0.35, bob: 0.5, damp: 2.5 };   // Schaukeln: sehr gedaempft (Gyro-Daten kommen spaeter dazu)
  const NFULL = 5, NLIGHT = 4 + NFULL;               // Bojen mit vollem Modell und Licht (zuletzt erreichte + 4 voraus); alle anderen als einfache Marke
  const FAR = 6000;
  const PARTS = {
    rudder: 'Rudder:1', rotor: 'Thruster Motor_Rotor_2', ledR: 'LED:5', ledG: 'LED:4', ledW1: 'LED:1', ledW2: 'LED:2', plate: 'Battery_Deck_Top_Plate:1'
  };
  const XRAY = /^(MFOS_1\.1|Deck_all_new|Uder_Deck|Silikon|Battery_Deck|Deck_c_Abd|Mast_sealing)/;   // Rumpf und Deck (im Modus «Innen sichtbar» durchsichtig)
  // Lampen: Farbe der leuchtenden Koerper (nicht ueber 1, sonst wird es weiss), Glanz, Punktlicht, Licht aufs Wasser
  const LAMP = {
    r: { part: PARTS.ledR, col: 0xff1424, emi: 1.0, glow: 0.12, gop: 0.5, light: 1.3, water: 0.5 },
    g: { part: PARTS.ledG, col: 0x00e460, emi: 1.0, glow: 0.12, gop: 0.5, light: 1.3, water: 0.5 },
    w1: { part: PARTS.ledW1, col: 0xeaf1ff, emi: 1.5, glow: 0.15, gop: 0.65, light: 1.2, water: 0.45 },
    w2: { part: PARTS.ledW2, col: 0xeaf1ff, emi: 1.5, glow: 0.15, gop: 0.65, light: 1.2, water: 0.45 }
  };

  let boatShadow, zoneRibs = [], waterY = 0.08, fenceCurtain, T = null, renderer, scene, camera, controls, model, boatRoot, boatPivot, size, waterMat, waterMesh, skyMesh, boatMarker, trail;
  let ready = false, loading = false, failed = false, raf = 0, last = 0, lastSlow = 0, curView = 'chase', userMoved = false, showLabels = false, xray = false;
  let rudderPivot, rotorPivot, rudderAngle = 0, spin = 0, mode = 'boat', swayRX = 0, swayRZ = 0, swayY = 0, lastTrail = 0;
  const nodes = {}, leds = {}, boatLights = [], cards = [], xrayMats = [], buoys = [], markers = [], buoyLights = [], ribs = {};
  const boatW = { x: 0, z: 0, yaw: 0, init: false }, prevB = { x: 0, z: 0 };
  let sampleLat = 0, sampleLon = 0, sampleT = 0;
  let buoyTpl = null, leakMarker = null, glowTex = null;
  const envLights = {};
  const L_ = window.L;
  const smooth = (a, b, x) => { const t = Math.min(1, Math.max(0, (x - a) / (b - a))); return t * t * (3 - 2 * t); };
  let lampK = 1, lampFx = 1, envKey = '', cmpGroup, cmpRose, cmpHdg, cmpTgt, showCmp = true, mapAmt = 0, lastMapSync = 0;

  /* Details ist die einzige Ansicht in der Mitte; die Karte steckt als Untergrund darin (siehe syncMap). */
  M.liveMain = 'boat';

  /* ---------- Skripte laden (nur beim ersten Oeffnen) ---------- */
  const loadScript = src => new Promise((res, rej) => { const e = document.createElement('script'); e.src = src; e.onload = res; e.onerror = () => rej(new Error(src)); document.head.appendChild(e); });
  async function ensure() {
    if (ready || loading || failed) return;
    loading = true; msg('3D-Modell wird geladen …');
    try {
      const probe = document.createElement('canvas');
      if (!(probe.getContext('webgl2') || probe.getContext('webgl'))) throw new Error('WebGL wird von diesem Gerät oder Browser nicht unterstützt');
      for (const f of ['three.min.js', 'OrbitControls.js', 'GLTFLoader.js']) await loadScript('vendor/three/' + f);
      T = window.THREE;
      await setup();
      ready = true; msg('');
    } catch (e) { failed = true; msg('3D-Ansicht nicht verfügbar: ' + e.message); }
    loading = false;
  }
  function msg(t) { const el = $('#boatMsg'); el.textContent = t; el.hidden = !t; }

  /* ---------- Wellen (gleiche Formel im Shader und fuer Boot und Bojen), Welt-Koordinaten ---------- */
  const WAVES = [[0.8, 0.6, 2.6, 0.022, 1.6], [-0.5, 0.85, 4.1, 0.012, 2.3], [0.2, -0.97, 7.0, 0.005, 3.3]];   // Richtung x, z, k, Hoehe, Tempo
  function waveAt(x, z, t) {
    let h = 0, gx = 0, gz = 0;
    for (const [dx, dz, k, a, w] of WAVES) { const ph = (dx * x + dz * z) * k + w * t; h += a * Math.sin(ph); const c = a * k * Math.cos(ph); gx += dx * c; gz += dz * c; }
    return { h, gx, gz };
  }
  const WATER_VS = `
    uniform float uTime; uniform vec3 uBoat;
    varying vec3 vWorld; varying vec3 vN; varying float vH;
    void wave(vec2 p, vec2 d, float k, float a, float w, inout float h, inout vec2 g) {
      float ph = dot(d, p) * k + w * uTime; h += a * sin(ph); g += d * k * a * cos(ph);
    }
    void main() {
      vec4 w0 = modelMatrix * vec4(position, 1.0); vec2 p = w0.xz;
      float fade = exp(-length(p - uBoat.xy) * 0.025);                  // Wellen nur in der Naehe (spart auch Flimmern in der Ferne)
      float h = 0.0; vec2 g = vec2(0.0);
      wave(p, vec2(0.8, 0.6), 2.6, 0.022, 1.6, h, g);
      wave(p, vec2(-0.5, 0.85), 4.1, 0.012, 2.3, h, g);
      wave(p, vec2(0.2, -0.97), 7.0, 0.005, 3.3, h, g);
      h *= fade; g *= fade;
      vN = normalize(vec3(-g.x, 1.0, -g.y)); vH = h; vWorld = vec3(w0.x, w0.y + h, w0.z);
      gl_Position = projectionMatrix * viewMatrix * vec4(vWorld, 1.0);
    }`;
  /* Boot-Koordinaten (loc.x seitlich, loc.y = vorwaerts): Bug bei +0.5, Heck bei -0.5, halbe Breite 0,145 m.
     Schaum am Rumpf, Bugwelle (V ab dem Bug). Die Heckwelle ist ein eigenes Band (Spur des Bootes, folgt jeder Kurve). */
  const WATER_FS = `
    uniform float uFade; uniform vec3 uDeep; uniform vec3 uShallow; uniform vec3 uFog; uniform vec3 uMoon; uniform float uSunI; uniform vec3 uSpec; uniform float uSpeed; uniform float uTime; uniform vec3 uBoat;
    uniform vec3 uLP[${NLIGHT}]; uniform vec3 uLC[${NLIGHT}];
    varying vec3 vWorld; varying vec3 vN; varying float vH;
    float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
    float noise(vec2 p) { vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
      return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y); }
    float hullHW(float z) { float t = clamp(abs(z) / 0.52, 0.0, 1.0); return 0.145 * (1.0 - pow(t, 2.4)); }
    float hullRing(vec2 p) { return smoothstep(0.05, 0.0, abs(abs(p.x) - hullHW(p.y) - 0.02)) * step(abs(p.y), 0.56); }
    float bowWave(vec2 p, float sp) {
      float zb = 0.5 - p.y, ax = abs(p.x);
      float arm = smoothstep(0.06, 0.0, abs(ax - (0.07 + 0.30 * max(zb, 0.0)))) * smoothstep(-0.05, 0.1, zb) * smoothstep(0.55, 0.0, zb);   // nur der erste Abschnitt am Bug
      float curl = smoothstep(0.20, 0.0, length(vec2(p.x * 1.3, p.y - 0.56)));
      return (arm + curl * 0.9) * (0.2 + 0.8 * sp);
    }
    void main() {
      vec3 V = normalize(cameraPosition - vWorld), N = normalize(vN);
      float fres = pow(1.0 - max(dot(N, V), 0.0), 3.0);
      // Boot-Koordinaten dieses Punktes
      vec2 rel = vWorld.xz - uBoat.xy; float cy = cos(uBoat.z), sy = sin(uBoat.z);
      vec2 loc = vec2(rel.x * cy - rel.y * sy, rel.x * sy + rel.y * cy);      // x = seitlich (Backbord +), y = vorwaerts
      bool above = cameraPosition.y > vWorld.y;                       // Kamera ueber dem Wasser (unabhaengig von der Dreiecks-Drehrichtung des Gitters)
      if (above) discard;                                             // von oben gibt es keine Wassersimulation: die Karte ist der Boden. Unter Wasser sieht man die Unterseite.
      if (!above) {                                                  // Wasseroberflaeche von unten gesehen
        vec3 u = mix(uDeep * 2.4, uFog * 0.7, 0.25 + 0.4 * fres);
        for (int i = 0; i < ${NLIGHT}; i++) { vec3 Lv = uLP[i] - vWorld; u += uLC[i] / (1.0 + dot(Lv, Lv) * 1.5) * 0.4; }
        gl_FragColor = vec4(u, 0.55 * (1.0 - uFade)); return;
      }
      if (abs(loc.y) < 0.52 && abs(loc.x) < hullHW(loc.y) * 0.97) discard;     // im Rumpf gibt es kein Wasser
      vec3 col = mix(uDeep, uShallow, 0.25 + 0.5 * (1.0 - fres));
      col = mix(col, uFog * 1.6, fres * 0.5);
      vec3 R = reflect(-uMoon, N); col += uSpec * pow(max(dot(R, V), 0.0), 70.0) * uSunI;
      for (int i = 0; i < ${NLIGHT}; i++) {                          // Lampen leuchten das Wasser an: Schein und Glitzer
        vec3 Lv = uLP[i] - vWorld; float d2 = dot(Lv, Lv), att = 1.0 / (1.0 + d2 * 1.1); vec3 Ld = normalize(Lv);
        float sp = pow(max(dot(reflect(-Ld, N), V), 0.0), 28.0);
        col += uLC[i] * (att * 0.5 + sp * att * 1.6);
      }
      float crest = smoothstep(0.030, 0.046, vH) * 0.22;
      float tex = 0.5 + 0.5 * noise(vWorld.xz * 7.0 + vec2(0.0, uTime * 0.6));
      float foam = clamp(crest + hullRing(loc) * 0.55 + bowWave(loc, uSpeed) * 0.9 * tex, 0.0, 0.9);
      col = mix(col, vec3(0.75, 0.82, 0.9), foam);
      float dist = length(vWorld - cameraPosition);
      float f = 1.0 - exp(-pow(dist * 0.0022, 2.0));
      float edge = 1.0 - smoothstep(900.0, 1700.0, length(vWorld.xz - cameraPosition.xz));        // der Wasserrand ist nie als Viereck sichtbar
      gl_FragColor = vec4(mix(col, uFog, f), 0.95 * (1.0 - uFade) * edge);
    }`;
  const SKY_FS = `
    uniform vec3 uTop; uniform vec3 uMid; uniform vec3 uHor; uniform float uFade; uniform vec3 uSun; uniform float uSunI; uniform float uStars; varying vec3 vP;
    void main() {
      vec3 d = normalize(vP); float h = clamp(d.y, 0.0, 1.0);
      vec3 c = mix(uHor, uMid, smoothstep(0.0, 0.2, h)); c = mix(c, uTop, smoothstep(0.1, 0.8, h));
      float st = step(0.9988, fract(sin(dot(floor(d.xz * 300.0 / (d.y + 0.3)), vec2(12.9898, 78.233))) * 43758.5453)) * smoothstep(0.25, 0.6, h);
      float sg = max(dot(d, normalize(uSun)), 0.0);
      c += vec3(1.0, 0.72, 0.42) * (pow(sg, 8.0) * 0.3 + pow(sg, 160.0) * 2.2) * uSunI;               // Sonne (nur wenn sie ueber dem Horizont steht)
      gl_FragColor = vec4(c + vec3(st) * 0.7 * uStars, 1.0 - uFade);                       // Sterne nur nachts
    }`;

  /* ---------- Hilfen: Welt-Koordinaten, Baender ---------- */
  const toWorld = p => ({ x: -(p.lon - s.home.lon) * 111320 * Math.cos(s.home.lat * DEG), z: (p.lat - s.home.lat) * 111320 });
  const wrap180 = a => ((((a + 180) % 360) + 360) % 360) - 180;
  const subdivide = (pts, maxLen) => { if (!pts.length) return []; const out = []; for (let i = 0; i < pts.length - 1; i++) { const a = pts[i], b = pts[i + 1], n = Math.max(1, Math.ceil(a.distanceTo(b) / maxLen)); for (let k = 0; k < n; k++) out.push(a.clone().lerp(b, k / n)); } out.push(pts[pts.length - 1].clone()); return out; };
  /* Flaches Band auf dem Wasser, dessen Breite mit der Entfernung zur Kamera waechst (damit Linien von weitem sichtbar bleiben) */
  class Ribbon {
    constructor(cap, color, opacity) {
      this.cap = cap; this.pos = new Float32Array(cap * 6); this.geo = new T.BufferGeometry();
      this.attr = new T.BufferAttribute(this.pos, 3); this.geo.setAttribute('position', this.attr);
      const idx = []; for (let i = 0; i < cap - 1; i++) { const a = 2 * i, b = a + 1, c = a + 2, d = a + 3; idx.push(a, b, c, b, d, c); } this.geo.setIndex(idx);
      this.mesh = new T.Mesh(this.geo, new T.MeshBasicMaterial({ color, transparent: true, opacity, side: T.DoubleSide, depthWrite: false })); this.mesh.renderOrder = 5; this.mesh.frustumCulled = false; scene.add(this.mesh);
    }
    update(points, cam, w0, k, wm) {
      const n = Math.min(points.length, this.cap), p = this.pos;
      for (let i = 0; i < n; i++) {
        const a = points[Math.max(0, i - 1)], b = points[Math.min(n - 1, i + 1)], q = points[i];
        let dx = b.x - a.x, dz = b.z - a.z; const l = Math.hypot(dx, dz) || 1; dx /= l; dz /= l;
        const w = (w0 + k * Math.hypot(q.x - cam.x, q.z - cam.z)) / 2 * (wm ? wm[i] : 1), y = q.y + 0.02 + 0.0015 * Math.hypot(q.x - cam.x, q.z - cam.z);
        p[i * 6] = q.x - dz * w; p[i * 6 + 1] = y; p[i * 6 + 2] = q.z + dx * w; p[i * 6 + 3] = q.x + dz * w; p[i * 6 + 4] = y; p[i * 6 + 5] = q.z - dx * w;
      }
      this.attr.needsUpdate = true; this.geo.setDrawRange(0, Math.max(0, n - 1) * 6); this.mesh.visible = n > 1;
    }
  }

  /* ---------- Szene aufbauen ---------- */
  async function setup() {
    renderer = new T.WebGLRenderer({ canvas: $('#boatCanvas'), antialias: true, alpha: true }); renderer.setClearColor(0x000000, 0);
    renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
    renderer.outputEncoding = T.sRGBEncoding;
    scene = new T.Scene();
    scene.fog = new T.Fog(0x0b1520, 60, 1500);                      // unter Wasser enger gestellt (siehe frame)
    camera = new T.PerspectiveCamera(40, 1, 0.02, FAR);
    const moon = new T.Vector3(0.4, 0.7, 0.5).normalize();
    envLights.hemi = new T.HemisphereLight(0x6f86b8, 0x0c1218, 0.5); scene.add(envLights.hemi);
    const key = new T.DirectionalLight(0x9fb4e6, 0.3); key.position.copy(moon).multiplyScalar(6); scene.add(key); envLights.key = key;
    const fill = new T.DirectionalLight(0x4a5d88, 0.16); fill.position.set(-1.5, 1.2, -1.5); scene.add(fill);

    // Himmel (dunkel, folgt der Kamera)
    skyMesh = new T.Mesh(new T.SphereGeometry(3000, 32, 20), new T.ShaderMaterial({
      side: T.BackSide, depthWrite: false, fog: false, transparent: false,
      uniforms: { uSun: { value: new T.Vector3(0, 1, 0) }, uSunI: { value: 0 }, uStars: { value: 1 }, uFade: { value: 0 }, uTop: { value: new T.Color('#02040a') }, uMid: { value: new T.Color('#071120') }, uHor: { value: new T.Color('#0f1d2e') } },
      vertexShader: 'varying vec3 vP; void main(){ vP = position; gl_Position = projectionMatrix * modelViewMatrix * vec4(position,1.0); }', fragmentShader: SKY_FS }));
    skyMesh.renderOrder = -100; scene.add(skyMesh);
    // Wasser: ein grosses Gitter, nahe der Mitte fein, nach aussen grob; folgt der Kamera. Beide Seiten: die Kamera darf hindurch.
    const N = 160, R = 1800, verts = [], ix = [];
    for (let j = 0; j <= N; j++) for (let i = 0; i <= N; i++) { const u = i / N * 2 - 1, v = j / N * 2 - 1; verts.push(Math.sign(u) * u * u * R, 0, Math.sign(v) * v * v * R); }
    for (let j = 0; j < N; j++) for (let i = 0; i < N; i++) { const a = j * (N + 1) + i, b = a + 1, c = a + N + 1, d = c + 1; ix.push(a, c, b, b, c, d); }
    const wg = new T.BufferGeometry(); wg.setAttribute('position', new T.Float32BufferAttribute(verts, 3)); wg.setIndex(ix);
    const lp = Array.from({ length: NLIGHT }, () => new T.Vector3(0, -50, 0)), lc = Array.from({ length: NLIGHT }, () => new T.Vector3());
    waterMat = new T.ShaderMaterial({
      transparent: true, side: T.DoubleSide, vertexShader: WATER_VS, fragmentShader: WATER_FS,
      uniforms: { uSunI: { value: 0.5 }, uSpec: { value: new T.Color('#7388cc') }, uFade: { value: 0 }, uTime: { value: 0 }, uBoat: { value: new T.Vector3() }, uDeep: { value: new T.Color('#020b11') }, uShallow: { value: new T.Color('#08222f') }, uFog: { value: new T.Color('#0b1520') }, uMoon: { value: moon }, uSpeed: { value: 0 }, uLP: { value: lp }, uLC: { value: lc } }
    });
    waterMesh = new T.Mesh(wg, waterMat); waterMesh.frustumCulled = false; scene.add(waterMesh);
    const seabed = new T.Mesh(new T.PlaneGeometry(4000, 4000).rotateX(-Math.PI / 2), new T.MeshBasicMaterial({ color: 0x02080d })); seabed.position.y = -7; scene.add(seabed); scene.userData.seabed = seabed;

    // Modelle
    const load = u => new Promise((res, rej) => new T.GLTFLoader().load(u, res, undefined, rej));
    const [boatGltf, buoyGltf] = await Promise.all([load('assets/boat.glb'), load('assets/buoy.glb').catch(() => null)]);
    model = boatGltf.scene;
    model.traverse(o => { const n = o.userData.name || o.name; if (n) nodes[n] = nodes[n] || o; });
    const box = new T.Box3().setFromObject(model);
    size = box.getSize(new T.Vector3()); const c = box.getCenter(new T.Vector3());
    const ctr = n => nodes[n] ? new T.Box3().setFromObject(nodes[n]).getCenter(new T.Vector3()) : null;

    // Ruder dreht um die senkrechte Achse bei x = 0, z = 0; Rotor um die Laengsachse durch seine Mitte
    if (nodes[PARTS.rudder]) { rudderPivot = new T.Group(); model.add(rudderPivot); rudderPivot.attach(nodes[PARTS.rudder]); }
    const rc = ctr(PARTS.rotor);
    if (nodes[PARTS.rotor] && rc) { rotorPivot = new T.Group(); rotorPivot.position.copy(rc); model.add(rotorPivot); rotorPivot.attach(nodes[PARTS.rotor]); }
    // Lampen: leuchtende Koerper, Schein und echte Punktlichter
    glowTex = (() => { const cv = document.createElement('canvas'); cv.width = cv.height = 64; const g = cv.getContext('2d'), r = g.createRadialGradient(32, 32, 0, 32, 32, 32);
      r.addColorStop(0, 'rgba(255,255,255,.85)'); r.addColorStop(.25, 'rgba(255,255,255,.4)'); r.addColorStop(1, 'rgba(255,255,255,0)'); g.fillStyle = r; g.fillRect(0, 0, 64, 64); return new T.CanvasTexture(cv); })();
    Object.entries(LAMP).forEach(([k, L]) => {
      const n = nodes[L.part]; if (!n) return;
      const meshes = []; n.traverse(o => { if (o.isMesh) { o.material = o.material.clone(); meshes.push(o); } });
      const pos = ctr(L.part);
      const sp = new T.Sprite(new T.SpriteMaterial({ map: glowTex, color: L.col, transparent: true, opacity: L.gop, depthWrite: false, blending: T.AdditiveBlending }));
      sp.position.copy(pos); sp.scale.setScalar(L.glow); sp.visible = false; model.add(sp);
      const pl = new T.PointLight(L.col, 0, 3.2, 2); pl.position.copy(pos); model.add(pl);
      leds[k] = { meshes }; boatLights.push({ k, pl, sp, col: new T.Color(L.col), L });
    });
    leakMarker = new T.Mesh(new T.SphereGeometry(0.008, 12, 12), new T.MeshBasicMaterial({ color: 0x35e08a })); leakMarker.position.set(...LEAK_POS); model.add(leakMarker);
    // «Innen sichtbar»: Rumpf und Deck einzeln, damit sie durchsichtig werden koennen. Die Akku-Deckplatte ist immer halb durchsichtig.
    Object.keys(nodes).filter(n => XRAY.test(n)).forEach(n => nodes[n].traverse(o => {
      if (!o.isMesh || o.userData.xr) return; o.userData.xr = 1; o.material = o.material.clone();
      if (n === PARTS.plate) { o.material.transparent = true; o.material.opacity = 0.35; o.material.depthWrite = false; }
      xrayMats.push({ m: o.material, t: o.material.transparent, o: o.material.opacity, d: o.material.depthWrite });
    }));

    // CAD-Farbfehler im Rumpf: schwarze Bordwand blau einfaerben, schwarze Flaechen ohne Dicke auf Deckteilen nach hinten schieben
    model.updateMatrixWorld(true); const bv = new T.Vector3();
    model.traverse(o => {
      if (!o.isMesh || !o.material || !o.material.color || o.material.color.getHex() !== 0) return;
      const bb = new T.Box3().setFromObject(o), sz = bb.getSize(bv);
      if (sz.y < 0.006 && sz.x * sz.z > 0.0004) {                        // schwarze Flaechen ohne Dicke, die auf Deckteilen liegen (flimmerten als schwarze Flecken): nach hinten schieben
        o.material = o.material.clone(); o.material.polygonOffset = true; o.material.polygonOffsetFactor = 6; o.material.polygonOffsetUnits = 6; return;
      }
      if (sz.x > 0.24 && sz.y > 0.03 && sz.y < 0.12 && sz.z > 0.1) { o.material = o.material.clone(); o.material.color.setHex(0x03103a); }      // Teil MFOS_1.1_d: die eine Bordwand ist im CAD schwarz statt blau (die andere Seite ist blau): gleich einfaerben
    });
    // Boot in der Welt: Wurzel (Ort und Kurs) → Schaukeln → Modell (Mitte im Ursprung, Wasserlinie bei y = 0)
    boatRoot = new T.Group(); boatPivot = new T.Group(); model.position.set(-c.x, -WATERLINE, -c.z); boatPivot.add(model); boatRoot.add(boatPivot); scene.add(boatRoot);
    // Boots-Marke fuer die Ferne (Pfeil, waechst mit der Entfernung)
    // Kontaktschatten unter dem Boot (haelt es optisch auf der Karte)
    const sc = document.createElement('canvas'); sc.width = sc.height = 128; const sg = sc.getContext('2d'), grad = sg.createRadialGradient(64, 64, 6, 64, 64, 62);
    grad.addColorStop(0, 'rgba(0,0,0,0.75)'); grad.addColorStop(0.55, 'rgba(0,0,0,0.35)'); grad.addColorStop(1, 'rgba(0,0,0,0)'); sg.fillStyle = grad; sg.fillRect(0, 0, 128, 128);
    boatShadow = new T.Mesh(new T.PlaneGeometry(0.95, 1.9).rotateX(-Math.PI / 2), new T.MeshBasicMaterial({ map: new T.CanvasTexture(sc), transparent: true, depthWrite: false, fog: false }));
    boatShadow.renderOrder = 3; boatShadow.frustumCulled = false; scene.add(boatShadow);
    boatMarker = new T.Mesh(new T.ShapeGeometry(new T.Shape([new T.Vector2(0, 1), new T.Vector2(0.55, -0.7), new T.Vector2(0, -0.35), new T.Vector2(-0.55, -0.7)])).rotateX(Math.PI / 2),   // Spitze zeigt nach +Z = Bug
      new T.MeshBasicMaterial({ color: 0xffffff, transparent: true, opacity: 0.9, depthWrite: false, side: T.DoubleSide })); boatMarker.renderOrder = 6; boatMarker.visible = false; scene.add(boatMarker);

    // Kompassring um das Boot, 5 cm ueber dem Wasser: Norden fest (Rose), Pfeil = Kurs des Bootes, oranger Pfeil = Richtung zur naechsten Boje
    cmpGroup = new T.Group(); scene.add(cmpGroup);
    const plane = tex => { const m = new T.Mesh(new T.PlaneGeometry(1.92, 1.92).rotateX(Math.PI / 2), new T.MeshBasicMaterial({ map: tex, transparent: true, depthWrite: false, side: T.DoubleSide })); m.renderOrder = 6; return m; };
    cmpRose = plane(compassTexture()); cmpHdg = plane(pointerTexture('#ffffff')); cmpTgt = plane(pointerTexture('#ffb74d', true));
    cmpGroup.add(cmpRose); cmpGroup.add(cmpHdg); cmpGroup.add(cmpTgt);

    // Boje mit rot blinkendem Licht oben
    if (buoyGltf) {
      const b = buoyGltf.scene, bb = new T.Box3().setFromObject(b), bs = bb.getSize(new T.Vector3()), bc = bb.getCenter(new T.Vector3());
      const k = BUOY_H / bs.y; b.position.set(-bc.x, -bb.min.y, -bc.z); const g = new T.Group(); g.add(b); g.scale.setScalar(k); buoyTpl = g;
    } else {
      const g = new T.Group(); const body = new T.Mesh(new T.CylinderGeometry(0.22, 0.3, 0.9, 16), new T.MeshStandardMaterial({ color: 0xff8a2b })); body.position.y = 0.45; g.add(body); buoyTpl = g;
    }
    for (let i = 0; i < NFULL; i++) { const pl = new T.PointLight(0xff2a2a, 0, 4, 2); pl.position.set(0, -50, 0); scene.add(pl); buoyLights.push(pl); }
    // Baender: Spur des Bootes, Pfad (aktive Strecke hell, Rest gedaempft), Ankunftsradius
    ribs.legC = new Ribbon(400, 0x000000, 0); ribs.restC = new Ribbon(1200, 0x000000, 0);                          // dunkle Konturen, nur in der Karte sichtbar
    ribs.leg = new Ribbon(400, 0xffb74d, 0.9); ribs.rest = new Ribbon(1200, 0xffb74d, 0.4); ribs.arrive = new Ribbon(80, 0xffb74d, 0.9); ribs.fence = new Ribbon(110, 0xff5c6c, 0.9);
    fenceCurtain = new T.Mesh(new T.BufferGeometry(), new T.MeshBasicMaterial({ color: 0xff5c6c, transparent: true, opacity: 0.1, side: T.DoubleSide, depthWrite: false })); fenceCurtain.renderOrder = 4; fenceCurtain.frustumCulled = false; fenceCurtain.visible = false; scene.add(fenceCurtain);
    trail = new Trail(130);

    envTick(true);
    buildCards();
    view('chase');
    new ResizeObserver(resize).observe($('#boat3d')); resize(); view(curView);
  }
  /* Kompass-Texturen (Zeichnung von oben, Norden oben; Welt-X zeigt nach Westen, darum wird gespiegelt) */
  function compassTexture() {
    const S = 1024, cv = document.createElement('canvas'); cv.width = cv.height = S; const g = cv.getContext('2d');
    g.translate(S / 2, S / 2); g.scale(-1, 1);
    g.lineCap = 'round'; g.shadowColor = 'rgba(80,200,255,.9)'; g.shadowBlur = 10;
    g.strokeStyle = 'rgba(190,230,255,.9)'; g.lineWidth = 5; g.beginPath(); g.arc(0, 0, 470, 0, Math.PI * 2); g.stroke();
    g.lineWidth = 2; g.beginPath(); g.arc(0, 0, 400, 0, Math.PI * 2); g.stroke();
    for (let a = 0; a < 360; a += 5) {
      const big = a % 30 === 0, mid = a % 10 === 0, r0 = 470, r1 = big ? 410 : mid ? 435 : 450;
      g.lineWidth = big ? 6 : 3; g.beginPath(); g.moveTo(Math.sin(a * DEG) * r0, -Math.cos(a * DEG) * r0); g.lineTo(Math.sin(a * DEG) * r1, -Math.cos(a * DEG) * r1); g.stroke();
    }
    g.shadowBlur = 6; g.textAlign = 'center'; g.textBaseline = 'middle';
    const lab = [['N', 0, '#ff5c6c', 74], ['O', 90, '#e6f4ff', 64], ['S', 180, '#e6f4ff', 64], ['W', 270, '#e6f4ff', 64], ['NO', 45, '#9fc4dc', 40], ['SO', 135, '#9fc4dc', 40], ['SW', 225, '#9fc4dc', 40], ['NW', 315, '#9fc4dc', 40]];
    lab.forEach(([t, a, col, sz]) => { g.save(); g.rotate(a * DEG); g.translate(0, -352); g.fillStyle = col; g.font = `700 ${sz}px sans-serif`; g.fillText(t, 0, 0); g.restore(); });
    g.font = '600 30px sans-serif'; g.fillStyle = 'rgba(190,230,255,.75)';
    for (let a = 30; a < 360; a += 30) { if (a % 90 === 0) continue; g.save(); g.rotate(a * DEG); g.translate(0, -352); g.fillText(String(a), 0, 0); g.restore(); }
    const t = new T.CanvasTexture(cv); t.anisotropy = 8; return t;
  }
  function pointerTexture(color, outline) {
    const S = 512, cv = document.createElement('canvas'); cv.width = cv.height = S; const g = cv.getContext('2d');
    g.translate(S / 2, S / 2); g.shadowColor = color; g.shadowBlur = 14; g.fillStyle = color;
    g.beginPath(); g.moveTo(0, -250); g.lineTo(26, -205); g.lineTo(-26, -205); g.closePath(); if (outline) { g.globalAlpha = 0.95; } g.fill();
    return new T.CanvasTexture(cv);
  }
  /* Spur des Bootes (Heckwelle): helles Band, das hinter dem Boot verblasst und jeder Kurve folgt */
  class Trail {
    constructor(n) {
      this.n = n; this.pts = [];
      const mk = () => { const geo = new T.BufferGeometry(); geo.setAttribute('position', new T.BufferAttribute(new Float32Array(n * 6), 3)); geo.setAttribute('color', new T.BufferAttribute(new Float32Array(n * 8), 4));
        const idx = []; for (let i = 0; i < n - 1; i++) { const a = 2 * i; idx.push(a, a + 1, a + 2, a + 1, a + 3, a + 2); } geo.setIndex(idx);
        const m = new T.Mesh(geo, new T.MeshBasicMaterial({ vertexColors: true, transparent: true, side: T.DoubleSide, depthWrite: false })); m.renderOrder = 4; m.frustumCulled = false; scene.add(m); return m; };
      this.core = mk(); this.armL = mk(); this.armR = mk();
    }
    add(sx, sz, bx, bz, sp) { this.pts.unshift({ sx, sz, bx, bz, t: performance.now() / 1000, sp }); if (this.pts.length > this.n) this.pts.pop(); }
    /* Heckwelle (Kern, breiter werdend) und die zwei Arme der Bugwelle: alle aus der gefahrenen Bahn, darum folgen sie jeder Kurve.
       Die Arme starten am Bug und laufen mit dem Alter seitlich auseinander. */
    fill(mesh, now, pick, halfW, offs, alphaF) {
      const P = this.pts, n = P.length, pos = mesh.geometry.attributes.position.array, col = mesh.geometry.attributes.color.array;
      for (let i = 0; i < n; i++) {
        const a = P[Math.max(0, i - 1)], b = P[Math.min(n - 1, i + 1)]; let dx = pick(a)[0] - pick(b)[0], dz = pick(a)[1] - pick(b)[1]; const l = Math.hypot(dx, dz) || 1; dx /= l; dz /= l;
        const age = (now - P[i].t), ageN = Math.min(1, age / 12), w = halfW(ageN), o = offs(age), alpha = alphaF(ageN) * Math.min(1, P[i].sp / 1.2) * Math.min(1, i / 3);
        const q = pick(P[i]), cx = q[0] - dz * o, cz = q[1] + dx * o;           // seitlich verschobener Mittelpunkt (links = +)
        pos.set([cx - dz * w, 0.03, cz + dx * w, cx + dz * w, 0.03, cz - dx * w], i * 6); col.set([0.8, 0.88, 0.95, alpha, 0.8, 0.88, 0.95, alpha], i * 8);
      }
      mesh.geometry.attributes.position.needsUpdate = true; mesh.geometry.attributes.color.needsUpdate = true; mesh.geometry.setDrawRange(0, Math.max(0, n - 1) * 6);
    }
    update(now) {
      const st = p => [p.sx, p.sz], bw = p => [p.bx, p.bz];
      this.fill(this.core, now, st, g => 0.07 + 0.32 * g, () => 0, g => (1 - g) * 0.45);
      this.fill(this.armL, now, bw, g => 0.035 + 0.05 * g, age => 0.1 + 0.075 * age, g => (1 - g) * 0.5);
      this.fill(this.armR, now, bw, g => 0.035 + 0.05 * g, age => -(0.1 + 0.075 * age), g => (1 - g) * 0.5);
    }
  }

  /* ---------- Ansichten ---------- */
  // frame: 'boat' = Kamera dreht mit dem Boot, 'north' = Norden oben (folgt dem Boot), 'world' = fest (Uebersicht)
  const VIEWS = {
    chase: { frame: 'boat', t: [0, 0.05, 1.7], p: [-1.2, 1.2, -2.7] },
    boat:  { frame: 'boat', t: [0, 0.12, 0], p: [-0.95, 0.7, -1.5] },
    side:  { frame: 'boat', t: [0, 0.12, 0], p: [2.3, 0.3, 0] },
    under: { frame: 'boat', t: [0, -0.02, 0.1], p: [1.3, -0.7, -1.5] },
    top:   { frame: 'north' },
    overview: { frame: 'world' }
  };
  function view(kind) {
    curView = kind;
    if (!controls) {
      controls = new T.OrbitControls(camera, renderer.domElement);
      controls.enableDamping = true; controls.dampingFactor = 0.08; controls.zoomSpeed = 3.2; controls.rotateSpeed = 0.9; controls.maxPolarAngle = Math.PI * 0.985; controls.minDistance = 0.4; controls.maxDistance = 150000; controls.screenSpacePanning = true;
      controls.addEventListener('start', () => { userMoved = true; });
    }
    placeCamera();
  }
  function nextTarget() { const wps = M.resolveWps(s.mission.wps, s.home); return s.mode === 'RTH' ? s.home : wps[s.mission.active]; }
  function placeCamera() {
    const v = VIEWS[curView], cy = Math.cos(boatW.yaw), sy = Math.sin(boatW.yaw), asp = camera.aspect, wide = asp < 1.2 ? 1 + (1.2 - asp) * 0.7 : 1;
    const rot = (x, y, z) => new T.Vector3(boatW.x + x * cy + z * sy, y, boatW.z - x * sy + z * cy);
    let tg, pos;
    if (v.frame === 'boat') {
      tg = rot(...v.t); const pp = rot(...v.p); pos = tg.clone().add(pp.sub(tg).multiplyScalar(wide));
    } else if (v.frame === 'north') {                  // Norden oben, Hoehe so, dass Boot und naechste Boje ins Bild passen
      const nt = nextTarget(), d = nt ? Math.hypot(toWorld(nt).x - boatW.x, toWorld(nt).z - boatW.z) : 20, H = Math.min(900, Math.max(25, d * 1.5));
      tg = new T.Vector3(boatW.x, 0, boatW.z); pos = new T.Vector3(boatW.x, H, boatW.z - 0.001);
    } else {                                           // Uebersicht: alle Bojen
      let R = 60; M.resolveWps(s.mission.wps, s.home).forEach(w => { const q = toWorld(w); R = Math.max(R, Math.hypot(q.x, q.z)); });
      R *= 1.12; tg = new T.Vector3(0, 0, 0); pos = new T.Vector3(0, R / Math.tan(camera.fov * DEG / 2 * Math.min(1, asp)) * 1.0, -0.001);
    }
    camera.position.copy(pos); controls.target.copy(tg); controls.update();
  }

  /* ---------- Werte-Karten links und rechts (feste Reihenfolge, nichts verschiebt sich) ---------- */
  function buildCards() {
    const host = $('#boatLabels'); host.innerHTML = ''; cards.length = 0;
    M.detail.CARDS.forEach(c => { const el = M.detail.build(c); host.appendChild(el); cards.push({ c, el, side: 0, top: 0 }); });
  }
  const L = { w: 0, h: 0, cw: 140, ch: 56, margin: 8, visible: [], compact: false };
  function layout() {                                  // Kartengroesse, wie viele Karten Platz haben, feste Plaetze
    L.w = $('#boat3d').clientWidth; L.h = $('#boat3d').clientHeight; if (!cards.length) return;
    L.compact = L.w < 420 || L.h < 380;                // Handy: ohne Anzeigen, nur Zahlen
    const touch = !!(window.matchMedia && matchMedia('(pointer: coarse)').matches);
    L.tablet = !L.compact && (L.w < 700 || (touch && L.w < 1000));                // Tablet: kleinere Karten
    L.cw = Math.round(L.compact ? Math.min(132, Math.max(100, L.w * 0.31)) : L.tablet ? Math.min(150, Math.max(126, L.w * 0.25)) : Math.min(215, Math.max(100, L.w * 0.27)));
    const minH = L.compact ? 44 : L.tablet ? 46 : 58, gap = 6, perCol = Math.max(2, Math.floor((L.h - 16 + gap) / (minH + gap)));
    const maxCards = Math.min(cards.length, perCol * 2, L.w < 420 ? 6 : 99);
    L.visible = cards.slice().sort((a, b) => a.c.prio - b.c.prio).slice(0, maxCards);
    const per = Math.ceil(L.visible.length / 2);
    L.ch = Math.min(L.compact ? 64 : L.tablet ? 58 : 84, Math.floor((L.h - 16 - (per - 1) * gap) / per));
    const host = $('#boat3d'); host.style.setProperty('--cw', L.cw + 'px'); host.style.setProperty('--ch', L.ch + 'px');
    host.classList.toggle('compact', L.compact); host.classList.toggle('tablet', L.tablet);
    // feste Verteilung nach Vorrang: abwechselnd links und rechts, je Spalte in der Reihenfolge des Vorrangs
    const left = [], right = []; L.visible.forEach((k, i) => (i % 2 === 0 ? left : right).push(k));
    const place = (arr, side) => { const tot = arr.length * L.ch + (arr.length - 1) * gap, y0 = Math.max(8, (L.h - tot) / 2); arr.forEach((k, i) => { k.side = side; k.top = y0 + i * (L.ch + gap); k.el.style.top = k.top + 'px'; k.el.classList.toggle('sideL', side < 0); k.el.classList.toggle('sideR', side > 0); }); };
    place(left, -1); place(right, 1);
    cards.forEach(k => { k.el.style.display = showLabels && L.visible.includes(k) ? '' : 'none'; });
    L.visible.forEach(k => M.detail.paint(k.el, k.c));
  }

  /* ---------- Bojen, Pfad, Ankunftsradius ---------- */
  function simpleMarker() { const g = new T.Group(); const m = new T.Mesh(new T.CylinderGeometry(0.1, 0.28, 1.0, 10), new T.MeshStandardMaterial({ color: 0xb0701f })); m.position.y = 0.5; g.add(m); const top = new T.Mesh(new T.SphereGeometry(0.1, 8, 6), new T.MeshBasicMaterial({ color: 0xff4040 })); top.position.y = 1.05; g.add(top); return g; }
  function ensureBuoy(i) {
    if (buoys[i]) return buoys[i];
    const g = buoyTpl.clone(true), ring = new T.Mesh(new T.TorusGeometry(0.5, 0.03, 8, 40), new T.MeshBasicMaterial({ color: 0xffb74d, transparent: true, opacity: 0.9 }));
    ring.rotation.x = Math.PI / 2; ring.position.y = 0.12;
    const lampMat = new T.MeshBasicMaterial({ color: 0x551111 }), lamp = new T.Mesh(new T.SphereGeometry(0.05, 12, 10), lampMat); lamp.position.y = BUOY_H + 0.02;
    const glow = new T.Sprite(new T.SpriteMaterial({ map: glowTex, color: 0xff2a2a, transparent: true, opacity: 0.7, depthWrite: false, blending: T.AdditiveBlending })); glow.position.y = BUOY_H + 0.02; glow.scale.setScalar(0.5); glow.visible = false;
    const holder = new T.Group(); holder.add(g); holder.add(ring); holder.add(lamp); holder.add(glow); scene.add(holder);
    const el = document.createElement('div'); el.className = 'b-wpl'; $('#boatWp').appendChild(el);
    return (buoys[i] = { model: g, holder, ring, lamp, lampMat, glow, el, idx: i, w: { x: 0, z: 0 }, name: '', dist: 0 });
  }
  function ensureMarker(i) {
    if (markers[i]) return markers[i];
    const holder = new T.Group(); holder.add(buoyTpl ? buoyTpl.clone(true) : simpleMarker()); const ring = new T.Mesh(new T.TorusGeometry(0.5, 0.03, 8, 40), new T.MeshBasicMaterial({ color: 0x8aa6b8, transparent: true, opacity: 0.9 })); ring.rotation.x = Math.PI / 2; ring.position.y = 0.12; holder.add(ring); scene.add(holder); return (markers[i] = { holder });
  }
  let plan = { list: [], leg: null };                  // alle Wegpunkte mit Zustand
  function syncPlan() {
    const wps = M.resolveWps(s.mission.wps, s.home), act = s.mission.active;
    const prevIdx = act > 0 ? act - 1 : (s.params.loop && wps.length > 1 ? wps.length - 1 : -1);
    plan.list = wps.map((p, i) => ({ p, w: toWorld(p), name: `WP ${i + 1}`, i, next: s.mode !== 'RTH' && i === act, prev: i === prevIdx && i !== act, home: false }));
    if (s.mode === 'RTH') plan.list = [{ p: s.home, w: { x: 0, z: 0 }, name: 'Home', i: -1, next: true, prev: false, home: true }].concat(plan.list.map(t => ({ ...t, next: false })));
    // Bojen mit vollem Modell: zuletzt erreichte + naechste 4 (RTH: Home + naechste); alle anderen einfache Marken
    const near = plan.list.filter(t => t.prev || t.next || (t.i > act && t.i <= act + 3 && s.mode !== 'RTH'));
    near.sort((a, b) => (a.prev ? -1 : a.next ? 0 : a.i + 1) - (b.prev ? -1 : b.next ? 0 : b.i + 1));
    plan.full = near.slice(0, NFULL); plan.rest = plan.list.filter(t => !plan.full.includes(t));
  }
  function updatePlanObjects(now) {
    const cam = camera.position;
    plan.full.forEach((t, k) => {
      const b = ensureBuoy(k); b.t = t; b.holder.visible = true;
      b.w.x = t.w.x; b.w.z = t.w.z; b.name = t.name; b.dist = M.geo.dist(s.pos, t.p);
      const bw = waveAt(t.w.x, t.w.z, now);
      b.holder.position.set(t.w.x, Math.max(groundH(t.w.x, t.w.z), waterY + bw.h * 0.9) + 0.06 + Math.min(0.6, Math.hypot(cam.x - t.w.x, cam.y, cam.z - t.w.z) * 0.0007), t.w.z); b.holder.rotation.z = Math.atan(bw.gx) * 1.2; b.holder.rotation.x = -Math.atan(bw.gz) * 1.2;
      b.holder.scale.setScalar(1); b.ring.scale.setScalar(1);                                  // Bojen sind immer gleich gross
      const showM = mapAmt < 0.25; b.model.visible = showM; b.lamp.visible = showM; b.ring.visible = showM;      // in der Kartenansicht keine Boje, nur der Ring
      b.ring.material.color.setHex(t.home ? 0x35e08a : t.next ? 0xffb74d : 0x8aa6b8);
    });
    for (let k = plan.full.length; k < buoys.length; k++) { buoys[k].holder.visible = false; buoys[k].el.style.display = 'none'; }
    plan.rest.forEach((t, k) => {                      // einfache Marken fuer alle weiteren Wegpunkte
      const m = ensureMarker(k);
      m.holder.visible = mapAmt < 0.25; m.holder.position.set(t.w.x, groundH(t.w.x, t.w.z) + 0.04, t.w.z); m.holder.scale.setScalar(1);
    });
    for (let k = plan.rest.length; k < markers.length; k++) markers[k].holder.visible = false;
    // Pfad: aktive Strecke (zuletzt erreichte → naechste Boje) hell, die uebrigen Strecken gedaempft
    const V = t => new T.Vector3(t.w.x, 0, t.w.z), nx = plan.list.find(t => t.next), pv = plan.list.find(t => t.prev);
    const detourPts = s.mode === 'AUTO' && s.legRoute && s.legRoute.pts && s.legRoute.idx0 === s.mission.active ? [new T.Vector3(boatW.x, 0, boatW.z)].concat(s.legRoute.pts.slice(s.legRoute.idx).map(p => { const q = toWorld(p); return new T.Vector3(q.x, 0, q.z); })) : null;
    const legPts = detourPts ? detourPts : s.mode === 'RTH' && s.rthRoute && s.rthIdx < s.rthRoute.length ? [new T.Vector3(boatW.x, 0, boatW.z)].concat(s.rthRoute.slice(s.rthIdx).map(p => { const q = toWorld(p); return new T.Vector3(q.x, 0, q.z); })) : nx ? (pv ? [V(pv), V(nx)] : [new T.Vector3(boatW.x, 0, boatW.z), V(nx)]) : [];
    const mk = 1 + 1.5 * mapAmt, legS = subdivide(legPts, 20);                                    // in der Karte: dicker, kraeftiger, mit Kontur
    ribs.leg.update(legS, cam, 0.06, 0.0045 - 0.0017 * mapAmt); ribs.leg.mesh.material.opacity = 1;
    ribs.legC.update(legS, cam, 0.1, 0.0075); ribs.legC.mesh.material.opacity = 0;
    const all = plan.list.filter(t => !t.home).map(V); if (s.params.loop && all.length > 1) all.push(all[0].clone());
    const restS = subdivide(all, 20);
    if (mapAmt > 0.5) { const d = dashed(restS, 14 + 0.02 * cam.y, 9 + 0.014 * cam.y); ribs.rest.update(d.pts, cam, 0.5, 0.0016, d.wm); ribs.rest.mesh.material.opacity = 0.95; }
    else { ribs.rest.update(restS, cam, 0.04 * mk, 0.003 * mk); ribs.rest.mesh.material.opacity = 0.5 + 0.4 * mapAmt; }
    ribs.restC.update(restS, cam, 0.04 * mk * 1.7, 0.003 * mk * 1.7); ribs.restC.mesh.material.opacity = 0;
    updateMapStyle(cam);
    // Fahrgebiet: rote Linie und niedrige Wand
    if (s.fence) {
      const poly = s.fence.poly.map(p => { const q = toWorld(p); return new T.Vector3(q.x, 0.1, q.z); }); poly.push(poly[0].clone());
      ribs.fence.update(poly, cam, 0.25, 0.003 - 0.0012 * mapAmt); ribs.fence.mesh.visible = true;
      const zs = s.fence.zones || [];                                                  // Sperrflaechen: orange Linien
      zs.forEach((z, k) => { if (!zoneRibs[k]) zoneRibs[k] = new Ribbon(30, 0xff9f43, 0.9); const zp = z.map(p => { const q = toWorld(p); return new T.Vector3(q.x, 0.1, q.z); }); zp.push(zp[0].clone()); zoneRibs[k].update(zp, cam, 0.25, 0.003 - 0.0012 * mapAmt); zoneRibs[k].mesh.visible = true; });
      for (let k = zs.length; k < zoneRibs.length; k++) zoneRibs[k].mesh.visible = false;
      if (fenceCurtain.userData.sync !== s.fence.sync) {
        const nP = poly.length, arr = new Float32Array(nP * 6), ia = [];
        poly.forEach((q, i) => { arr.set([q.x, 0, q.z, q.x, 8, q.z], i * 6); if (i < nP - 1) { const a = 2 * i; ia.push(a, a + 1, a + 2, a + 1, a + 3, a + 2); } });
        fenceCurtain.geometry.dispose(); fenceCurtain.geometry = new T.BufferGeometry(); fenceCurtain.geometry.setAttribute('position', new T.BufferAttribute(arr, 3)); fenceCurtain.geometry.setIndex(ia); fenceCurtain.userData.sync = s.fence.sync;
      }
      fenceCurtain.visible = mapAmt < 0.5; fenceCurtain.scale.y = Math.min(400, Math.max(1, cam.y / 40));
    } else { ribs.fence.mesh.visible = false; fenceCurtain.visible = false; zoneRibs.forEach(r => { r.mesh.visible = false; }); }
    // Ankunftsradius um die naechste Boje (echter Radius)
    if (nx) { const R = s.params.arriveRadius, ring = []; for (let a = 0; a <= 360; a += 6) { const q = toWorld(M.geo.move(nx.p, a, R)); ring.push(new T.Vector3(q.x, 0, q.z)); } ribs.arrive.update(ring, cam, 0.05, 0.003); ribs.arrive.mesh.visible = mapAmt < 0.5; } else ribs.arrive.mesh.visible = false;
  }

  /* ---------- Kartenansicht: wie der Missionsplaner (nummerierte Pins, gestrichelte Linie, Ankunftskreise) ---------- */
  const mapRings = [], mapDiscs = [], pins = [];
  function dashed(pts, dash, gap) {                    // Punktliste -> Striche (je Strich vier Punkte, Luecken mit Breite 0)
    const out = [], wm = [];
    for (let i = 0; i < pts.length - 1; i++) {
      const a = pts[i], b = pts[i + 1], len = a.distanceTo(b), n = Math.max(1, Math.floor(len / (dash + gap)));
      for (let k = 0; k < n; k++) {
        const s0 = k * (dash + gap) / len, s1 = Math.min(1, (k * (dash + gap) + dash) / len);
        const p0 = a.clone().lerp(b, s0), p1 = a.clone().lerp(b, s1);
        out.push(p0, p0.clone(), p1.clone(), p1); wm.push(0, 1, 1, 0);
      }
    }
    return { pts: out, wm };
  }
  function updateMapStyle(cam) {
    const on = mapAmt > 0.5, V = t => new T.Vector3(t.w.x, 0, t.w.z), R = s.params.arriveRadius;
    // Ankunftskreise um jeden Wegpunkt (echter Radius, duenn)
    const list = on ? plan.list.filter(t => !t.home) : [];
    list.slice(0, 40).forEach((t, k) => {
      if (!mapRings[k]) mapRings[k] = new Ribbon(70, 0xffb74d, 0.95);
      const ring = []; for (let a = 0; a <= 360; a += 8) { ring.push(new T.Vector3(t.w.x + Math.sin(a * DEG) * R, 0, t.w.z + Math.cos(a * DEG) * R)); }
      mapRings[k].update(ring, cam, 0.5, 0.0016); mapRings[k].mesh.visible = true;
      if (!mapDiscs[k]) { const m = new T.Mesh(new T.CircleGeometry(1, 40), new T.MeshBasicMaterial({ color: 0xffb74d, transparent: true, opacity: 0.16, depthWrite: false, side: T.DoubleSide })); m.rotation.x = -Math.PI / 2; m.renderOrder = 3; scene.add(m); mapDiscs[k] = m; }
      mapDiscs[k].position.set(t.w.x, 0.05, t.w.z); mapDiscs[k].scale.setScalar(R); mapDiscs[k].visible = true;
    });
    for (let k = Math.min(list.length, 40); k < mapRings.length; k++) { mapRings[k].mesh.visible = false; if (mapDiscs[k]) mapDiscs[k].visible = false; }
    // Pins
    const items = on ? plan.list.map(t => ({ w: t.w, n: t.home ? 'H' : t.i + 1, cls: t.home ? 'home' : t.next ? 'active' : (t.i < s.mission.active && !t.next ? 'done' : '') })) : [];
    if (on && s.mode !== 'RTH') items.push({ w: { x: 0, z: 0 }, n: 'H', cls: 'home' });
    items.forEach((it, k) => {
      if (!pins[k]) { pins[k] = document.createElement('div'); pins[k].className = 'wp-pin map3d'; $('#boatWp').appendChild(pins[k]); }
      const v = new T.Vector3(it.w.x, 0.3, it.w.z).project(camera), vis = v.z < 1 && v.x > -1.1 && v.x < 1.1 && v.y > -1.1 && v.y < 1.1;
      pins[k].style.display = vis ? '' : 'none';
      if (vis) { pins[k].style.transform = `translate(${((v.x + 1) / 2 * L.w).toFixed(1)}px, ${((1 - v.y) / 2 * L.h).toFixed(1)}px)`; const cls = 'wp-pin map3d ' + it.cls; if (pins[k].className !== cls) pins[k].className = cls; if (pins[k].textContent !== String(it.n)) pins[k].textContent = it.n; }
    });
    for (let k = items.length; k < pins.length; k++) pins[k].style.display = 'none';
  }

  /* Hoehe der Karte (Gelaende) an einem Weltpunkt: y der feinsten geladenen Kachel, sonst 0,08 (Wasser) */
  function groundH(x, z) {                              // Hoehe der Karte (Gelaende) an einem Weltpunkt: feinste geladene Kachel, sonst 0,08 (Wasser)
    if (!tiles.list || !tiles.list.length) return 0.08;
    const lat = s.home.lat + z / 111320, lon = s.home.lon - x / (111320 * Math.cos(s.home.lat * DEG)), my = mercY(lat);
    for (const tl of tiles.list) {
      const n = Math.pow(2, tl.z), fx = (lon + 180) / 360 * n - tl.x, fy = my * n - tl.y;
      if (fx < 0 || fx >= 1 || fy < 0 || fy >= 1) continue;
      const a = tl.geo.attributes.position.array, gx = fx * GRID, gy = fy * GRID, i = Math.min(GRID - 1, Math.floor(gx)), j = Math.min(GRID - 1, Math.floor(gy)), u = gx - i, v = gy - j, W = GRID + 1;
      const h = k => a[k * 3 + 1];
      return (h(j * W + i) * (1 - u) + h(j * W + i + 1) * u) * (1 - v) + (h((j + 1) * W + i) * (1 - u) + h((j + 1) * W + i + 1) * u) * v;
    }
    return 0.08;
  }

  /* ---------- Lampen und Lichter ---------- */
  function lamps(now) {
    const st = M.lampStates(), map = { r: 0, g: 1, w1: 2, w2: 3 };
    boatLights.forEach(B => {
      const cls = st[map[B.k]] || '', on = cls.startsWith('on'); let lit = on;
      if (on && cls.includes('flash')) { const p = (now % 1300) / 1300; lit = p < 0.14 || (p > 0.28 && p < 0.42); }
      else if (on && cls.includes('blink')) lit = (now % 1000) < 500;
      leds[B.k].meshes.forEach(m => { if (m.material.emissive) { m.material.emissive.setHex(lit ? B.L.col : 0x000000); m.material.emissiveIntensity = lit ? B.L.emi * lampFx : 0; } });
      B.sp.visible = lit && lampFx > 0.12; B.sp.material.opacity = B.L.gop * lampFx; B.pl.intensity = lit ? B.L.light * lampFx : 0; B.lit = lit;
    });
  }
  function updateLights(now) {                          // Punktlichter fuer den Wasser-Shader: 4 am Boot, je 1 pro Boje mit Modell
    const U = waterMat.uniforms, v = new T.Vector3(); let i = 0;
    boatLights.forEach(B => { B.pl.getWorldPosition(v); U.uLP.value[i].copy(v); U.uLC.value[i].set(B.col.r, B.col.g, B.col.b).multiplyScalar(B.lit ? B.L.water * lampFx : 0); i++; });
    while (i < 4) { U.uLC.value[i].set(0, 0, 0); i++; }
    for (let j = 0; j < NFULL; j++) {
      const b = buoys[j], vis = b && b.holder.visible;
      const on = vis && ((now + b.idx * 0.37) % 1.6) < 0.18;                                     // kurzes rotes Blinken alle 1,6 s
      if (vis) { b.lampMat.color.setHex(on ? 0xff3030 : 0x551111); b.glow.visible = on && lampFx > 0.12 && mapAmt < 0.15; b.glow.material.opacity = 0.7 * lampFx; b.glow.scale.setScalar(0.5); const pos = v.set(b.holder.position.x, b.holder.position.y + BUOY_H * b.holder.scale.y, b.holder.position.z); U.uLP.value[4 + j].copy(pos); buoyLights[j].position.copy(pos); }
      U.uLC.value[4 + j].set(1.0, 0.1, 0.08).multiplyScalar(on ? lampFx : 0); buoyLights[j].intensity = on ? 3 * lampFx : 0;
    }
  }

  /* ---------- Tageszeit: Himmel, Wasser, Licht ----------
     e = Sonnenhoehe in Grad. Auto = echter Stand der Sonne am Home-Punkt, «Hell» = Tag, «Dunkel» = Nacht (Einstellung der Darstellung oben rechts). */
  const C = h => new T.Color(h);
  let ENV = null;
  function envNow() {
    const pref = M.themePref ? M.themePref() : 'auto';
    if (pref === 'light') return { e: 40, az: 200 };
    if (pref === 'dark') return { e: -30, az: 0 };
    const p = M.sunPos(new Date(), s.home.lat, s.home.lon); return { e: p.el, az: p.az };
  }
  function applyEnv(E) {
    ENV = ENV || { night: { top: C('#02040a'), mid: C('#071120'), hor: C('#0f1d2e'), deep: C('#020b11'), shal: C('#08222f'), hs: C('#6f86b8'), hg: C('#0c1218'), key: C('#9fb4e6'), spec: C('#7388cc') },
                   day: { top: C('#2e74c0'), mid: C('#7db3e0'), hor: C('#cfe4f4'), deep: C('#0b5578'), shal: C('#2597b8'), hs: C('#dfeeff'), hg: C('#5d7280'), key: C('#fff1dc'), spec: C('#ffe6c0') },
                   warm: { hor: C('#e8895a'), mid: C('#6a4a7a'), key: C('#ff9a58') } };
    const e = E.e, day = smooth(-6, 12, e), warm = Math.max(0, 1 - Math.abs(e - 1.5) / 7) * 0.9, N = ENV.night, D = ENV.day, W = ENV.warm;
    lampK = 1 - 0.9 * day;                              // am Tag blinken die Lampen nur noch schwach
    const mix = (a, b, t) => a.clone().lerp(b, t), U = skyMesh.material.uniforms, WU = waterMat.uniforms;
    U.uTop.value.copy(mix(N.top, D.top, day)); U.uMid.value.copy(mix(N.mid, D.mid, day)).lerp(W.mid, warm * 0.6); U.uHor.value.copy(mix(N.hor, D.hor, day)).lerp(W.hor, warm);
    const sunUp = e > -3, az = E.az * DEG, el = e * DEG;
    const dir = sunUp ? new T.Vector3(-Math.sin(az) * Math.cos(el), Math.sin(el), Math.cos(az) * Math.cos(el)).normalize() : new T.Vector3(0.4, 0.7, 0.5).normalize();
    U.uSun.value.copy(dir); U.uSunI.value = smooth(-5, 4, e); U.uStars.value = 1 - day;
    WU.uDeep.value.copy(mix(N.deep, D.deep, day)); WU.uShallow.value.copy(mix(N.shal, D.shal, day)); WU.uFog.value.copy(U.uHor.value);
    WU.uMoon.value.copy(dir); WU.uSunI.value = 0.5 + 1.0 * smooth(-4, 8, e); WU.uSpec.value.copy(mix(N.spec, D.spec, day));
    const mapEl = $('#liveMap'); if (mapEl) mapEl.style.filter = `brightness(${(0.32 + 0.68 * day).toFixed(2)}) saturate(${(0.7 + 0.3 * day).toFixed(2)})`;   // Karte folgt der Tageszeit
    envLights.hemi.intensity = 0.5 + 0.55 * day; envLights.hemi.color.copy(mix(N.hs, D.hs, day)); envLights.hemi.groundColor.copy(mix(N.hg, D.hg, day));
    envLights.key.intensity = 0.28 + 0.95 * smooth(-4, 10, e); envLights.key.color.copy(mix(N.key, D.key, day)).lerp(W.key, warm * 0.7); envLights.key.position.copy(dir).multiplyScalar(6);
  }
  function envTick(force) {
    const E = envNow(), k = E.e.toFixed(1) + '|' + Math.round(E.az / 2); if (!force && k === envKey) return; envKey = k; applyEnv(E);
  }

  /* ---------- Karte und 3D verschmelzen ----------
     Die Leaflet-Karte liegt unter der 3D-Szene (nur Kacheln, ohne Linien und Marken: die zeichnet die 3D-Szene).
     Je hoeher die Kamera ueber dem Wasser und je steiler der Blick nach unten, desto mehr Karte:
       - mapAmt (0 bis 1) = smoothstep(60 m, 220 m, Hoehe) · (1 − smoothstep(35°, 70°, Neigung von der Senkrechten))
       - Himmel und Wasser werden durchsichtig (uFade), Boot, Bojen, Pfad bleiben darueber
       - beim Herauszoomen kippt die Kamera von selbst nach unten (maxPolarAngle sinkt mit dem Abstand), damit die Karte passt
       - Kartenmitte und Massstab folgen der Kamera; die Karte wird mit der Kamera gedreht (Norden auf dem Bildschirm) */
  /* ---------- Satellitenkarte als Boden der 3D-Szene ----------
     Kacheln (Esri) liegen als Vierecke 30 cm unter dem Wasser. Drei Stufen (fein, mittel, grob) um den Blickpunkt, damit es keine Luecken gibt.
     Je hoeher die Kamera, desto durchsichtiger das Wasser: so geht die 3D-Szene ohne Umschaltung in die Karte ueber. */
  const tiles = { cache: new Map(), loader: null, last: 0, frame: 0, kind: 'sat', uni: null, fail: new Map(), base: null, baseWait: [] };
  try { const k = localStorage.getItem('mfos-mapkind'); if (k === 'light' || k === 'dark') tiles.kind = k; } catch (e) { /* ignore */ }
  const SWT = 'https://wmts.geo.admin.ch/1.0.0/';                                                                                  // swisstopo (frei, CORS erlaubt)
  const TKIND = { sat: ['ch.swisstopo.swissimage', 20], light: ['ch.swisstopo.pixelkarte-farbe', 18], dark: ['ch.swisstopo.pixelkarte-grau', 18] };      // Ebene, hoechste Stufe
  const tileUrl = (z, x, y) => `${SWT}${TKIND[tiles.kind][0]}/default/current/3857/${z}/${x}/${y}.jpeg`;
  function setTileKind(k) { if (!TKIND[k] || k === tiles.kind) return; tiles.kind = k; [...tiles.cache.values()].forEach(disposeTile); tiles.last = 0; try { localStorage.setItem('mfos-mapkind', k); } catch (e) { /* ignore */ } }
  const tileLL = (x, y, z) => { const n = Math.pow(2, z); return { lon: x / n * 360 - 180, lat: Math.atan(Math.sinh(Math.PI * (1 - 2 * y / n))) / DEG }; };
  /* Gelaende: Hoehenkacheln (AWS Terrarium, hoechstens Stufe 15), Meter ueber Meer = R*256 + G + B/256 - 32768.
     Null ist der Seespiegel am Home-Punkt, das Wasser bleibt eben bei y = 0. */
  const dems = new Map(), DEM_Z = 15, GRID = 16;
  const mercY = lat => { const r = lat * DEG; return (1 - Math.log(Math.tan(r) + 1 / Math.cos(r)) / Math.PI) / 2; };
  /* Hoehenkacheln saeubern: Browser mit Schutz vor Canvas-Fingerabdruecken (zum Beispiel Brave) verfaelschen beim Auslesen einzelne Pixelwerte leicht.
     Ein Fehler von 1 im Rotkanal sind aber 256 m Hoehe: das gibt die nadelfoermigen Spitzen in der Karte. Ein Pixel, das mehr als 30 m vom Median seiner
     Nachbarn abweicht, wird durch diesen Median ersetzt (echtes Gelaende aendert sich zwischen zwei Pixeln, etwa 5 m, nie so stark). */
  function cleanDem(h) {
    const out = new Float32Array(h), nb = [];
    for (let j = 0; j < 256; j++) for (let i = 0; i < 256; i++) {
      nb.length = 0;
      for (let dj = -1; dj <= 1; dj++) for (let di = -1; di <= 1; di++) {
        if (!dj && !di) continue;
        const jj = j + dj, ii = i + di;
        if (jj >= 0 && jj < 256 && ii >= 0 && ii < 256) nb.push(h[jj * 256 + ii]);
      }
      nb.sort((a, b) => a - b);
      const m = nb.length % 2 ? nb[(nb.length - 1) >> 1] : (nb[nb.length / 2 - 1] + nb[nb.length / 2]) / 2;
      if (Math.abs(h[j * 256 + i] - m) > 30) out[j * 256 + i] = m;
    }
    return out;
  }
  function getDem(z, x, y, cb) {
    const key = z + '/' + x + '/' + y; let d = dems.get(key);
    if (!d) {
      d = { h: null, cbs: [] }; dems.set(key, d);
      const im = new Image(); im.crossOrigin = 'anonymous';
      im.onload = () => {
        const c = document.createElement('canvas'); c.width = c.height = 256; const g = c.getContext('2d', { willReadFrequently: true }); g.drawImage(im, 0, 0);
        const px = g.getImageData(0, 0, 256, 256).data, h = new Float32Array(65536);
        for (let k = 0; k < 65536; k++) h[k] = px[k * 4] * 256 + px[k * 4 + 1] + px[k * 4 + 2] / 256 - 32768;
        const hc = cleanDem(cleanDem(h));              // zwei Durchgaenge: auch benachbarte Fehlpixel verschwinden
        d.h = hc; d.cbs.splice(0).forEach(f => f(hc));
      };
      im.onerror = () => { dems.delete(key); };
      im.src = `https://s3.amazonaws.com/elevation-tiles-prod/terrarium/${z}/${x}/${y}.png`;
    }
    if (d.h) cb(d.h); else d.cbs.push(cb);
  }
  function demAt(h, z, tx, ty, lat, lon) {                          // Hoehe (m ueber Meer) an einem Punkt, bilinear
    const n = Math.pow(2, z), u = Math.min(254.999, Math.max(0, ((lon + 180) / 360 * n - tx) * 256 - 0.5)), v = Math.min(254.999, Math.max(0, (mercY(lat) * n - ty) * 256 - 0.5));
    const i = Math.floor(u), j = Math.floor(v), fu = u - i, fv = v - j, k = j * 256 + i;
    return (h[k] * (1 - fu) + h[k + 1] * fu) * (1 - fv) + (h[k + 256] * (1 - fu) + h[k + 257] * fu) * fv;
  }
  function withBase(cb) {                                          // Seespiegel = Hoehe am Home-Punkt
    if (tiles.base != null) return cb();
    tiles.baseWait.push(cb); if (tiles.baseWait.length > 1) return;
    const n = Math.pow(2, 12), tx = Math.floor((s.home.lon + 180) / 360 * n), ty = Math.floor(mercY(s.home.lat) * n);
    getDem(12, tx, ty, h => { tiles.base = demAt(h, 12, tx, ty, s.home.lat, s.home.lon); tiles.baseWait.splice(0).forEach(f => f()); });
  }
  function applyHeights(tl) {
    const zd = Math.min(tl.z, DEM_Z), sh = Math.pow(2, tl.z - zd), tx = Math.floor(tl.x / sh), ty = Math.floor(tl.y / sh);
    withBase(() => getDem(zd, tx, ty, h => {
      if (tl.dead) return;
      const pos = tl.geo.attributes.position.array;
      for (let j = 0; j <= GRID; j++) for (let i = 0; i <= GRID; i++) {
        const ll = tileLL(tl.x + i / GRID, tl.y + j / GRID, tl.z), k = (j * (GRID + 1) + i) * 3 + 1;
        pos[k] = 0.08 + Math.max(0, demAt(h, zd, tx, ty, ll.lat, ll.lon) - tiles.base - 0.4);       // 0,4 m Toleranz: der See bleibt flach
      }
      // Spitzen entfernen (einzelne Ausreisser in den Hoehendaten): Ein Punkt, der mehr als 4 m ueber oder unter dem Median seiner Nachbarn liegt
      // (3 x 3, am Kachelrand weniger), wird durch den Median ersetzt. Zwei Durchgaenge, damit auch kleine Gruppen verschwinden.
      const W = GRID + 1, buf = new Float32Array(W * W), nb = [];
      for (let pass = 0; pass < 2; pass++) {
        for (let k2 = 0; k2 < W * W; k2++) buf[k2] = pos[k2 * 3 + 1];
        for (let j = 0; j < W; j++) for (let i = 0; i < W; i++) {
          nb.length = 0;
          for (let dj = -1; dj <= 1; dj++) for (let di = -1; di <= 1; di++) {
            if (!dj && !di) continue;
            const jj = j + dj, ii = i + di;
            if (jj >= 0 && jj < W && ii >= 0 && ii < W) nb.push(buf[jj * W + ii]);
          }
          nb.sort((a, b) => a - b);
          const m = nb.length % 2 ? nb[(nb.length - 1) / 2] : (nb[nb.length / 2 - 1] + nb[nb.length / 2]) / 2;
          if (Math.abs(buf[j * W + i] - m) > 4) pos[(j * W + i) * 3 + 1] = m;
        }
      }
      tl.geo.attributes.position.needsUpdate = true;
    }));
  }
  function getTile(z, x, y, now) {
    const key = tiles.kind + '/' + z + '/' + x + '/' + y; let tl = tiles.cache.get(key);
    if (tl) { tl.used = now; return tl; }
    if ((tiles.fail.get(key) || 0) >= 3) return { show: false };      // gibt es nicht (z. B. ausserhalb der Schweiz): nicht immer wieder fragen
    const pos = new Float32Array((GRID + 1) * (GRID + 1) * 3), uv = new Float32Array((GRID + 1) * (GRID + 1) * 2), idx = [];
    for (let j = 0; j <= GRID; j++) for (let i = 0; i <= GRID; i++) {
      const ll = tileLL(x + i / GRID, y + j / GRID, z), w = toWorld(ll), k = j * (GRID + 1) + i;
      pos[k * 3] = w.x; pos[k * 3 + 1] = 0.08; pos[k * 3 + 2] = w.z; uv[k * 2] = i / GRID; uv[k * 2 + 1] = 1 - j / GRID;
      if (i < GRID && j < GRID) { const a = k, b = k + 1, c = k + GRID + 1, d = c + 1; idx.push(a, c, b, b, c, d); }
    }
    const geo = new T.BufferGeometry();
    geo.setAttribute('position', new T.BufferAttribute(pos, 3)); geo.setAttribute('uv', new T.BufferAttribute(uv, 2)); geo.setIndex(idx);
    if (!tiles.uni) tiles.uni = { uBoat: { value: new T.Vector2() }, uAlpha: { value: 1 } };
    const mat = new T.MeshBasicMaterial({ color: 0xffffff, side: T.DoubleSide, depthWrite: false, fog: false }), mesh = new T.Mesh(geo, mat);      // undurchsichtig und VOR dem Boot gezeichnet, ohne Tiefe zu schreiben: Boot, Bojen und Linien liegen immer darueber (keine Silhouette durch grobe Stufen mit anderer Hoehe)
    mat.onBeforeCompile = sh => {                       // Karte liegt wenige cm ueber dem Wasser und blendet rund ums Boot (3 bis 8 m) aus
      Object.assign(sh.uniforms, tiles.uni);
      sh.vertexShader = 'varying vec3 vTW;' + '\n' + sh.vertexShader.replace('#include <begin_vertex>', '#include <begin_vertex>' + '\n' + ' vTW = (modelMatrix * vec4(transformed, 1.0)).xyz;');
      sh.fragmentShader = 'uniform vec2 uBoat; uniform float uAlpha; varying vec3 vTW;' + '\n' + sh.fragmentShader.replace('#include <dithering_fragment>', 'gl_FragColor.a *= uAlpha;' + '\n' + '#include <dithering_fragment>');
    };
    mesh.renderOrder = z - 30; mesh.frustumCulled = false; mesh.visible = false; scene.add(mesh);
    tl = { key, mesh, mat, geo, used: now, ready: false, x, y, z };
    if (!tiles.loader) tiles.loader = new T.TextureLoader().setCrossOrigin('anonymous');
    tiles.loader.load(tileUrl(z, x, y), tex => { tex.anisotropy = 8; mat.map = tex; mat.needsUpdate = true; tl.ready = true; if (tl.dead) disposeTile(tl); else { mesh.visible = tl.show !== false; applyHeights(tl); } },
      undefined, () => { tiles.fail.set(key, (tiles.fail.get(key) || 0) + 1); setTimeout(() => { if (!tl.dead) disposeTile(tl); }, 2500); });      // nochmal versuchen, aber hoechstens 3-mal
    tiles.cache.set(key, tl); return tl;
  }
  // Home wurde verschoben (Echtbetrieb: erste GPS-Position): Hoehen-Nullpunkt und alle Kacheln neu, sonst steht das Boot ueber der alten Hoehe (Szene leer)
  M.on('home', () => { tiles.base = null; tiles.baseWait.length = 0; tiles.list = []; [...tiles.cache.values()].forEach(disposeTile); boatW.init = false; userMoved = false; });
  function disposeTile(tl) { scene.remove(tl.mesh); tl.geo.dispose(); if (tl.mat.map) tl.mat.map.dispose(); tl.mat.dispose(); tl.dead = true; if (tiles.cache.get(tl.key) === tl) tiles.cache.delete(tl.key); }
  function updateTiles(now, under, tilt) {
    const on = !under && camera.position.y > 0.05;
    if (now - tiles.last < 0.2) { tiles.cache.forEach(tl => { if (tl.ready) tl.mesh.visible = on && tl.show !== false; }); return; }
    tiles.last = now;
    const tg = controls.target, dist = camera.position.distanceTo(tg), lat0 = s.home.lat, H = Math.max(100, $('#boat3d').clientHeight);
    const lat = Math.max(-84, Math.min(84, lat0 + tg.z / 111320)), lon = s.home.lon - tg.x / (111320 * Math.cos(lat0 * DEG));
    const mpp = 2 * dist * Math.tan(camera.fov * DEG / 2) / H, zoomD = Math.log2(156543.03 * Math.cos(lat0 * DEG) / mpp) + 0.4 - 0.7 * smooth(30, 75, tilt);
    const zF = Math.max(2, Math.min(TKIND[tiles.kind][1], Math.round(zoomD))), want = [[zF, 3], [Math.max(2, zF - 2), 2], [Math.max(2, zF - 5), 2]].filter((q, i, a) => a.findIndex(r => r[0] === q[0]) === i);
    want.forEach(([z, r]) => {
      const n = Math.pow(2, z), rad = lat * DEG, cx = Math.floor((lon + 180) / 360 * n), cy = Math.floor((1 - Math.log(Math.tan(rad) + 1 / Math.cos(rad)) / Math.PI) / 2 * n);
      for (let dy = -r; dy <= r; dy++) for (let dx = -r; dx <= r; dx++) { const y = cy + dy; if (y < 0 || y >= n) continue; const tl = getTile(z, ((cx + dx) % n + n) % n, y, now); tl.show = true; }
    });
    tiles.list = [...tiles.cache.values()].filter(tl => tl.ready && !tl.dead).sort((a, b) => b.z - a.z);
    const k = tiles.kind === 'dark' ? 1 : 0.22 + 0.78 * (1 - lampK);                                                          // Nachts dunkler
    tiles.cache.forEach(tl => {
      if (now - tl.used > 5) tl.show = false;                                                       // alte Stufe noch kurz stehen lassen, bis die neue geladen ist
      tl.mat.color.setScalar(k); tl.mesh.visible = on && tl.ready && tl.show !== false;
    });
    if (tiles.cache.size > 260) [...tiles.cache.values()].filter(tl => now - tl.used > 15).sort((a, b) => a.used - b.used).slice(0, tiles.cache.size - 200).forEach(disposeTile);
  }
  function syncMap(now, under) {
    const dir = new T.Vector3(); camera.getWorldDirection(dir);
    const h = camera.position.y, tilt = Math.acos(Math.min(1, Math.max(-1, -dir.y))) * 180 / Math.PI;
    mapAmt = under || h < 0 ? 0 : smooth(25, 110, h);
    waterMesh.visible = h < 600;                                                                  // Wasser nur im Loch (1 m) um das Boot sichtbar; hoch oben nicht noetig                                                                  // weit oben deckt die Karte alles; so gibt es kein Wasser-Viereck
    waterMat.uniforms.uFade.value = 0;                                                            // Wasser bleibt immer; die Karte liegt darueber
    skyMesh.material.uniforms.uFade.value = 0; $('#liveMap').style.opacity = 0;
    if (tiles.uni) { tiles.uni.uBoat.value.set(boatW.x, boatW.z); tiles.uni.uAlpha.value = under ? 0 : 1; }
    updateTiles(now, under, tilt);
  }
  function limitTilt() {                                // weit weg: Blick nach unten, nah: frei (bis unter Wasser)
    const d = camera.position.distanceTo(controls.target), base = Math.PI * 0.985 + (Math.PI * 0.495 - Math.PI * 0.985) * smooth(12, 30, d);
    controls.maxPolarAngle = Math.max(0.03, base * (1 - 0.16 * smooth(100, 3000, d)));        // weit weg: nie ganz flach (der Horizont ist dann leer)
  }

  /* ---------- Schleife ---------- */
  function resize() {
    if (!renderer) return;
    const el = $('#boat3d'), w = Math.max(50, el.clientWidth), h = Math.max(50, el.clientHeight);
    renderer.setSize(w, h, false); camera.aspect = w / h; camera.updateProjectionMatrix();
    if (controls && !userMoved) view(curView);
    layout();
  }
  const running = () => ready && mode === 'boat' && M.currentView === 'live' && !document.hidden;
  // Ein Fehler in einem Bild darf die Szene nie dauerhaft anhalten (sonst friert sie ein, weil das naechste Bild erst am Ende von frameInner angefordert wird)
  function frame(ts) { try { frameInner(ts); } catch (e) { console.error(e); raf = requestAnimationFrame(frame); } }
  function start() { if (!raf && running()) { last = 0; raf = requestAnimationFrame(frame); } }
  function frameInner(tms) {
    raf = 0; if (!running()) return;
    const now = tms / 1000, dt = Math.min(0.1, last ? now - last : 0.016); last = now;
    // --- Boot in der Welt: Ort und Kurs weich nachgefuehrt (kein Zappeln in Kurven) ---
    // Die Position kommt nur 1-mal pro Sekunde: dazwischen mit Tempo und Kurs weiterrechnen (Koppelnavigation), sonst ruckelt es im Sekundentakt
    if (s.pos.lat !== sampleLat || s.pos.lon !== sampleLon) { sampleLat = s.pos.lat; sampleLon = s.pos.lon; sampleT = now; }
    const tw = toWorld(s.pos), ex = Math.min(1.2, Math.max(0, now - sampleT)), vdr = s.speed / 3.6, kk = Math.min(1, dt * 3);
    tw.x -= Math.sin(s.heading * DEG) * vdr * ex; tw.z += Math.cos(s.heading * DEG) * vdr * ex;
    if (!boatW.init) { boatW.x = tw.x; boatW.z = tw.z; boatW.yaw = -s.heading * DEG; boatW.init = true; prevB.x = boatW.x; prevB.z = boatW.z; }
    if (Math.hypot(tw.x - boatW.x, tw.z - boatW.z) > 25) { boatW.x = tw.x; boatW.z = tw.z; boatW.yaw = -s.heading * DEG; trail.pts.length = 0; prevB.x = boatW.x; prevB.z = boatW.z; userMoved = false; if (controls) view(curView); }   // Standort wurde gesetzt (oder die erste echte Position kam an): springen, und die Kamera mitnehmen, sonst bleibt sie am alten Ort und die Szene ist leer
    boatW.x += (tw.x - boatW.x) * kk; boatW.z += (tw.z - boatW.z) * kk;
    boatW.yaw += wrap180((-s.heading * DEG) * 180 / Math.PI - boatW.yaw * 180 / Math.PI) * DEG * kk;
    const mps = s.speed / 3.6, w = waveAt(boatW.x, boatW.z, now);
    const gh = groundH(boatW.x, boatW.z); waterY += (gh - waterY) * Math.min(1, dt * 4);      // der Wasserspiegel folgt der Hoehe der Karte unter dem Boot                                // Land: Boot auf dem Gelaende, See: auf dem Wasser
    const dB = Math.hypot(camera.position.x - boatW.x, camera.position.y - waterY, camera.position.z - boatW.z);      // mit der Entfernung etwas hoeher: die Tiefe wird ungenau, sonst deckt die Karte das Boot zu
    boatRoot.position.set(boatW.x, waterY + 0.02 + Math.min(0.6, dB * 0.0007), boatW.z);      // Rumpf steht auf der Karte, nicht darin
    boatShadow.position.set(boatW.x, waterY + 0.012, boatW.z); boatShadow.rotation.y = boatW.yaw; boatShadow.visible = camera.position.y > waterY + 0.02; boatRoot.rotation.y = boatW.yaw;
    waterMat.uniforms.uTime.value = now; waterMat.uniforms.uSpeed.value = Math.min(1, mps / 1.5); waterMat.uniforms.uBoat.value.set(boatW.x, boatW.z, boatW.yaw);
    waterMesh.position.set(camera.position.x, waterY, camera.position.z);      // Wasserspiegel = Hoehe der Karte am Boot skyMesh.position.copy(camera.position); scene.userData.seabed.position.set(camera.position.x, -7, camera.position.z);
    // Boot schwimmt, sehr gedaempft
    const k = Math.min(1, dt * SWAY.damp);
    swayY += (w.h * SWAY.bob - swayY) * k;
    swayRZ += (Math.atan(w.gx) * SWAY.wave + s.roll * DEG * SWAY.state - swayRZ) * k;           // + = Steuerbord unten
    swayRX += (-(Math.atan(w.gz) * SWAY.wave + s.pitch * DEG * SWAY.state) - swayRX) * k;       // + Pitch = Bug hoch
    boatPivot.position.y = swayY; boatPivot.rotation.z = swayRZ; boatPivot.rotation.x = swayRX;
    // Ruder (positiv = Heck nach Steuerbord, Boot dreht rechts) und Antrieb (Drehzahl nur zur Anzeige)
    const target = (s.cmd.rudder - 50) / 50 * RUDDER_TOTAL_DEG / 2;
    rudderAngle += (target - rudderAngle) * Math.min(1, dt * 8);
    if (rudderPivot) rudderPivot.rotation.y = rudderAngle * DEG;
    spin += PROP_DIR * dt * (s.cmd.throttle / 100) * 40; if (rotorPivot) rotorPivot.rotation.z = spin;
    leakMarker.material.color.setHex(s.leak ? 0xff3b4a : 0x35e08a);
    lampFx = lampK * (1 - smooth(0.0, 0.2, mapAmt));      // in der Kartenansicht kein Blinken und kein Leuchten
    lamps(tms);                                        // Millisekunden: Blitz- und Blinkmuster laufen in ms
    // Spur
    if (now - lastTrail > 0.1) { lastTrail = now; const fx = Math.sin(boatW.yaw), fz = Math.cos(boatW.yaw); trail.add(boatW.x - fx * 0.5, boatW.z - fz * 0.5, boatW.x + fx * 0.45, boatW.z + fz * 0.45, mps); }
    trail.update(performance.now() / 1000);
    // Kamera folgt dem Boot
    const dx = boatW.x - prevB.x, dz = boatW.z - prevB.z; prevB.x = boatW.x; prevB.z = boatW.z;
    const vv = VIEWS[curView];
    if (!userMoved && vv.frame !== 'world') placeCamera();
    else if (vv.frame !== 'world') { camera.position.x += dx; camera.position.z += dz; controls.target.x += dx; controls.target.z += dz; }
    // Welt: Bojen, Pfad, Ankunftsradius
    if (now - lastSlow > 0.25) { lastSlow = now; syncPlan(); L.visible.forEach(k2 => M.detail.paint(k2.el, k2.c)); }
    updatePlanObjects(now); updateLights(now);
    // Kompass: Rose fest nach Norden, weisser Pfeil = Kurs, oranger Pfeil = Richtung zur naechsten Boje; waechst mit der Entfernung
    const camD0 = camera.position.distanceTo(new T.Vector3(boatW.x, 0, boatW.z)), cs = Math.min(30, Math.max(1, camD0 / 9));
    cmpGroup.visible = showCmp && camD0 < 150; cmpGroup.position.set(boatW.x, waterY + 0.06, boatW.z); cmpGroup.scale.setScalar(cs);
    cmpHdg.rotation.y = boatW.yaw; cmpTgt.visible = s.targetBrg != null; if (s.targetBrg != null) cmpTgt.rotation.y = -s.targetBrg * DEG;
    // Boots-Marke, wenn die Kamera weit weg ist
    const camD = camera.position.distanceTo(new T.Vector3(boatW.x, 0, boatW.z)); boatMarker.visible = camD > 40;
    boatMarker.position.set(boatW.x, 0.1 + camD * 0.001, boatW.z); boatMarker.rotation.y = boatW.yaw; boatMarker.scale.setScalar(Math.max(1, camD * 0.011));
    // Weite Ansichten: Nahebene und Nebel mit der Entfernung mitwachsen lassen (sonst flimmert die Tiefe und alles Ferne verschwindet)
    const dd = camera.position.distanceTo(new T.Vector3(boatW.x, 0, boatW.z)), nn = Math.min(800, Math.max(0.02, dd * 0.006)), ff = Math.max(FAR, dd * 4);
    if (Math.abs(nn - camera.near) / camera.near > 0.05 || Math.abs(ff - camera.far) / camera.far > 0.2) { camera.near = nn; camera.far = ff; camera.updateProjectionMatrix(); }
    if (Math.floor(now * 2) !== Math.floor((now - dt) * 2)) envTick(false);                 // Tageszeit nachfuehren (2-mal pro Sekunde geprueft)
    // Unter Wasser: dichter Nebel und blauer Schleier
    const under = camera.position.y < waterY + w.h * 0.5 - 0.01; if (under) scene.fog.color.set(0x0a3550); else scene.fog.color.copy(waterMat.uniforms.uFog.value);
    scene.fog.near = under ? 0.3 : 60 + dd * 0.35; scene.fog.far = under ? 9 : 1500 + dd * 1.3; $('#boatUnder').classList.toggle('on', under);
    limitTilt(); controls.update(); if (camera.position.y < -6) camera.position.y = -6;
    syncMap(now, under); scene.userData.seabed.visible = under;
    $('#boat3d').classList.toggle('mapmode', mapAmt > 0.5);
    // Beschriftung neben den Bojen
    buoys.forEach(b => {
      if (!b.holder.visible) return;
      const v = new T.Vector3(b.holder.position.x, b.holder.position.y + 0.6 * b.holder.scale.y, b.holder.position.z).project(camera);
      const vis = showLabels && v.z < 1 && v.x > -1.1 && v.x < 1.1 && v.y > -1.1 && v.y < 1.1;
      b.el.style.display = vis ? '' : 'none';
      if (vis) {
        const px = (v.x + 1) / 2 * L.w, py = (1 - v.y) / 2 * L.h, flip = px > L.w * 0.7;
        b.el.style.transform = `translate(${px.toFixed(1)}px, ${py.toFixed(1)}px) translate(${flip ? 'calc(-100% - 16px)' : '16px'}, -50%)`;
        const cls = 'b-wpl' + (b.t.next ? ' next' : '') + (b.t.prev ? ' prev' : '') + (b.t.home ? ' home' : '');
        if (b.el.className !== cls) b.el.className = cls;
        const html = `<b>${b.name}${b.t.prev ? ' ✓' : ''}</b><span>${M.fmtDist(b.dist)}</span>`; if (b.html !== html) { b.html = html; b.el.innerHTML = html; }
      }
    });
    renderer.render(scene, camera);
    raf = requestAnimationFrame(frame);
  }

  /* ---------- Bedienung ---------- */
  $('#boatTools').addEventListener('click', e => {
    const b = e.target.closest('[data-v]'); if (!b || !ready) return;
    if (b.dataset.v === 'full') { const el = $('#boat3d'); if (document.fullscreenElement) document.exitFullscreen(); else if (el.requestFullscreen) el.requestFullscreen(); else el.classList.toggle('full'); }
    else { userMoved = false; view(b.dataset.v); }
  });
  $('#boatMapKind').value = tiles.kind; $('#boatMapKind').addEventListener('change', e => setTileKind(e.target.value));
  $('#boatCmp').addEventListener('change', e => { showCmp = e.target.checked; });
  $('#boatLbl').addEventListener('change', e => { showLabels = e.target.checked; layout(); });
  $('#boatXray').addEventListener('change', e => { xray = e.target.checked; xrayMats.forEach(x => { x.m.transparent = xray ? true : x.t; x.m.opacity = xray ? 0.16 : x.o; x.m.depthWrite = xray ? false : x.d; x.m.needsUpdate = true; }); });
  document.addEventListener('fullscreenchange', () => setTimeout(resize, 60));
  document.addEventListener('visibilitychange', start);
  M.on('view', id => { if (id === 'live' && mode === 'boat') ensure().then(() => { resize(); start(); }); });
  M.boat3d = { parts: () => ({ renderer, rudderPivot, rotorPivot, nodes, leds, buoys, markers, cards, T, camera, scene, waterMat, boatLights, boatW, plan, ribs, controls, mapAmt: () => mapAmt }) };      // nur zum Pruefen im Browser

  M.emit('livemode', 'boat');
})();
