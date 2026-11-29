"""Streamt alle Sensordaten (ueber die ESP32-Bridge) an den Browser und fusioniert die Richtung.

Start:   python server.py
Browser: http://127.0.0.1:8765   (COM-Port, Baudrate, Abtastrate, Demo usw. werden dort eingestellt)

Optional: python server.py --port COM7   oder   python server.py --demo   (verbindet sofort)

Schnittstelle nach aussen (fuer andere Programme), alles mit demselben Datenpaket (siehe README.md):
  GET  /api/latest                 letztes Paket als JSON
  WS   /ws/fusion[?hz=N]           Datenstrom (jedes Paket oder auf N Hz begrenzt)
  UDP  --udp HOST:PORT [--udp-hz]  Pakete als JSON-Datagramme

Richtungs-Fusion (Klasse Fusion):
  - Kurzfristig zaehlt die relative Drehung des Sensors (sein Yaw), die sehr genau ist.
  - "Blick nach Norden setzen" legt fest, wo Norden ist (Heading = 0 in dieser Lage).
  - Das Magnetometer korrigiert nur langsam die Drift, ausgehend von der Lage beim Setzen.
"""
import argparse
import asyncio
import json
import math
import threading
import time
from pathlib import Path
from urllib.parse import urlparse

from aiohttp import web, WSMsgType
from serial.tools import list_ports

from assistant import assistant, sim_reader, STEPS

HERE = Path(__file__).parent
SETTINGS = HERE / "settings.json"
BAUDS = {9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600}
DEFAULT_BAUD = 921600

FACING = {"+Y": 0.0, "-Y": 180.0, "+X": 90.0, "-X": 270.0}  # Blickachse -> Versatz zum Heading der +Y-Achse
MAG_TAU = {"off": None, "weak": 120.0, "mid": 45.0, "strong": 15.0}  # Zeitkonstante der Magnet-Korrektur (s)


def wrap180(a: float) -> float:
    return (a + 180.0) % 360.0 - 180.0


