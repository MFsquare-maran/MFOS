"""Test-Assistent: führt Schritt für Schritt durch die Prüfung des LSM9DS1 (9DOF im Boot) gegen den Referenzsensor.

Läuft im cube_server. Die Daten kommen beide über die ESP32-Bridge (siehe ../esp32_bridge): der Referenzsensor als
D/M-Zeilen (wie bisher) und das Boot-ESP als L-Zeilen (rohe Zähler des LSM9DS1). Die Rechnung steckt in
TESTS/test_imu/tools/imu_tool.py (Kalibrierung, Vergleich); dieses Modul nimmt auf, ruft sie auf und liefert der Webseite
(assistant.html) Status und Ergebnisse. Außerdem kann es mit --sim ein künstliches Boot und einen künstlichen Referenzsensor
erzeugen, damit sich der Ablauf ohne Hardware ausprobieren lässt.
"""
import json
import math
import sys
import threading
import time
from collections import deque
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parent.parent / "test_imu" / "tools"          # TESTS/test_imu/tools
sys.path.insert(0, str(TOOLS))
import imu_tool as T  # noqa: E402

CAL_FILE = TOOLS / "cal_lsm9ds1.json"
# Empfindlichkeit des LSM9DS1 je Messbereich laut Datenblatt (nicht Bereich/32768, das stimmt bei Gyro und Magnetometer nicht):
SENS_ACC = {2: 0.061e-3, 4: 0.122e-3, 8: 0.244e-3, 16: 0.732e-3}      # g je Zähler
SENS_GYRO = {245: 8.75e-3, 500: 17.5e-3, 2000: 70e-3}                   # °/s je Zähler
SENS_MAG = {4: 0.14e-3, 8: 0.29e-3, 12: 0.43e-3, 16: 0.58e-3}           # Gauss je Zähler
REPORTS = HERE / "reports"

# ---------------------------------------------------------------------------------------------------------------
#  Schritte (Text für die Webseite)
# ---------------------------------------------------------------------------------------------------------------
ROTATE_PHASES = [
    (0, "1/6  Boot FLACH halten und langsam EINMAL GANZ HERUM drehen (der Bug zeigt nacheinander nach allen Himmelsrichtungen)."),
    (20, "2/6  Bug nach OBEN kippen (etwa 45°) und dabei langsam um die eigene Längsachse herum drehen."),
    (35, "3/6  Bug nach UNTEN kippen (etwa 45°) und wieder langsam drehen."),
    (50, "4/6  Backbord (links) nach unten kippen und langsam drehen."),
    (65, "5/6  Steuerbord (rechts) nach unten kippen und langsam drehen."),
    (80, "6/6  Wenn möglich: Boot AUF DEN KOPF drehen und langsam einmal herum. Dann flach hinlegen und 3 s ruhig halten."),
]
TILT_PHASES = [
    (0, "Bug langsam nach oben und unten kippen (etwa ±20°), mehrmals."),
    (15, "Boot langsam nach links und rechts kippen (etwa ±20°), mehrmals."),
    (30, "Beides gemischt, dazu ein paar Sekunden ganz ruhig halten."),
]
HEADING_PHASES = [(0, "Boot FLACH halten und gleichmässig im Uhrzeigersinn einmal ganz herum drehen (etwa 60 s für die ganze Runde).")]
MOTOR_PHASES = [(0, "Motor läuft (SCHRAUBE AB!). Boot flach halten und gleichmässig einmal ganz herum drehen.")]
STILL_PHASES = [(0, "Boot flach hinlegen und NICHT berühren.")]

S45 = math.sin(math.radians(45))
C45 = math.cos(math.radians(45))
D = 0.5            # Diagonale: Neigung je Achse, ergibt etwa 45 Grad Gesamtneigung (u = (+-0.5, +-0.5, 0.707))
Z = math.sqrt(1 - 2 * D * D)
POSES = [
    {"id": "flat", "title": "Lage 1 von 7: flach", "u": (0.0, 0.0, 1.0), "optional": False,
     "text": "Boot FLACH halten (wie im Wasser). Dann langsam einmal ganz herum drehen, im Uhrzeigersinn von oben gesehen. Eine Umdrehung etwa 10 bis 15 s."},
    {"id": "d1", "title": "Lage 2 von 7: Bug hoch, Backbord runter", "u": (D, D, Z), "optional": False,
     "text": "Bug (vorne) UND linke Seite (Backbord) nach unten, also schräg auf die vordere linke Ecke gekippt, insgesamt etwa 45°. "
             "So halten und langsam einmal um die senkrechte Achse herum drehen."},
    {"id": "d2", "title": "Lage 3 von 7: Bug hoch, Steuerbord runter", "u": (-D, D, Z), "optional": False,
     "text": "Bug nach OBEN und rechte Seite (Steuerbord) nach UNTEN, schräg etwa 45°. Halten und langsam einmal herum drehen."},
    {"id": "d3", "title": "Lage 4 von 7: Bug runter, Backbord runter", "u": (D, -D, Z), "optional": False,
     "text": "Bug nach UNTEN und linke Seite nach UNTEN, schräg etwa 45°. Halten und langsam einmal herum drehen."},
    {"id": "d4", "title": "Lage 5 von 7: Bug runter, Steuerbord runter", "u": (-D, -D, Z), "optional": False,
     "text": "Bug nach UNTEN und rechte Seite nach UNTEN, schräg etwa 45°. Halten und langsam einmal herum drehen."},
    {"id": "u1", "title": "Lage 6 von 7: auf dem Kopf, schräg (optional)", "u": (D, D, -Z), "optional": True,
     "text": "Boot AUF DEN KOPF (Deck nach unten), dazu schräg gekippt (etwa 45°). Halten und langsam einmal herum drehen. "
             "Geht das nicht (Kabel, Platz): «Überspringen». Die Beschleunigungs-Kalibrierung wird dann ungenauer, das Magnetometer bleibt gut."},
    {"id": "u2", "title": "Lage 7 von 7: auf dem Kopf, andere Schräge (optional)", "u": (-D, -D, -Z), "optional": True,
     "text": "Weiterhin auf dem Kopf, aber nach der gegenüberliegenden Seite schräg gekippt. Halten und langsam einmal herum drehen."},
]
POSE_NEED = 40       # Messwerte je Richtungssektor (8 Sektoren zu 45 Grad), bei 50/s etwa 0,8 s
POSE_TOL = 20.0      # Grad Abweichung der Neigung vom Ziel, in der noch gemessen wird
COUNTDOWN = 5.0      # Sekunden Vorlauf vor festen Aufnahmen

STEPS = [
    {"id": "link", "title": "1. Verbindung", "kind": "info",
     "text": "Beide Sensoren müssen Daten liefern: der Referenzsensor (WT9011) und das ESP32 im Boot (LSM9DS1) per Bluetooth. "
             "Reihenfolge: Boot-ESP einschalten (Test-Firmware test_imu), Bridge-ESP am PC anstecken, im Server mit der Bridge verbinden. "
             "Hier steht, was ankommt. Weiter geht es, wenn beides grün ist."},
    {"id": "still", "title": "2. Ruhig liegen", "kind": "record", "dur": 10, "phases": STILL_PHASES,
     "text": "Prüft die Rohdaten beider Sensoren in Ruhe: Beschleunigung ≈ 1 g, Gyro-Bias, Magnetfeld, Rauschen, Datenrate. "
             "Das Boot flach hinlegen, 10 s nichts anfassen."},
    {"id": "rotate", "title": "3. Drehen und Kippen (Kalibrierung)", "kind": "guided", "dur": None, "poses": POSES,
     "text": "Das Wichtigste: beide Sensoren werden aus dieser Aufnahme kalibriert (Magnetometer, Beschleunigung, Einbaulage). "
             "Du wirst durch 7 Lagen geführt. In jeder Lage drehst du das Boot langsam einmal herum (mindestens 10 s pro Umdrehung). "
             "Gemessen wird nur, wenn die Neigung stimmt; der Assistent geht erst weiter, wenn er in allen 8 Richtungen genug Daten hat, "
             "und jeden Schritt bestätigst du selber. Weg von Metall und Kabeln mit Strom."},
    {"id": "heading", "title": "4. Richtungstest", "kind": "record", "dur": 70, "phases": HEADING_PHASES, "needs_cal": True, "needs_north": True,
     "text": "Prüft die fertige Kalibrierung an einer neuen Aufnahme gegen die Referenz. Zuerst «Referenz auf Gyro-Modus stellen» (im 9-Achsen-Modus nutzt auch das Yaw der Referenz das gestörte Magnetfeld, dann ist sie keine Wahrheit). Dann den Bug in eine bekannte Richtung halten (Norden, oder entlang einer Strasse, deren Richtung du von der Karte "
             "kennst), diese Gradzahl eintragen (Norden = 0), «Richtung setzen», dann «Start» und flach im Uhrzeigersinn einmal ganz herum."},
    {"id": "tilt", "title": "5. Neigungstest", "kind": "record", "dur": 45, "phases": TILT_PHASES, "needs_cal": True,
     "text": "Prüft Roll und Pitch gegen die Referenz, so wie das Boot wirklich kippt."},
    {"id": "motor", "title": "6. Richtungstest mit Motor (optional)", "kind": "record", "dur": 70, "phases": MOTOR_PHASES, "needs_cal": True,
     "text": "Wie Schritt 4, aber mit laufendem Motor, SCHRAUBE AB. Der Motorstrom verschiebt das Magnetfeld; hier sieht man, wie stark."},
    {"id": "save", "title": "7. Ergebnis speichern", "kind": "save",
     "text": "Speichert die Kalibrierung als cal_lsm9ds1.json (im Ordner test_imu/tools) und zeigt die C++-Konstanten für die Firmware."},
]
STEP = {s["id"]: s for s in STEPS}


def _phase(phases, t):
    cur = phases[0][1] if phases else ""
    for start, txt in phases:
        if t >= start:
            cur = txt
    return cur