class Fusion:
    def __init__(self):
        self.cfg = {"facing": "+Y", "mag": "weak", "decl": 0.0}
        self.cal = None  # {"off": [3], "scale": [3], "perm": [3], "sign": [3], "std": float}
        self.reset()

    def reset(self):
        """Filter zuruecksetzen (z. B. bei neuer Verbindung); Einstellungen und Kalibrierung bleiben."""
        self.b = None            # Versatz: Heading = relatives Heading + b
        self.c = 0.0             # Magnet-Referenz: Magnet-Heading minus Fusions-Heading beim Setzen von Norden
        self.north_set = False
        self.north_time = None
        self.roll = self.pitch = self.yaw = None
        self.h_s = None          # relatives Heading der Blickachse aus dem Sensor-Yaw
        self.mag_h = None
        self.t_mag = None
        self.yaw_at_mag = None
        self.bref = None         # Referenz fuer den Betrag des Magnetfelds (nur ungestoerte Werte)
        self.bad_since = None
        self.mx = self.my = 0.0  # geglaettete Differenz (Magnet-Heading minus relatives Heading) als Einheitsvektor
        self.n_init = 0

    def delta(self):
        return FACING[self.cfg["facing"]]

    def apply_cal(self, v):
        if not self.cal:
            return list(v)
        w = [(v[i] - self.cal["off"][i]) * self.cal["scale"][i] for i in range(3)]
        return [self.cal["sign"][i] * w[self.cal["perm"][i]] for i in range(3)]

    def fused(self):
        if self.b is None or self.h_s is None:
            return None
        return (self.h_s + self.b) % 360.0

    def mag_heading(self, m):
        """Neigungskompensiertes Heading der Blickachse aus dem Magnetfeld (Sensor: X rechts, Y vorne, Z oben)."""
        mm = self.apply_cal([m["x"], m["y"], m["z"]])
        r, p = math.radians(self.roll), math.radians(self.pitch)
        y1 = mm[1] * math.cos(r) - mm[2] * math.sin(r)
        z1 = mm[1] * math.sin(r) + mm[2] * math.cos(r)
        hx = mm[0] * math.cos(p) + z1 * math.sin(p)
        hy_axis = math.degrees(math.atan2(-hx, y1)) % 360.0  # Heading der +Y-Achse
        return (hy_axis + self.delta() + self.cfg["decl"]) % 360.0, math.sqrt(sum(x * x for x in mm))

    def on_data(self, d):
        self.roll, self.pitch, self.yaw = d["roll"], d["pitch"], d["yaw"]
        self.h_s = (-d["yaw"] + self.delta()) % 360.0
        f = self.fused()
        hdg = f if f is not None else self.h_s
        d["hdg"] = hdg
        d["hdg_rel"] = self.h_s
        d["hdg_mag"] = self.mag_h
        d["yaw_f"] = wrap180(-(hdg - self.delta()))  # Yaw im Sensor-Sinn fuer die Darstellung
        d["north_set"] = self.north_set

    def on_mag(self, m, now=None):
        if self.roll is None:
            return
        now = time.time() if now is None else now
        mh, B = self.mag_heading(m)
        self.mag_h = mh
        m["hdg_mag"] = mh
        # Feldstaerke pruefen: nur ungestoerte Werte nehmen; haelt eine Aenderung >2 min an, gilt sie als neue Normalitaet
        if self.bref is None:
            self.bref = B
        field_ok = abs(B - self.bref) < 0.1 * self.bref
        if field_ok:
            self.bref += 0.01 * (B - self.bref)
            self.bad_since = None
        else:
            self.bad_since = now if self.bad_since is None else self.bad_since
            if now - self.bad_since > 120.0:
                self.bref, self.bad_since = B, None
        dt = (now - self.t_mag) if self.t_mag is not None else 0.0
        rate = wrap180(self.yaw - self.yaw_at_mag) / dt if dt > 0 else 0.0
        self.t_mag, self.yaw_at_mag = now, self.yaw
        # Differenz Magnet-Heading zu relativem Heading mitteln (kurz am Anfang als Mittelwert, danach ca. 3 s)
        if field_ok or self.n_init == 0:
            ang = math.radians(wrap180(mh - self.h_s))
            a = 1.0 / (self.n_init + 1) if self.n_init < 30 else min(1.0, dt / 3.0)
            self.mx += a * (math.cos(ang) - self.mx)
            self.my += a * (math.sin(ang) - self.my)
        mr = math.degrees(math.atan2(self.my, self.mx))
        if self.n_init < 30:  # Start: absolute Richtung aus dem Magnetometer (solange Norden nicht gesetzt ist)
            self.n_init += 1
            if not self.north_set:
                self.b = wrap180(mr)
            return
        if self.c is None:  # Norden wurde gesetzt, bevor Magnetdaten da waren
            self.c = wrap180(mh - self.fused())
            return
        tau = MAG_TAU[self.cfg["mag"]]
        if tau and field_ok and abs(rate) < 20.0 and dt > 0:
            err = wrap180(mh - self.c - self.fused())
            self.b += err * min(1.0, dt / tau)

    def set_north(self, deg=0.0):
        """Die aktuelle Blickrichtung ist jetzt deg Grad (0 = Norden)."""
        if self.h_s is None:
            return False
        self.b = deg - self.h_s
        # Anker: geglaettetes Magnet-Heading in dieser Lage (nicht ein einzelner verrauschter Wert)
        self.c = wrap180(self.h_s + math.degrees(math.atan2(self.my, self.mx)) - deg) if self.n_init > 0 else None
        self.north_set = True
        self.north_time = time.time()
        return True

    def set_cfg(self, facing=None, mag=None, decl=None):
        if facing is not None and facing != self.cfg["facing"]:
            self.cfg["facing"] = facing
            self.b = None  # Bezug aendert sich: neu aus dem Magnetometer starten
            self.c = 0.0
            self.north_set = False
            self.mx = self.my = 0.0
            self.n_init = 0
        if mag is not None:
            self.cfg["mag"] = mag
        if decl is not None:
            self.cfg["decl"] = decl

    def state(self):
        return {**self.cfg, "north_set": self.north_set, "north_time": self.north_time}


fusion = Fusion()
MGK = 2000 / 32768  # Magnet-Rohwert -> mG (Messbereich +-2 Gauss, 16 Bit; aus Haendlerangaben, nicht geprueft)
clients: set[web.WebSocketResponse] = set()
fusion_clients: dict = {}   # externe WebSocket-Abnehmer: ws -> {"dt": min. Abstand in s, "last": letzte Sendezeit}
ALLOWED_ORIGINS: set = set()  # Webseiten, die die Lese-Schnittstellen aus dem Browser nutzen duerfen ("*" = alle)
ALLOW_REMOTE_CONTROL = False  # POST-Befehle nur von localhost, ausser mit --allow-remote-control
udp = {"transport": None, "dt": 0.0, "last": 0.0}
latest = {"pkt": None, "seq": 0, "mag": None, "temp": None, "batt": None}
state = {"mode": "off", "port": "", "baud": DEFAULT_BAUD, "status": "getrennt", "ok": False}
gen = 0  # Generation der aktiven Quelle, alte Threads werden ignoriert
stop_event: threading.Event | None = None
reader_thread: threading.Thread | None = None
ser = None  # aktuell geoeffneter COM-Port (fuer Befehle an den Sensor)
ser_lock = threading.Lock()