# ---------------------------------------------------------------------------------------------------------------
#  Assistent
# ---------------------------------------------------------------------------------------------------------------
class Assistant:
    def __init__(self):
        self.fusion = None
        self.latest = None
        self.facing = None
        self.save_settings = lambda: None
        self.valid_cal = lambda c: True
        self.mgk = 2000 / 32768
        self.res = {"acc": SENS_ACC[4], "gyro": SENS_GYRO[500], "mag": SENS_MAG[4]}   # g, °/s, gauss je Zähler (aus BOATCFG)
        self.cfg_text = ""
        self.lock = threading.Lock()
        self.boat_t = deque(maxlen=120)
        self.ref_t = deque(maxlen=120)
        self.boat_last = None
        self.link = {"wt": None, "boat": None, "t": 0.0}
        self.ref = {"roll": None, "pitch": None, "yaw": None, "mag_raw": None, "t_data": 0.0, "t_mag": 0.0}
        self.rec = None
        self.pose = None
        self.pose_cb = None        # Funktion(dict): Lage des Boots an die Browser senden (vom Server gesetzt)
        self.pose = None
        self.pf = {"u": None, "hf": None, "t": 0.0, "send": 0.0}
        self.ref_algo = None       # "6" = Referenz rechnet nur mit Gyro (Yaw ohne Magnetfeld), "9" = mit Magnetometer, None = unbekannt
        self.sim = False
        self.results = {}
        self.cal = None
        self.ref_cal_info = None
        self.log_lines = deque(maxlen=50)
        if CAL_FILE.exists():
            try:
                self.cal = json.loads(CAL_FILE.read_text())
            except (OSError, ValueError):
                self.cal = None

    def init(self, fusion, latest, facing, save_settings, valid_cal, mgk):
        self.fusion, self.latest, self.facing = fusion, latest, facing
        self.save_settings, self.valid_cal, self.mgk = save_settings, valid_cal, mgk

    # ---- Eingänge (vom Server) ----
    def on_boatcfg(self, text):
        self.cfg_text = text
        try:
            kv = dict(x.split("=") for x in text.split(","))
            self.res = {"acc": SENS_ACC[int(kv["accel_g"])], "gyro": SENS_GYRO[int(kv["gyro_dps"])], "mag": SENS_MAG[int(kv["mag_gauss"])]}
        except (ValueError, KeyError):
            pass

    def on_link(self, wt, boat):
        self.link = {"wt": bool(wt), "boat": bool(boat), "t": time.time()}

    def on_ref_data(self, d):
        now = time.time()
        self.ref.update(roll=d["roll"], pitch=d["pitch"], yaw=d["yaw"], t_data=now)
        self.ref_t.append(now)

    def on_ref_mag(self, m):
        self.ref.update(mag_raw=(m["x"], m["y"], m["z"]), t_mag=time.time())

    def _update_pose(self, now, v):
        """Lage des Boots live aus der gespeicherten Kalibrierung: Roll/Pitch aus der Beschleunigung, Kurs aus Gyro (kurzfristig) und
        Magnetometer (langsam nachgeführt)."""
        cal = self.cal
        if not cal or not self.pose_cb:
            return
        pf = self.pf
        a = (np.array(v[0:3]) - np.array(cal.get("acc_offset_g_chip_axes", [0, 0, 0]))) * np.array(cal.get("acc_scale_chip_axes", [1, 1, 1]))
        u = T.unit(a @ np.array(cal["acc_gyro_to_boat"]).T)
        pf["u"] = u if pf["u"] is None else T.unit(pf["u"] + 0.25 * (u - pf["u"]))      # leicht glätten
        mb = (np.array(v[6:9]) - np.array(cal["mag_offset_gauss"])) @ np.array(cal["mag_to_boat"]).T
        hm = float(T.heading_from(u, mb))
        if cal.get("heading_swing"):
            hm += float(T.swing_eval(cal["heading_swing"], hm))
        hm = (hm + cal.get("heading_offset_deg", 0.0)) % 360.0
        dt = min(max(now - pf["t"], 0.005), 0.1) if pf["t"] else 0.02
        pf["t"] = now
        gb = (np.array(v[3:6]) - np.array(cal.get("gyro_bias_dps_chip_axes", [0, 0, 0]))) @ np.array(cal["gyro_to_boat"]).T
        rate_cw = -float(gb @ u)                                   # Grad/s, im Uhrzeigersinn positiv
        if pf["hf"] is None:
            pf["hf"] = hm
        else:
            pf["hf"] = (pf["hf"] + rate_cw * dt) % 360.0
            pf["hf"] = (pf["hf"] + T.wrap180(hm - pf["hf"]) * dt / 4.0) % 360.0     # Magnetometer führt mit etwa 4 s Zeitkonstante nach
        if now - pf["send"] < 0.04:
            return
        pf["send"] = now
        up = pf["u"]
        msg = {"type": "boatpose", "u": [round(float(x), 4) for x in up], "heading": round(pf["hf"], 2), "heading_mag": round(hm, 2),
               "pitch": round(float(np.degrees(np.arcsin(np.clip(up[1], -1, 1)))), 2),          # Bug hoch = +
               "roll": round(float(-np.degrees(np.arcsin(np.clip(up[0], -1, 1)))), 2),          # Steuerbord unten = +
               "rate": round(rate_cw, 2), "swing": bool(cal.get("heading_swing")), "cal": cal.get("created")}
        r = self.ref
        if r["roll"] is not None:
            ur = T.up_from_roll_pitch(r["roll"], r["pitch"]).reshape(3) @ T.REF_TO_BOAT.T
            msg["ref"] = {"pitch": round(float(np.degrees(np.arcsin(np.clip(ur[1], -1, 1)))), 2),
                          "roll": round(float(-np.degrees(np.arcsin(np.clip(ur[0], -1, 1)))), 2)}
        self.pose_cb(msg)

    def on_boat(self, msg):
        now = time.time()
        raw = msg["raw"]
        a, g, mm = self.res["acc"], self.res["gyro"], self.res["mag"]
        v = (raw[0] * a, raw[1] * a, raw[2] * a, raw[3] * g, raw[4] * g, raw[5] * g, raw[6] * mm, raw[7] * mm, raw[8] * mm)
        self.boat_t.append(now)
        self._update_pose(now, v)
        self.boat_last = {"t": now, "seq": msg["seq"], "v": v, "new": msg["flags"] & 1}
        rec = self.rec
        if rec is None or rec.get("done"):
            return
        if now < rec["t0"]:
            return                                   # Vorlauf (Countdown)
        po = self.pose
        if rec["kind"] == "rotate":
            if po is None or po["phase"] != "measure":
                return
            u = self._cur_up()
            if u is None:
                return
            tgt = np.array(POSES[po["i"]]["u"])
            err = float(T.angle_deg(u, tgt))
            po["tilt_err"] = err
            if err > POSE_TOL:
                return
            sec = int(((self.ref["yaw"] or 0.0) % 360.0) // 45) % 8
            po["sectors"][sec] += 1
            if min(po["sectors"]) >= POSE_NEED:
                po["phase"] = "done"
        pkt = self.latest.get("pkt") if self.latest else None
        r = self.ref
        fresh = pkt is not None and now - pkt["t"] < 0.4
        nan = float("nan")
        if fresh:
            mag_mg = pkt.get("mag_mg")
            rm = mag_mg if (mag_mg and self.fusion.cal) else [nan] * 3
            refrow = (pkt["t"], pkt["heading"] if pkt["heading"] is not None else nan, pkt["roll"], pkt["pitch"], rm[0], rm[1], rm[2], self.facing[self.fusion.cfg["facing"]])
        else:
            refrow = (nan,) * 8
        row = (now, msg["ms"] * 1000.0, *v, float(msg["flags"] & 1), *refrow)
        extra = (*(r["mag_raw"] or (nan, nan, nan)), r["t_mag"], r["roll"] if r["roll"] is not None else nan,
                 r["pitch"] if r["pitch"] is not None else nan, r["yaw"] if r["yaw"] is not None else nan)
        with self.lock:
            rec["rows"].append(row)
            rec["extra"].append(extra)

    # ---- Aufnahme ----
    def start(self, kind):
        step = STEP.get(kind)
        if not step or step["kind"] not in ("record", "guided"):
            return {"error": "unbekannter Schritt"}
        if self.rec and not self.rec.get("done"):
            return {"error": "es läuft schon eine Aufnahme"}
        if not self.boat_t or time.time() - self.boat_t[-1] > 1.0:
            return {"error": "keine Daten vom Boot-ESP (Bluetooth verbunden?)"}
        if not self.ref_t or time.time() - self.ref_t[-1] > 1.0:
            return {"error": "keine Daten vom Referenzsensor"}
        if (step.get("needs_north") or kind == "motor") and self.ref_algo != "6" and not self.sim:
            return {"error": "erst «Referenz auf Gyro-Modus stellen» drücken: im 9-Achsen-Modus nutzt auch das Yaw der Referenz das (gestörte) Magnetfeld"}
        if step.get("needs_cal") and not self.cal:
            return {"error": "erst Schritt 3 (Drehen und Kippen) machen: es gibt noch keine Kalibrierung"}
        if step.get("needs_north") and not self.fusion.north_set:
            return {"error": "erst «Richtung setzen» drücken (Bug in bekannte Richtung halten)"}
        guided = step["kind"] == "guided"
        self.rec = {"kind": kind, "t0": time.time() + (0.0 if guided else COUNTDOWN), "dur": step["dur"], "rows": [], "extra": [], "done": False}
        if step.get("needs_north") or kind == "motor":
            # Wahrheit für den Richtungstest ist das relative Yaw des Referenzsensors ab «Richtung setzen» (Gyro, kurzfristig sehr genau),
            # nicht das Magnetometer-Nachführen der Fusion
            self.mag_restore = self.fusion.cfg["mag"]
            self.fusion.cfg["mag"] = "off"
        self.pose = {"i": 0, "phase": "wait", "sectors": [0] * 8, "tilt_err": None} if guided else None
        self.results.pop(kind, None)
        return {"ok": True}

    # ---- geführte Lagen (Schritt 3) ----
    def _cur_up(self):
        """Richtung 'oben' im Bootrahmen aus dem Beschleunigungssensor des Chips (Einbau wie erwartet: Chip-X vorne, Z oben).
        Das ist unabhängig vom Vorzeichen-Verhalten des Referenzsensors, und genau diesen Sensor wollen wir ja prüfen."""
        b = self.boat_last
        if not b or time.time() - b["t"] > 1.0:
            return None
        a = np.array(b["v"][0:3])
        n = np.linalg.norm(a)
        if n < 0.5 or n > 1.6:
            return None                          # nicht in Ruhe (Stoss, Fehler)
        return (a / n) @ T.LSM_TO_BOAT_EXPECTED.T

    def pose_action(self, action):
        rec, po = self.rec, self.pose
        if not rec or rec["kind"] != "rotate" or rec.get("done") or po is None:
            return {"error": "keine geführte Aufnahme aktiv"}
        n = len(POSES)
        if action == "ready" and po["phase"] == "wait":
            po.update(phase="measure", sectors=[0] * 8)
        elif action == "redo" and po["i"] < n:
            po.update(phase="wait", sectors=[0] * 8)
        elif action == "back" and po["i"] > 0:
            po.update(i=po["i"] - 1, phase="wait", sectors=[0] * 8)
        elif action == "next" and po["phase"] == "done":
            po.update(i=po["i"] + 1, phase="wait" if po["i"] + 1 < n else "finished", sectors=[0] * 8)
        elif action == "skip" and po["i"] < n and POSES[po["i"]]["optional"]:
            po.update(i=po["i"] + 1, phase="wait" if po["i"] + 1 < n else "finished", sectors=[0] * 8)
        elif action == "finish" and po["phase"] == "finished":
            rec["done"] = True
            rec["analyzing"] = True
            threading.Thread(target=self._finalize, args=(rec,), daemon=True).start()
        else:
            return {"error": "diese Aktion ist jetzt nicht möglich"}
        return {"ok": True}

    def stop(self):
        if self.rec and not self.rec.get("done"):
            self.rec["done"] = True
            self.rec["aborted"] = True
            self.pose = None
            self._restore_mag()
        return {"ok": True}

    def tick(self):
        """Regelmäßig aufrufen: beendet eine Aufnahme nach Ablauf und startet die Auswertung im Hintergrund."""
        rec = self.rec
        if rec and not rec["done"] and rec["dur"] and time.time() - rec["t0"] >= rec["dur"]:
            rec["done"] = True
            rec["analyzing"] = True
            threading.Thread(target=self._finalize, args=(rec,), daemon=True).start()

    # ---- Auswertung ----
    def _finalize(self, rec):
        kind = rec["kind"]
        lines = []
        log = lambda *a: lines.append(" ".join(str(x) for x in a))      # noqa: E731
        verdict, metrics = None, {}
        try:
            with self.lock:
                rows, extra = list(rec["rows"]), list(rec["extra"])
            if len(rows) < 50:
                raise RuntimeError("zu wenige Daten aufgenommen (%d Zeilen). Verbindung prüfen." % len(rows))
            d = T.from_rows(rows)
            ex = np.array(extra, dtype=float)
            if kind == "still":
                verdict, metrics = self._eval_still(d, log)
            elif kind == "rotate":
                verdict, metrics = self._eval_rotate(d, ex, log)
            elif kind in ("heading", "motor"):
                verdict, metrics = self._eval_heading(d, kind, log)
            elif kind == "tilt":
                verdict, metrics = self._eval_tilt(d, log)
        except Exception as e:                                                 # noqa: BLE001
            lines.append("FEHLER bei der Auswertung: %s" % e)
            verdict = "fail"
        self.results[kind] = {"text": "\n".join(lines), "verdict": verdict, "metrics": metrics, "n": len(rec["rows"])}
        self._save_report(kind, verdict, lines, rec)
        rec["analyzing"] = False
        self._restore_mag()

    def _restore_mag(self):
        m = getattr(self, "mag_restore", None)
        if m is not None and self.fusion:
            self.fusion.cfg["mag"] = m
        self.mag_restore = None

    def _save_report(self, kind, verdict, lines, rec):
        """Bericht und Rohdaten jeder Aufnahme in cube_server/reports/ ablegen (zum späteren Nachsehen und Neurechnen)."""
        try:
            REPORTS.mkdir(exist_ok=True)
            stamp = time.strftime("%Y%m%d-%H%M%S")
            (REPORTS / ("%s_%s.txt" % (stamp, kind))).write_text(
                "Schritt: %s\nErgebnis: %s\nZeilen: %d\n\n%s\n" % (kind, verdict, len(rec["rows"]), "\n".join(lines)), encoding="utf-8")
            if rec.get("extra"):                      # Rohwerte des Referenz-Magnetometers (zum späteren Neurechnen)
                np.savetxt(REPORTS / ("%s_%s_ref.csv" % (stamp, kind)), np.array(rec["extra"], dtype=float), delimiter=",",
                           header="refmx_raw,refmy_raw,refmz_raw,t_mag,ref_roll,ref_pitch,ref_yaw", comments="")
            if rec["rows"]:
                np.savetxt(REPORTS / ("%s_%s.csv" % (stamp, kind)), np.array(rec["rows"], dtype=float), delimiter=",",
                           header=",".join(T.COLS), comments="")
        except OSError:
            pass

    def _eval_still(self, d, log):
        A, G, M = T.accel(d), T.gyro(d), T.mag(d)
        t = d["t"]
        rate = (len(t) - 1) / max(t[-1] - t[0], 1e-3)
        na = np.linalg.norm(A, axis=1)
        nm = np.linalg.norm(M, axis=1)
        log("Boot (LSM9DS1): %.0f Zeilen/s" % rate)
        log("Beschleunigung |a| = %.4f g (Soll ≈ 1), Rauschen %s g" % (na.mean(), A.std(0).round(4)))
        log("Gyro-Bias %s °/s, Rauschen %s °/s" % (G.mean(0).round(2), G.std(0).round(3)))
        log("Magnetfeld |m| = %.3f G, Rauschen %s G" % (nm.mean(), M.std(0).round(4)))
        have = ~np.isnan(d["ref_roll"])
        verdict = "ok"
        if have.sum() > 20:
            log("Referenz: Roll %.1f°, Pitch %.1f° (sollte bei flacher Lage nahe 0 sein)" % (np.nanmean(d["ref_roll"]), np.nanmean(d["ref_pitch"])))
        else:
            log("WARNUNG: keine Referenz-Daten in dieser Aufnahme.")
            verdict = "warn"
        if rate < 40:
            log("WARNUNG: Datenrate vom Boot unter 40/s (Bluetooth überlastet oder Verbindung schlecht).")
            verdict = "warn"
        if abs(na.mean() - 1) > 0.06:
            log("WARNUNG: |a| weicht mehr als 6 % von 1 g ab (Skala/Nullpunkt, wird in Schritt 3 kalibriert).")
            verdict = "warn" if verdict == "ok" else verdict
        if np.abs(G.mean(0)).max() > 8:
            log("FEHLER: Gyro-Bias gross. Boot bewegt?")
            verdict = "fail"
        return verdict, {"rate": float(rate), "acc_norm": float(na.mean()), "gyro_bias": G.mean(0).tolist(), "mag_norm": float(nm.mean())}

    def _calibrate_ref(self, d, ex, log):
        """Magnetometer des Referenzsensors aus derselben Aufnahme kalibrieren und im Server übernehmen."""
        raw = ex[:, 0:3]
        tm = ex[:, 3]
        roll, pitch = ex[:, 4], ex[:, 5]
        ok = ~np.isnan(raw).any(1) & ~np.isnan(roll)
        # nur frische Magnet-Werte (jeder Wert nur einmal)
        _, first = np.unique(tm[ok], return_index=True)
        idx = np.where(ok)[0][first]
        if len(idx) < 150:
            log("Referenz-Kalibrierung übersprungen: zu wenige Magnet-Werte (%d)." % len(idx))
            return None
        R = raw[idx]
        b, W, r0, before, after = T.fit_mag(R, full=False)
        mc = (R - b) @ W.T
        # 'oben' im Rahmen des Referenzsensors: aus dem Beschleunigungssensor des Boots (unabhängig von den Vorzeichen der Euler-Winkel)
        u = T.unit(T.accel(d)[idx] @ T.LSM_TO_BOAT_EXPECTED.T) @ T.REF_TO_BOAT.T
        res, _ = T.align_mag(u, mc)
        s1, mean1, Pm = res[0]
        perm = [int(np.argmax(np.abs(Pm[i]))) for i in range(3)]
        sign = [int(Pm[i, perm[i]]) for i in range(3)]
        cal = {"off": [float(x) for x in b], "scale": [float(W[i, i]) for i in range(3)], "perm": perm, "sign": sign,
               "std": float(math.degrees(math.asin(min(1, s1)))), "ok": True}
        if not self.valid_cal(cal):
            log("Referenz-Kalibrierung ungültig, nicht übernommen.")
            return None
        self.fusion.cal = cal
        self.fusion.bref = None
        self.save_settings()
        log("Referenz-Magnetometer kalibriert: Feldstärke-Streuung vorher %.1f %%, nachher %.1f %%, Inklinations-Streuung %.2f°, Achsen %s/%s" %
            (before * 100, after * 100, cal["std"], perm, sign))
        self.ref_cal_info = cal
        return cal

    def _eval_rotate(self, d, ex, log):
        log("== Referenzsensor ==")
        rc = self._calibrate_ref(d, ex, log)
        if rc is not None:                       # kalibrierte Referenz-Magnetwerte für die Einbaulage nachtragen
            m = np.array([self.fusion.apply_cal(list(r)) for r in ex[:, 0:3]]) * self.mgk
            m[np.isnan(ex[:, 0:3]).any(1)] = np.nan
            d["ref_mx"], d["ref_my"], d["ref_mz"] = m[:, 0], m[:, 1], m[:, 2]
            # Kurs der Referenz in dieser Aufnahme: aus ihrem eben kalibrierten Magnetometer (der Kurs der laufenden Fusion
            # entstand mit der alten Kalibrierung und taugt hier nicht). Gilt bei jeder Neigung, nicht nur flach.
            u_b = T.unit(T.accel(d) @ T.LSM_TO_BOAT_EXPECTED.T)
            hb = T.heading_from(u_b, m @ T.REF_TO_BOAT.T)
            d["ref_heading"] = hb
            d["ref_face"] = np.full(len(hb), 180.0)
        log("")
        log("== LSM9DS1 im Boot ==")
        cal = T.analyze(d, verbose=False, log=log)
        self.cal = cal
        try:
            CAL_FILE.write_text(json.dumps(cal, indent=2))        # gleich ablegen: übersteht einen Neustart des Servers
        except OSError:
            pass
        q = cal["quality"]
        verdict = "ok"
        if cal["mag_sphere_error_pct"] > 3.0:
            verdict = "warn"
            log("")
            log("HINWEIS: Feldstärke-Abweichung über 3 %: mehr Lagen, weg von Metall, Aufnahme wiederholen.")
        if q.get("rotation_median_err_deg", 0) > 4:
            verdict = "warn"
        if cal["mag_sphere_error_pct"] > 8.0:
            verdict = "fail"
        return verdict, {"mag_sphere_error_pct": cal["mag_sphere_error_pct"], "rotation_median_err_deg": q.get("rotation_median_err_deg"),
                         "rotation_vs_expected_deg": q.get("rotation_vs_expected_deg"), "ref_cal": rc is not None}

    def _eval_heading(self, d, kind, log):
        base_cal = {k: v for k, v in self.cal.items() if k != "heading_swing"}     # erst ohne Deviationstabelle bewerten
        log("== Ohne Deviationstabelle ==")
        m = T.evaluate(base_cal, d, "heading", log)
        if not m.get("ok"):
            return "fail", m
        if kind == "heading":
            # Deviationstabelle (Kompass-Swing): der Fehler wiederholt sich von Fahrt zu Fahrt, ist also fest am Boot und lässt sich abziehen
            hd0, _, _, _ = T.apply_cal_arrays(base_cal, d)
            face = np.where(np.isnan(d["ref_face"]), 0.0, d["ref_face"])
            truth = T.gyro_truth(base_cal, d, hd0, (d["ref_heading"] + 180.0 - face) % 360.0, lambda *a: None)
            if truth is not None:
                c0, coef = T.fit_swing(hd0, truth, 2)
                cal2 = dict(base_cal)
                cal2["heading_swing"] = coef
                log("")
                log("== Mit Deviationstabelle (Ordnung 2; an dieser Aufnahme angepasst, daher etwas zu optimistisch) ==")
                m2 = T.evaluate(cal2, d, "heading", log)
                if m2.get("ok") and m2["std_deg"] < 0.85 * m["std_deg"]:
                    log("Deviationstabelle übernommen: Restfehler %.2f° statt %.2f°. Koeffizienten %s" % (m2["std_deg"], m["std_deg"], [round(x, 2) for x in coef]))
                    self.cal, m = cal2, m2
                else:
                    log("Deviationstabelle bringt keine klare Verbesserung, nicht übernommen.")
                    self.cal = base_cal
            else:
                self.cal = base_cal
        else:
            log("Mit der gespeicherten Kalibrierung (inkl. Deviationstabelle, falls vorhanden):")
            m = T.evaluate(self.cal, d, "heading", log)
        verdict = "ok" if m["std_deg"] < 2.0 else ("warn" if m["std_deg"] < 4.0 else "fail")
        if kind == "heading":
            self.cal["heading_offset_deg"] = m["offset_deg"]      # Richtung war hier gesetzt: das ist der gültige Versatz
            log("Heading-Versatz in die Kalibrierung übernommen: %+.1f°" % m["offset_deg"])
            try:
                CAL_FILE.write_text(json.dumps(self.cal, indent=2))
            except OSError:
                pass
        else:
            base = self.results.get("heading", {}).get("metrics", {})
            if base.get("ok"):
                log("Gegenüber dem Richtungstest ohne Motor: Versatz %+.1f° (Motorstrom), Streuung %.2f° statt %.2f°" %
                    (m["offset_deg"] - base["offset_deg"], m["std_deg"], base["std_deg"]))
                shift = abs(m["offset_deg"] - base["offset_deg"])
                verdict = "ok" if (shift < 3 and m["std_deg"] < 3) else ("warn" if shift < 8 else "fail")
        return verdict, m

    def _eval_tilt(self, d, log):
        m = T.evaluate(self.cal, d, "tilt", log)
        if not m.get("ok"):
            return "fail", m
        worst = max(m["roll_std_deg"], m["pitch_std_deg"])
        verdict = "ok" if worst < 2.0 else ("warn" if worst < 4.0 else "fail")
        span = max(m["roll_range"][1] - m["roll_range"][0], m["pitch_range"][1] - m["pitch_range"][0])
        if span < 25:
            log("HINWEIS: Es wurde nur wenig gekippt (Spanne %.0f°). Für eine sichere Aussage mehr kippen." % span)
            verdict = "warn" if verdict == "ok" else verdict
        return verdict, m

    # ---- Speichern ----
    def save(self):
        if not self.cal:
            return {"error": "keine Kalibrierung vorhanden"}
        try:
            CAL_FILE.write_text(json.dumps(self.cal, indent=2))
        except OSError as e:
            return {"error": "Speichern fehlgeschlagen: %s" % e}
        return {"ok": True, "file": str(CAL_FILE), "cpp": T.cpp_snippet(self.cal)}

    # ---- Status für die Webseite ----
    def state(self):
        now = time.time()

        def rate(dq):
            dq = [x for x in dq if now - x < 3.0]
            return (len(dq) - 1) / (dq[-1] - dq[0]) if len(dq) > 5 and dq[-1] > dq[0] else 0.0

        pkt = self.latest.get("pkt") if self.latest else None
        live = {"boat": None, "ref": None}
        if self.boat_last and now - self.boat_last["t"] < 2:
            v = self.boat_last["v"]
            live["boat"] = {"a": [round(x, 3) for x in v[0:3]], "g": [round(x, 2) for x in v[3:6]], "m": [round(x, 3) for x in v[6:9]]}
        if pkt and now - pkt["t"] < 2:
            live["ref"] = {"roll": pkt["roll"], "pitch": pkt["pitch"], "heading": pkt["heading"], "north_set": pkt["north_set"]}
        rec = None
        if self.rec:
            r = self.rec
            step = STEP[r["kind"]]
            el = time.time() - r["t0"]
            if r["dur"]:
                el = min(el, r["dur"])
            rec = {"kind": r["kind"], "elapsed": round(max(el, 0.0), 1), "countdown": round(max(-el, 0.0), 1), "dur": r["dur"], "done": r["done"],
                   "analyzing": bool(r.get("analyzing")), "n": len(r["rows"]),
                   "phase": _phase(step["phases"], el) if step.get("phases") else "", "aborted": bool(r.get("aborted"))}
            po = self.pose
            if po is not None:
                i = po["i"]
                cu = self._cur_up()
                rec["pose"] = {"i": i, "total": len(POSES), "phase": po["phase"], "sectors": po["sectors"], "need": POSE_NEED,
                               "tilt_err": None if po["tilt_err"] is None else round(po["tilt_err"], 1), "tol": POSE_TOL,
                               "cur_up": None if cu is None else [round(float(x), 3) for x in cu],
                               "yaw": self.ref["yaw"],
                               "title": POSES[i]["title"] if i < len(POSES) else "Alle Lagen gemessen",
                               "text": POSES[i]["text"] if i < len(POSES) else "Alle Lagen sind fertig. Auswerten drücken.",
                               "target_up": list(POSES[i]["u"]) if i < len(POSES) else None,
                               "optional": POSES[i]["optional"] if i < len(POSES) else False}
            if r["kind"] == "rotate" and len(r["rows"]) > 30:
                with self.lock:
                    M = np.array([row[8:11] for row in r["rows"][-4000:]])
                b = (M.max(0) + M.min(0)) / 2
                ok, cnt = T.coverage(M, b)
                rec["coverage"] = {"ok": ok, "cells": [{"s": list(k), "n": v} for k, v in cnt.items()],
                                   "span": [round(float(x), 2) for x in np.ptp(M, axis=0)]}
        return {"link": {"wt": self.link["wt"], "boat": self.link["boat"], "boat_rate": round(rate(self.boat_t), 1), "ref_rate": round(rate(self.ref_t), 1),
                         "boat_last_s": None if not self.boat_t else round(now - self.boat_t[-1], 1), "cfg": self.cfg_text},
                "live": live, "rec": rec, "results": self.results,
                "cal": None if not self.cal else {"mag_sphere_error_pct": self.cal.get("mag_sphere_error_pct"), "heading_offset_deg": self.cal.get("heading_offset_deg"),
                                                  "created": self.cal.get("created")},
                "ref_algo": self.ref_algo, "north_set": bool(self.fusion and self.fusion.north_set), "facing": self.fusion.cfg["facing"] if self.fusion else None,
                "ref_cal": bool(self.fusion and self.fusion.cal)}


assistant = Assistant()


# ---------------------------------------------------------------------------------------------------------------
#  Simulation (--sim): künstliches Boot und künstlicher Referenzsensor, folgt dem Ablauf des Assistenten
# ---------------------------------------------------------------------------------------------------------------
def _rot_zyx(yaw, pitch, roll):
    cz, sz, cy, sy, cx, sx = math.cos(yaw), math.sin(yaw), math.cos(pitch), math.sin(pitch), math.cos(roll), math.sin(roll)
    Rz = np.array([[cz, -sz, 0], [sz, cz, 0], [0, 0, 1]])
    Ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    Rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]])
    return Rz @ Ry @ Rx