def send_line(text: str) -> bool:
    with ser_lock:
        if ser is None:
            return False
        ser.write((text + "\n").encode())
        ser.flush()
        return True


# ---------- Datenquellen (laufen in eigenem Thread) ----------
def serial_reader(stop, g, port, baud, emit, status):
    import serial  # pyserial
    global ser

    while not stop.is_set():
        try:
            with serial.Serial(port, baud, timeout=0.5) as s:
                with ser_lock:
                    ser = s
                seen = False
                status(g, f"verbunden mit {port}, warte auf Daten …", True)
                while not stop.is_set():
                    line = s.readline().decode(errors="ignore").strip()
                    if not line:
                        continue
                    if line.startswith("#"):
                        if line.startswith("# BOATCFG"):
                            emit(g, {"type": "boatcfg", "text": line[9:].strip()})
                        status(g, f"{port}: {line[1:].strip()}", True)
                        continue
                    parts = line.split(",")
                    if parts[0] == "W" and len(parts) == 2:  # rohes 0x61-Paket (Diagnose)
                        emit(g, {"type": "raw61", "hex": parts[1]})
                        continue
                    try:
                        v = [float(x) for x in parts[1:]]
                    except ValueError:
                        continue
                    k = parts[0]
                    if k == "L" and len(v) == 12:   # Boot-ESP (LSM9DS1) ueber Bluetooth: ms, seq, flags, 9 Rohwerte
                        emit(g, {"type": "boat", "ms": int(v[0]), "seq": int(v[1]), "flags": int(v[2]), "raw": [int(x) for x in v[3:]]})
                        continue
                    if k == "S" and len(v) == 2:
                        emit(g, {"type": "link", "wt": int(v[0]), "boat": int(v[1])})
                        continue
                    if not seen and k in ("D", "M", "Q"):
                        seen = True
                        status(g, f"{port}: Daten laufen", True)
                    if k == "D" and len(v) == 10:
                        emit(g, {"type": "data", "ax": v[1], "ay": v[2], "az": v[3],
                                 "gx": v[4], "gy": v[5], "gz": v[6],
                                 "roll": v[7], "pitch": v[8], "yaw": v[9]})
                    elif k == "M" and len(v) == 3:
                        emit(g, {"type": "mag", "x": v[0], "y": v[1], "z": v[2]})
                    elif k == "Q" and len(v) == 4:
                        emit(g, {"type": "quat", "q": v})
                    elif k == "T" and len(v) == 1:
                        emit(g, {"type": "temp", "t": v[0]})
                    elif k == "B" and len(v) == 1:
                        emit(g, {"type": "batt", "raw": v[0]})
                    elif k == "R" and len(v) == 9:  # Registerabfrage (Diagnose)
                        emit(g, {"type": "reg", "reg": int(v[0]), "vals": [int(x) for x in v[1:]]})
        except Exception as e:
            status(g, f"Fehler an {port}: {e} – neuer Versuch …", False)
            stop.wait(2)
        finally:
            with ser_lock:
                ser = None


def _rot(roll, pitch, yaw):
    """R = Rz(yaw) * Ry(pitch) * Rx(roll), Winkel in Radiant."""
    cr, sr, cp, sp, cy, sy = math.cos(roll), math.sin(roll), math.cos(pitch), math.sin(pitch), math.cos(yaw), math.sin(yaw)
    return [[cy * cp, cy * sp * sr - sy * cr, cy * sp * cr + sy * sr],
            [sy * cp, sy * sp * sr + cy * cr, sy * sp * cr - cy * sr],
            [-sp, cp * sr, cp * cr]]


def _to_body(R, w):
    return [sum(R[j][i] * w[j] for j in range(3)) for i in range(3)]