def sim_reader(stop, g, emit, status, asst):
    asst.sim = True
    status(g, "Simulation: künstliches Boot und Referenzsensor", True)
    rng = np.random.default_rng(3)
    R_true = T.LSM_TO_BOAT_EXPECTED.copy()                                          # Chip-X vorne, Z oben, gegenüber dem Boot gespiegelt wie beim echten Chip
    ang = math.radians(3.0)
    R_true = np.array([[1, 0, 0], [0, math.cos(ang), -math.sin(ang)], [0, math.sin(ang), math.cos(ang)]]) @ R_true
    Pm = np.array([[0, -1, 0], [-1, 0, 0], [0, 0, -1.0]])
    Pm = Pm if round(np.linalg.det(Pm)) == 1 else -Pm
    S = np.diag([1.1, 0.94, 1.04])
    bias = np.array([0.12, -0.06, 0.2])
    acc_off, acc_scale = np.array([0.01, -0.02, 0.015]), np.array([1.02, 0.99, 1.03])
    ref_off, ref_scale = np.array([250.0, -180.0, 120.0]), np.array([1.1, 0.92, 1.0])
    dip = math.radians(63.0)
    Bw = 0.48 * np.array([0.0, math.cos(dip), -math.sin(dip)])
    north_err = math.radians(0.0)
    t0 = time.time()
    n = 0
    psi, roll, pitch = 0.4, 0.0, 0.0
    while not stop.is_set():
        now = time.time()
        rec = asst.rec
        kind, el = (rec["kind"], now - rec["t0"]) if rec and not rec.get("done") else (None, 0.0)
        # Bewegung nach Schritt
        if kind == "rotate":
            po = asst.pose
            ph = min(po["i"], 6) if po else 0
            targets = [(0, 0), (30, -30), (30, 30), (-30, -30), (-30, 30), (150, -30), (210, 30)]     # Roll, Pitch (Grad) des Boots
            tr, tp = targets[ph]
            roll += (math.radians(tr) - roll) * 0.05
            pitch += (math.radians(tp) - pitch) * 0.05
            psi = (psi + math.radians(45) * 0.02) % (2 * math.pi)
        elif kind in ("heading", "motor"):
            roll, pitch = 0.01 * math.sin(el), 0.015 * math.cos(el * 1.3)
            psi = (-math.radians(0.0) + 2 * math.pi * (el / 62.0)) % (2 * math.pi)
        elif kind == "tilt":
            roll = math.radians(20) * math.sin(el * 0.9) * (1 if el > 15 else 0.2)
            pitch = math.radians(20) * math.sin(el * 1.1) * (1 if el < 30 else 0.6)
        else:
            roll, pitch = 0.02, -0.01
        R = _rot_zyx(-psi, pitch, roll)                       # Boot -> Welt
        u_b = R.T @ np.array([0.0, 0.0, 1.0])
        m_b = R.T @ Bw
        if kind == "motor":
            m_b = m_b + np.array([0.02, -0.015, 0.0])            # Störfeld vom Motorstrom
        # Boot-LSM
        a_l = (R_true.T @ u_b) * acc_scale + acc_off + rng.normal(0, 0.002, 3)
        m_l = np.linalg.inv(S) @ (Pm.T @ (R_true.T @ m_b)) + bias + rng.normal(0, 0.002, 3)
        raw = [int(round(a_l[i] / asst.res["acc"])) for i in range(3)] + [int(round(rng.normal(0, 3))) + int(round((1.0 if i == 0 else -1.5 if i == 1 else 0.6) / asst.res["gyro"])) for i in range(3)] + \
              [int(round(m_l[i] / asst.res["mag"])) for i in range(3)]
        emit(g, {"type": "boat", "ms": int((now - t0) * 1000) & 0xFFFFFFF, "seq": n & 0xFF, "flags": 1, "raw": raw})
        # Referenz (WitMotion, USB-C vorne): Rahmen = diag(-1,-1,1) * Boot
        if n % 1 == 0:
            R_wt = R @ T.REF_TO_BOAT
            u_wt = R_wt[2, :]
            yaw_wt = math.degrees(math.atan2(R_wt[1, 0], R_wt[0, 0]))
            r_wt, p_wt = T.roll_pitch_from_up(u_wt)
            emit(g, {"type": "data", "ax": 0.0, "ay": 0.0, "az": 0.0, "gx": 0.0, "gy": 0.0, "gz": 0.0,
                     "roll": float(r_wt) + rng.normal(0, 0.1), "pitch": float(p_wt) + rng.normal(0, 0.1), "yaw": yaw_wt + math.degrees(north_err) + rng.normal(0, 0.2)})
        if n % 3 == 0:
            m_wt_counts = (T.REF_TO_BOAT @ m_b) * 1000.0 / asst.mgk
            rawm = m_wt_counts / ref_scale + ref_off + rng.normal(0, 3, 3)
            emit(g, {"type": "mag", "x": float(rawm[0]), "y": float(rawm[1]), "z": float(rawm[2])})
        if n % 25 == 0:
            emit(g, {"type": "link", "wt": 1, "boat": 1})
        n += 1
        stop.wait(max(0.0, 0.02 - (time.time() - now)))