def demo_reader(stop, g, emit, status):
    status(g, "Demo-Modus (simulierte Drehung)", True)
    t0 = time.time()
    n = 0
    while not stop.is_set():
        t = time.time() - t0
        roll, pitch, yaw = 35 * math.sin(t * 1.1), 25 * math.sin(t * 0.8), (t * 30) % 360 - 180
        r, p, y = map(math.radians, (roll, pitch, yaw))
        R = _rot(r, p, y)
        ax, ay, az = _to_body(R, (0, 0, 1))
        emit(g, {"type": "data", "ax": ax, "ay": ay, "az": az, "gx": 0, "gy": 0, "gz": 0,
                 "roll": roll, "pitch": pitch, "yaw": yaw})
        if n % 3 == 0:  # Erdfeld in ENU (mG): Norden 300, unten 400
            mx, my, mz = _to_body(R, (0, 300, -400))
            emit(g, {"type": "mag", "x": mx, "y": my, "z": mz})
        if n % 50 == 0:
            cr, sr, cp, sp, cy, sy = (math.cos(r / 2), math.sin(r / 2), math.cos(p / 2),
                                      math.sin(p / 2), math.cos(y / 2), math.sin(y / 2))
            emit(g, {"type": "quat", "q": [cr * cp * cy + sr * sp * sy, sr * cp * cy - cr * sp * sy,
                                           cr * sp * cy + sr * cp * sy, cr * cp * sy - sr * sp * cy]})
            emit(g, {"type": "temp", "t": 26.5})
            emit(g, {"type": "batt", "raw": 395})
        n += 1
        stop.wait(0.02)


# ---------- Steuerung ----------
async def broadcast(obj: dict):
    msg = json.dumps(obj)
    for ws in list(clients):
        try:
            await ws.send_str(msg)
        except ConnectionError:
            clients.discard(ws)


def quat_zyx(roll, pitch, yaw):
    """Quaternion [w, x, y, z] fuer R = Rz(yaw) * Ry(pitch) * Rx(roll), Winkel in Grad."""
    r, p, y = (math.radians(a) / 2 for a in (roll, pitch, yaw))
    cr, sr, cp, sp, cy, sy = math.cos(r), math.sin(r), math.cos(p), math.sin(p), math.cos(y), math.sin(y)
    return [cr * cp * cy + sr * sp * sy, sr * cp * cy - cr * sp * sy,
            cr * sp * cy + sr * cp * sy, cr * cp * sy - sr * sp * cy]


def build_packet(d: dict) -> dict:
    """Das stabile Datenpaket fuer externe Programme (Version 1)."""
    latest["seq"] += 1
    r = lambda x, n=3: None if x is None else round(x, n)
    return {
        "v": 1,
        "t": round(time.time(), 4),
        "seq": latest["seq"],
        "source": state["mode"],
        "facing": fusion.cfg["facing"],
        "north_set": d["north_set"],
        "heading": r(d["hdg"], 2),            # Richtung der Blickachse, 0 = Norden, 90 = Osten (im Uhrzeigersinn)
        "heading_rel": r(d["hdg_rel"], 2),    # nur aus der relativen Drehung des Sensors
        "heading_mag": r(d["hdg_mag"], 2),    # nur aus dem Magnetometer (absolut, aber ungenau)
        "roll": r(d["roll"], 2), "pitch": r(d["pitch"], 2),
        "yaw": r(d["yaw"], 2),                # Sensor-Yaw (relativ)
        "yaw_fused": r(d["yaw_f"], 2),        # Yaw im Sensor-Sinn, aus dem fusionierten Heading
        "quat": [round(x, 5) for x in quat_zyx(d["roll"], d["pitch"], d["yaw_f"])],  # fusionierte Lage [w, x, y, z]
        "acc": [r(d["ax"], 4), r(d["ay"], 4), r(d["az"], 4)],   # g (bei deinem Sensor eingefroren)
        "gyro": [r(d["gx"], 3), r(d["gy"], 3), r(d["gz"], 3)],  # grad/s (bei deinem Sensor eingefroren)
        "mag_mg": latest["mag"],               # kalibriertes Magnetfeld [x, y, z] in mG
        "temp_c": latest["temp"],
        "batt_raw": latest["batt"],
    }


async def send_safe(ws, msg):
    try:
        await ws.send_str(msg)
    except (ConnectionError, RuntimeError):
        fusion_clients.pop(ws, None)


def publish_external(pkt: dict):
    now = time.monotonic()
    msg = None
    for ws, st in list(fusion_clients.items()):
        if st["dt"] and now - st["last"] < st["dt"]:
            continue
        st["last"] = now
        msg = msg or json.dumps(pkt)
        asyncio.ensure_future(send_safe(ws, msg))
    if udp["transport"] and (not udp["dt"] or now - udp["last"] >= udp["dt"]):
        udp["last"] = now
        try:
            udp["transport"].sendto((msg or json.dumps(pkt)).encode())
        except OSError:
            pass


def handle_msg(d: dict):
    """Laeuft im Event-Loop: Fusion aktualisieren, an alle Browser und an externe Abnehmer senden."""
    t = d.get("type")
    if t == "boat":
        assistant.on_boat(d)
        return
    if t == "link":
        assistant.on_link(d["wt"], d["boat"])
        return
    if t == "boatcfg":
        assistant.on_boatcfg(d["text"])
        return
    if t == "data":
        fusion.on_data(d)
        pkt = build_packet(d)
        latest["pkt"] = pkt
        publish_external(pkt)
        assistant.on_ref_data(d)
    elif t == "mag":
        assistant.on_ref_mag(d)
        fusion.on_mag(d)
        mm = fusion.apply_cal([d["x"], d["y"], d["z"]])
        latest["mag"] = [round(v * MGK, 1) for v in mm]
    elif t == "temp":
        latest["temp"] = d["t"]
    elif t == "batt":
        latest["batt"] = d["raw"]
    asyncio.ensure_future(broadcast(d))


def set_state(**kw):
    state.update(kw)
    asyncio.ensure_future(broadcast({"type": "status", **state}))


def stop_source():
    global stop_event, reader_thread, gen
    gen += 1
    if stop_event:
        stop_event.set()
    if reader_thread:
        reader_thread.join(timeout=2)
    stop_event = reader_thread = None


def start_source(loop, mode, port, baud):
    global stop_event, reader_thread
    stop_source()
    fusion.reset()
    asyncio.ensure_future(broadcast({"type": "fusion", **fusion.state()}))
    if mode == "off":
        set_state(mode="off", status="getrennt", ok=False)
        return
    g = gen
    stop_event = threading.Event()

    def emit(gg, d):
        loop.call_soon_threadsafe(lambda: gg == gen and handle_msg(d))

    def status(gg, text, ok):
        loop.call_soon_threadsafe(lambda: gg == gen and set_state(status=text, ok=ok))

    if mode == "demo":
        target, args = demo_reader, (stop_event, g, emit, status)
    elif mode == "sim":
        target, args = sim_reader, (stop_event, g, emit, status, assistant)
    else:
        target, args = serial_reader, (stop_event, g, port, baud, emit, status)
    reader_thread = threading.Thread(target=target, args=args, daemon=True)
    reader_thread.start()
    set_state(mode=mode, port=port, baud=baud, status="verbinde …", ok=False)
    save_settings()


def save_settings():
    try:
        SETTINGS.write_text(json.dumps({"port": state["port"], "baud": state["baud"],
                                        "fusion": fusion.cfg, "cal": fusion.cal}))
    except OSError:
        pass


def load_settings():
    try:
        d = json.loads(SETTINGS.read_text())
        state["port"] = str(d.get("port", ""))
        state["baud"] = int(d.get("baud", DEFAULT_BAUD))
        f = d.get("fusion") or {}
        if f.get("facing") in FACING:
            fusion.cfg["facing"] = f["facing"]
        if f.get("mag") in MAG_TAU:
            fusion.cfg["mag"] = f["mag"]
        if isinstance(f.get("decl"), (int, float)):
            fusion.cfg["decl"] = float(f["decl"])
        if valid_cal(d.get("cal")):
            fusion.cal = d["cal"]
    except (OSError, ValueError):
        pass


def valid_cal(c) -> bool:
    try:
        return (isinstance(c, dict)
                and all(len(c[k]) == 3 for k in ("off", "scale", "perm", "sign"))
                and all(isinstance(x, (int, float)) and math.isfinite(x) for k in ("off", "scale") for x in c[k])
                and sorted(c["perm"]) == [0, 1, 2]
                and all(x in (1, -1) for x in c["sign"]))
    except (KeyError, TypeError):
        return False


# ---------- HTTP ----------
READONLY_PATHS = ("/api/latest", "/ws/fusion")


@web.middleware
async def origin_check(request, handler):
    # Steuerbefehle (POST) nur vom eigenen Rechner, ausser man erlaubt es ausdruecklich
    if request.method == "POST" and request.remote not in ("127.0.0.1", "::1") and not ALLOW_REMOTE_CONTROL:
        raise web.HTTPForbidden(text="Steuerung nur lokal (--allow-remote-control)")
    # Webseiten fremder Herkunft: nur die Lese-Schnittstellen und nur, wenn per --allow-origin erlaubt
    origin = request.headers.get("Origin")
    if origin and urlparse(origin).netloc != request.host:
        if not (request.path in READONLY_PATHS and ("*" in ALLOWED_ORIGINS or origin in ALLOWED_ORIGINS)):
            raise web.HTTPForbidden(text="fremder Origin")
    return await handler(request)


def cors_headers(request):
    origin = request.headers.get("Origin")
    if origin and ("*" in ALLOWED_ORIGINS or origin in ALLOWED_ORIGINS):
        return {"Access-Control-Allow-Origin": origin}
    return {}


async def index(_):
    return web.FileResponse(HERE / "index.html")


async def api_latest(request):
    """Letztes Datenpaket der Fusion (siehe README, Abschnitt Schnittstelle)."""
    pkt = latest["pkt"]
    if pkt is None:
        return web.json_response({"error": "noch keine Daten (nicht verbunden?)"}, status=503, headers=cors_headers(request))
    return web.json_response({**pkt, "age_s": round(time.time() - pkt["t"], 3)}, headers=cors_headers(request))


async def ws_fusion(request):
    """Datenstrom der Fusion: jedes Paket als JSON-Text. Mit ?hz=N auf N Pakete pro Sekunde begrenzt."""
    try:
        hz = max(0.0, min(float(request.query.get("hz", 0)), 1000.0))
    except ValueError:
        hz = 0.0
    ws = web.WebSocketResponse(heartbeat=20)
    await ws.prepare(request)
    fusion_clients[ws] = {"dt": 1.0 / hz if hz else 0.0, "last": 0.0}
    if latest["pkt"] is not None:
        await ws.send_str(json.dumps(latest["pkt"]))
    try:
        async for _ in ws:
            pass
    finally:
        fusion_clients.pop(ws, None)
    return ws


async def boot_page(_):
    return web.FileResponse(HERE / "boot.html")


async def assistant_page(_):
    return web.FileResponse(HERE / "assistant.html")


async def api_as_state(_):
    return web.json_response({**assistant.state(), "steps": STEPS, "mode": state["mode"], "status": state["status"]})


async def api_as_start(request):
    body = await read_json(request) or {}
    res = assistant.start(str(body.get("step", "")))
    return web.json_response(res, status=400 if "error" in res else 200)


async def api_as_pose(request):
    body = await read_json(request) or {}
    res = assistant.pose_action(str(body.get("action", "")))
    return web.json_response(res, status=400 if "error" in res else 200)


async def api_as_stop(_):
    return web.json_response(assistant.stop())


async def api_as_save(_):
    res = assistant.save()
    return web.json_response(res, status=400 if "error" in res else 200)


async def api_as_ports(_):
    return web.json_response({"ports": [{"device": p.device, "description": p.description} for p in sorted(list_ports.comports())],
                              "state": state})


async def assistant_ticker(app):
    async def run():
        while True:
            assistant.tick()
            await asyncio.sleep(0.5)
    task = asyncio.ensure_future(run())
    yield
    task.cancel()


async def api_ports(_):
    ports = [{"device": p.device, "description": p.description} for p in sorted(list_ports.comports())]
    return web.json_response({"ports": ports, "state": state, "fusion": fusion.state(), "cal": fusion.cal})


async def read_json(request):
    try:
        body = await request.json()
        return body if isinstance(body, dict) else None
    except ValueError:
        return None


async def api_connect(request):
    body = await read_json(request)
    if body is None:
        return web.json_response({"error": "ungueltige Anfrage"}, status=400)
    try:
        mode = body.get("mode")
        baud = int(body.get("baud", DEFAULT_BAUD))
        port = str(body.get("port", ""))
    except (ValueError, TypeError):
        return web.json_response({"error": "ungueltige Anfrage"}, status=400)
    if mode not in ("serial", "demo", "off", "sim"):
        return web.json_response({"error": "ungueltiger Modus"}, status=400)
    if mode == "serial":
        if baud not in BAUDS:
            return web.json_response({"error": "ungueltige Baudrate"}, status=400)
        if port not in {p.device for p in list_ports.comports()}:
            return web.json_response({"error": f"Port {port or '(leer)'} nicht gefunden"}, status=400)
    start_source(asyncio.get_running_loop(), mode, port, baud)
    return web.json_response(state)


async def api_north(request):
    """Die aktuelle Blickrichtung ist jetzt deg Grad (Standard 0 = Norden), z. B. Boot an einer Strasse ausgerichtet."""
    body = (await read_json(request)) if request.can_read_body else {}
    try:
        deg = float((body or {}).get("deg", 0.0))
    except (ValueError, TypeError):
        deg = None
    if deg is None or not math.isfinite(deg):
        return web.json_response({"error": "ungueltige Gradzahl"}, status=400)
    if (body or {}).get("boat"):
        deg = deg - 180.0 + FACING[fusion.cfg["facing"]]      # Gradzahl gilt fuer den Bug (= -Y des Referenzsensors), die Fusion rechnet mit ihrer Blickachse
    if not fusion.set_north(wrap180(deg) % 360.0):
        return web.json_response({"error": "noch keine Sensordaten"}, status=409)
    await broadcast({"type": "fusion", **fusion.state()})
    return web.json_response(fusion.state())


async def api_fusion(request):
    body = await read_json(request)
    if body is None:
        return web.json_response({"error": "ungueltige Anfrage"}, status=400)
    facing, mag, decl = body.get("facing"), body.get("mag"), body.get("decl")
    if facing is not None and facing not in FACING:
        return web.json_response({"error": "ungueltige Blickachse"}, status=400)
    if mag is not None and mag not in MAG_TAU:
        return web.json_response({"error": "ungueltige Magnet-Stufe"}, status=400)
    if decl is not None:
        try:
            decl = float(decl)
        except (ValueError, TypeError):
            decl = None
        if decl is None or not -180 <= decl <= 180:
            return web.json_response({"error": "ungueltige Missweisung"}, status=400)
    fusion.set_cfg(facing, mag, decl)
    save_settings()
    await broadcast({"type": "fusion", **fusion.state()})
    return web.json_response(fusion.state())


async def api_calibration(request):
    """Kalibrierung des Magnetometers (vom Browser berechnet) fuer die Fusion uebernehmen."""
    body = await read_json(request)
    if body is None:
        return web.json_response({"error": "ungueltige Anfrage"}, status=400)
    if body.get("reset"):
        fusion.cal = None
    elif valid_cal(body):
        std = body.get("std")
        fusion.cal = {k: body[k] for k in ("off", "scale", "perm", "sign")}
        fusion.cal["std"] = float(std) if isinstance(std, (int, float)) and math.isfinite(std) else None
        fusion.cal["ok"] = True
    else:
        return web.json_response({"error": "ungueltige Kalibrierung"}, status=400)
    fusion.bref = None
    save_settings()
    return web.json_response({"cal": fusion.cal})


async def api_cmd(request):
    """Befehle an den Sensor (ueber die ESP32-Bridge): Abtastrate, Magnetometer-Kalibrierung."""
    body = await read_json(request)
    if body is None:
        return web.json_response({"error": "ungueltige Anfrage"}, status=400)
    action = body.get("action")
    frames = []
    if action == "rate":
        try:
            code = int(body.get("code", 0))
        except (ValueError, TypeError):
            code = 0
        if code not in (5, 6, 7, 8, 9, 10):  # 5 Hz ... 200 Hz
            return web.json_response({"error": "ungueltige Rate"}, status=400)
        frames.append(f"FF AA 03 {code:02X} 00")
        if body.get("save"):
            frames.append("FF AA 00 00 00")
    elif action == "readreg":  # Diagnose: 8 Register ab Adresse lesen, Antwort kommt als Nachricht "reg"
        try:
            reg = int(body.get("reg", -1))
        except (ValueError, TypeError):
            reg = -1
        if not 0 <= reg <= 0xFF:
            return web.json_response({"error": "ungueltiges Register"}, status=400)
        frames.append(f"FF AA 27 {reg:02X} 00")
    elif action == "algo":     # Algorithmus des Referenzsensors: "6" = nur Gyro/Beschleunigung (Yaw ohne Magnetometer), "9" = mit Magnetometer
        mode = str(body.get("mode"))
        if mode not in ("6", "9"):
            return web.json_response({"error": "ungueltiger Modus"}, status=400)
        frames.append("FF AA 24 %s 00" % ("01" if mode == "6" else "00"))
        assistant.ref_algo = mode
    elif action == "magcal":
        phase = body.get("phase")
        if phase == "start":
            frames.append("FF AA 01 07 00")
        elif phase == "stop":
            frames += ["FF AA 01 00 00", "FF AA 00 00 00"]
        else:
            return web.json_response({"error": "ungueltige Phase"}, status=400)
    else:
        return web.json_response({"error": "unbekannte Aktion"}, status=400)
    if state["mode"] == "sim" and action == "algo":
        return web.json_response({"sent": frames, "sim": True})
    if state["mode"] != "serial" or ser is None:
        return web.json_response({"error": "nicht mit dem Sensor verbunden (Demo oder getrennt)"}, status=409)
    for i, f in enumerate(frames):
        if i:
            await asyncio.sleep(0.15)
        if not send_line("CMD " + f):
            return web.json_response({"error": "Senden fehlgeschlagen"}, status=409)
    return web.json_response({"sent": frames})


async def ws_handler(request):
    ws = web.WebSocketResponse()
    await ws.prepare(request)
    clients.add(ws)
    await ws.send_str(json.dumps({"type": "status", **state}))
    await ws.send_str(json.dumps({"type": "fusion", **fusion.state()}))
    try:
        async for m in ws:
            if m.type == WSMsgType.ERROR:
                break
    finally:
        clients.discard(ws)
    return ws


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", help="COM-Port sofort verbinden")
    ap.add_argument("--baud", type=int, default=None)
    ap.add_argument("--http", type=int, default=8765)
    ap.add_argument("--demo", action="store_true", help="Demo sofort starten")
    ap.add_argument("--sim-assistant", action="store_true", help="kuenstliches Boot und Referenzsensor fuer den Test-Assistenten (ohne Hardware)")
    ap.add_argument("--host", default="127.0.0.1", help="Adresse, auf der der Server lauscht (0.0.0.0 = im Netzwerk erreichbar)")
    ap.add_argument("--allow-origin", action="append", default=[], metavar="URL",
                    help="Webseite (z. B. http://localhost:3000, oder *) darf die Lese-Schnittstellen aus dem Browser nutzen")
    ap.add_argument("--allow-remote-control", action="store_true",
                    help="Steuerbefehle (POST) auch von anderen Rechnern erlauben (unsicher)")
    ap.add_argument("--udp", metavar="HOST:PORT", help="Fusionspakete zusaetzlich als UDP-JSON an HOST:PORT senden")
    ap.add_argument("--udp-hz", type=float, default=50.0, help="Maximale UDP-Rate in Hz (0 = jedes Paket)")
    ap.add_argument("--settings", default=str(HERE / "settings.json"), help="Datei fuer gemerkte Einstellungen (Standard: settings.json neben server.py)")
    args = ap.parse_args()
    ALLOWED_ORIGINS.update(args.allow_origin)
    global ALLOW_REMOTE_CONTROL, SETTINGS
    ALLOW_REMOTE_CONTROL = args.allow_remote_control
    SETTINGS = Path(args.settings)

    load_settings()
    if args.baud:
        state["baud"] = args.baud

    app = web.Application(middlewares=[origin_check])
    app.add_routes([web.get("/", index), web.get("/ws", ws_handler),
                    web.get("/api/ports", api_ports), web.get("/api/latest", api_latest),
                    web.get("/ws/fusion", ws_fusion), web.post("/api/connect", api_connect),
                    web.post("/api/cmd", api_cmd), web.post("/api/north", api_north),
                    web.post("/api/fusion", api_fusion), web.post("/api/calibration", api_calibration),
                    web.get("/assistent", assistant_page), web.get("/boot", boot_page), web.get("/api/assistant/state", api_as_state),
                    web.get("/api/assistant/ports", api_as_ports),
                    web.post("/api/assistant/start", api_as_start), web.post("/api/assistant/stop", api_as_stop), web.post("/api/assistant/pose", api_as_pose),
                    web.post("/api/assistant/save", api_as_save)])

    async def autostart(app):
        loop = asyncio.get_running_loop()
        if args.udp:
            host, _, port = args.udp.rpartition(":")
            transport, _ = await loop.create_datagram_endpoint(asyncio.DatagramProtocol, remote_addr=(host, int(port)))
            udp.update(transport=transport, dt=1.0 / args.udp_hz if args.udp_hz > 0 else 0.0)
        if args.sim_assistant:
            assistant.init(fusion, latest, FACING, save_settings, valid_cal, MGK)
            start_source(loop, "sim", state["port"], state["baud"])
        elif args.demo:
            start_source(loop, "demo", state["port"], state["baud"])
        elif args.port:
            start_source(loop, "serial", args.port, state["baud"])

    async def cleanup(app):
        stop_source()

    assistant.init(fusion, latest, FACING, save_settings, valid_cal, MGK)
    assistant.pose_cb = lambda d: asyncio.ensure_future(broadcast(d))
    app.cleanup_ctx.append(assistant_ticker)
    app.on_startup.append(autostart)
    app.on_cleanup.append(cleanup)
    print(f"Server: http://{args.host}:{args.http}")
    web.run_app(app, host=args.host, port=args.http, print=None)


if __name__ == "__main__":
    main()
