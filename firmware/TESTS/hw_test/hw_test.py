"""Hardware-Test mit der Test-Firmware MFOS_hwtest (firmware/firmware/src/HWTEST). SCHRAUBE AB.

Abschnitte (einzeln wählbar):
    ruder       Ruder-Servo (Mitte, links, rechts, Anschlag, Sauberkeit)
    motor       Motor/ESC mit höchstens 15 % Gas, Totmann (Schraube ab!)
    spannung    Spannung (INA226) gegen ein Multimeter am Akku, auch unter Last (Spannungsabfall)
    strom       Strom (INA226) gegen ein Multimeter als Amperemeter in Reihe (getrennt von der Spannung, weil du umstecken musst)
    temperatur  Temperaturen (NTC am ADS1115, BMP280) mit Offset gegen ein Referenzthermometer, Wasser-/Leck-Sensor
    led         die vier LEDs und die Lichtmodi 0 bis 5 der Hauptfirmware
    pumpe       Pumpe mit PWM (nur mit Wasser!)
    gps         GPS draussen: Fix, Satelliten, HDOP, Messrate (5 und 10 Hz), Baudrate

Aufruf (Standard: spannung, strom, temperatur, led, pumpe, gps; Ruder und Motor sind schon geprüft):
    python hw_test.py --port COM11
    python hw_test.py --port COM11 --nur gps              (z. B. draussen nur das GPS)
    python hw_test.py --port COM11 --ohne gps            (am Tisch alles ausser GPS)
    python hw_test.py --port COM11 --alle                (auch Ruder und Motor)
    python hw_test.py --list | --sim
Ergebnis in «ergebnisse»: hw_bericht_<Zeit>.txt/.json, hw_roh_<Zeit>.csv und, wenn du Referenzwerte eingegeben hast,
kalibrierung_sensoren.json und firmware/firmware/include/sensor_offsets.h (Offsets und Faktoren; die Hauptfirmware benutzt sie noch nicht).
Bitte die Datei hw_bericht_….txt weitergeben. Koordinaten werden NICHT gespeichert.
"""
import argparse
import csv
import datetime
import json
import math
import os
import re
import statistics
import sys
import threading
import time
from types import SimpleNamespace as NS

HERE = os.path.dirname(os.path.abspath(__file__))
OUT_DIR = os.path.join(HERE, "ergebnisse")
HEADER_OUT = os.path.normpath(os.path.join(HERE, "..", "..", "firmware", "include", "sensor_offsets.h"))
ALLE = ["ruder", "motor", "spannung", "strom", "temperatur", "led", "pumpe", "gps"]
STANDARD = ["spannung", "strom", "temperatur", "led", "pumpe", "gps"]
NUM = r"(nan|-nan|inf|-inf|-?[\d.]+)"
RX = {
    "HW": re.compile(r"HW,(\d+),([01]),(-?[\d.]+),(\d+),(-?[\d.]+),(\d+),([01]),([01]),(-?[\d.]+),(-?[\d.]+)\s*$"),
    "SN": re.compile(r"SN,(\d+)," + ",".join([NUM] * 9) + r"\s*$"),
    "ST": re.compile(r"ST,(\d+),([01]),(\d+),([01]),(-?[\d.]+),(-?[\d.]+)\s*$"),
    "GP": re.compile(r"GP,(\d+),(\d+),(\d+),(\d+),([01]),(-?\d+)," + ",".join([NUM] * 4) + r",(\d+)," + NUM + r",(\d+),(\d+)(?:,(\d{6}),(\d{6}))?\s*$"),
}


def fl(x):
    try:
        return float(x)
    except ValueError:
        return float("nan")


def parse(kind, m):
    v = m.groups()
    if kind == "HW":
        return NS(ms=int(v[0]), attached=int(v[1]), servo=float(v[2]), servo_us=int(v[3]), motor=float(v[4]), motor_us=int(v[5]), frei=int(v[6]), totmann=int(v[7]), vbus=float(v[8]), mA=float(v[9]))
    if kind == "SN":
        return NS(ms=int(v[0]), vbus=fl(v[1]), mA=fl(v[2]), mW=fl(v[3]), bmp_c=fl(v[4]), bmp_hpa=fl(v[5]), ntc_c=fl(v[6]), ntc_v=fl(v[7]), ntc_ohm=fl(v[8]), water_v=fl(v[9]))
    if kind == "ST":
        return NS(ms=int(v[0]), pca=int(v[1]), licht=int(v[2]), direkt=int(v[3]), pumpe=float(v[4]), led=float(v[5]))
    if kind == "GP":
        return NS(ms=int(v[0]), chars=int(v[1]), passed=int(v[2]), failed=int(v[3]), fix=int(v[4]), sats=int(v[5]), hdop=fl(v[6]), alt=fl(v[7]), speed=fl(v[8]), course=fl(v[9]),
                  age=int(v[10]), pos_s=fl(v[11]), baud=int(v[12]), rate=int(v[13]))
    return None


class Device(threading.Thread):
    def __init__(self):
        super().__init__(daemon=True)
        self.streams = {k: [] for k in RX}
        self.notes = []
        self.lock = threading.Lock()
        self.run_flag = True

    def feed(self, line):
        for kind, rx in RX.items():
            if line.startswith(kind + ","):
                m = rx.match(line)
                if m:
                    smp = parse(kind, m)
                    smp.t = time.time()
                    with self.lock:
                        self.streams[kind].append(smp)
                return
        if line.startswith("#"):
            with self.lock:
                self.notes.append((time.time(), line))


class SerialDevice(Device):
    def __init__(self, port, baud=115200):
        super().__init__()
        import serial
        self.ser = serial.Serial(port, baud, timeout=0.2)

    def send(self, text):
        self.ser.write((text + "\n").encode())
        self.ser.flush()

    def run(self):
        buf = b""
        while self.run_flag:
            try:
                chunk = self.ser.read(2048)
            except Exception:                                           # noqa: BLE001
                break
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                self.feed(line.decode("ascii", "replace").strip())

    def stop(self):
        self.run_flag = False
        try:
            self.send("stop")
        except Exception:                                               # noqa: BLE001
            pass
        time.sleep(0.2)
        try:
            self.ser.close()
        except Exception:                                               # noqa: BLE001
            pass


class SimDevice(Device):
    """Nachbildung der Firmware für einen Probelauf ohne Hardware."""

    def __init__(self):
        super().__init__()
        self.attached = 0
        self.servo = 50.0
        self.motor = 0.0
        self.frei = 0
        self.cmd_t = 0.0
        self.pca = 0
        self.licht = 0
        self.direkt = 0
        self.led = 0.0
        self.pumpe = 0.0
        self.pump_t = 0.0
        self.baud = 9600
        self.rate = 1
        self.t0 = time.time()
        self.ms = 0
        self.wet = False
        self.chars = 0
        self.passed = 0

    def send(self, text):
        s = text.strip().lower()
        try:
            if s == "attach":
                self.attached, self.servo, self.motor = 1, 50.0, 0.0
            elif s.startswith("servo ") and self.attached:
                self.servo = max(0.0, min(100.0, float(s[6:])))
            elif s == "unlock motor" and self.attached:
                self.frei = 1
            elif s.startswith("motor ") and self.attached and self.frei:
                self.motor = max(0.0, min(15.0, float(s[6:])))
                self.cmd_t = time.time()
            elif s == "stop":
                self.motor, self.frei, self.pumpe, self.led, self.licht, self.direkt = 0.0, 0, 0.0, 0.0, 0, 0
                if self.attached:
                    self.servo = 50.0
            elif s == "pca on":
                self.pca = 1
            elif s == "pca off":
                self.pca, self.pumpe, self.led = 0, 0.0, 0.0
            elif s.startswith("light ") and self.pca:
                self.licht, self.direkt = int(s[6:]), 0
            elif s.startswith("led ") and self.pca:
                self.direkt = 1
                self.led = float(s.split()[2])
            elif s.startswith("pump ") and self.pca:
                self.pumpe = float(s[5:])
                self.pump_t = time.time()
            elif s.startswith("gps rate "):
                self.rate = int(float(s[9:]))
            elif s.startswith("gps baud "):
                self.baud = int(s[9:])
            elif s == "gps reset":
                self.baud, self.rate = 9600, 1
        except ValueError:
            pass

    def run(self):
        n = 0
        while self.run_flag:
            time.sleep(0.1)
            self.ms += 100
            n += 1
            if self.motor > 0 and time.time() - self.cmd_t > 0.6:
                self.motor = 0.0
            if self.pumpe > 0 and time.time() - self.pump_t > 1.0:
                self.pumpe = 0.0
            mA = 270 + (40 if self.attached else 0) + self.motor * 25 + self.pumpe * 6 + (self.led * 3 if self.direkt else 0) + (60 if self.licht in (1,) else 0)
            hw = NS(t=time.time(), ms=self.ms, attached=self.attached, servo=self.servo, servo_us=int(1000 + self.servo * 10), motor=self.motor, motor_us=1000, frei=self.frei, totmann=1, vbus=11.9, mA=mA)
            with self.lock:
                self.streams["HW"].append(hw)
            if n % 5 == 0:
                sn = NS(t=time.time(), ms=self.ms, vbus=11.9, mA=mA, mW=mA * 11.9, bmp_c=24.2, bmp_hpa=962.0, ntc_c=22.4, ntc_v=1.5, ntc_ohm=95000.0, water_v=0.9 if self.wet else 0.01)
                st = NS(t=time.time(), ms=self.ms, pca=self.pca, licht=self.licht, direkt=self.direkt, pumpe=self.pumpe, led=self.led if self.direkt else 0.0)
                with self.lock:
                    self.streams["SN"].append(sn)
                    self.streams["ST"].append(st)
            if n % 10 == 0:
                el = time.time() - self.t0
                self.chars += 900 * self.rate
                self.passed += 6 * self.rate
                fix = 1 if el > 6 else 0
                gp = NS(t=time.time(), ms=self.ms, chars=self.chars, passed=self.passed, failed=0, fix=fix, sats=min(11, int(el)), hdop=1.2 if fix else -1.0, alt=440.0, speed=0.2, course=10.0,
                        age=200, pos_s=float(self.rate), baud=self.baud, rate=self.rate)
                with self.lock:
                    self.streams["GP"].append(gp)

    def stop(self):
        self.run_flag = False


# ---------------------------------------------------------------------------------------------
def say(t=""):
    print(t, flush=True)


def ask(prompt):
    try:
        return input(prompt).strip()
    except EOFError:
        return ""


def mean(v):
    v = [x for x in v if x is not None and not math.isnan(x)]
    return statistics.mean(v) if v else float("nan")


def sd(v):
    v = [x for x in v if x is not None and not math.isnan(x)]
    return statistics.pstdev(v) if len(v) > 1 else 0.0


def fmt(x, n=2):
    return "?" if x is None or (isinstance(x, float) and math.isnan(x)) else ("%.*f" % (n, x))


class Test:
    def __init__(self, dev, sim):
        self.dev, self.sim = dev, sim
        self.report = {"gestartet": datetime.datetime.now().isoformat(timespec="seconds"), "schritte": {}, "pruefungen": [], "antworten": {}, "kalibrierung": {}}

    def last(self, kind="HW"):
        with self.dev.lock:
            s = self.dev.streams[kind]
            return s[-1] if s else None

    def hold(self, seconds, cmd=None, refresh=None, expect=None, stream="HW", extra=6.0, show=True):
        """Sendet cmd (einmal, oder mit refresh alle refresh Sekunden), wartet auf ein Sample des Streams, für das expect(sample) gilt
        (Zustand von der Firmware bestätigt), und sammelt dann seconds lang Samples. Die Zeit läuft in Firmware-Millisekunden, nicht auf der
        PC-Uhr (der PC bekommt die Daten in Schüben). Gibt die Samples des Fensters zurück (leer, wenn der Zustand nie bestätigt wurde)."""
        with self.dev.lock:
            i = len(self.dev.streams[stream])
        if cmd and not refresh:
            self.dev.send(cmd)
        next_send = time.time() if (cmd and refresh) else None
        start_ms = None
        win = []
        deadline = time.time() + seconds + extra
        while time.time() < deadline:
            if next_send is not None and time.time() >= next_send:
                self.dev.send(cmd)
                next_send = time.time() + refresh
            with self.dev.lock:
                new = self.dev.streams[stream][i:]
                i = len(self.dev.streams[stream])
            for s in new:
                if start_ms is None:
                    if expect is not None and not expect(s):
                        continue
                    start_ms = s.ms
                win.append(s)
                if show:
                    print("\r   %3d s " % max(0, int(seconds - (s.ms - start_ms) / 1000.0) + 1), end="", flush=True)
            if start_ms is not None and win and (win[-1].ms - start_ms) >= seconds * 1000:
                break
            time.sleep(0.03)
        print("\r" + " " * 40 + "\r", end="", flush=True)
        return win

    def check(self, name, ok, detail):
        self.report["pruefungen"].append({"name": name, "ok": ok, "detail": detail})
        say("   [%s] %s: %s" % ({True: "OK     ", False: "FEHLER ", None: "OFFEN  "}[ok], name, detail))

    def frage(self, key, text, erlaubt):
        while True:
            a = ask("   %s [%s]: " % (text, "/".join(erlaubt))).lower()
            if a in erlaubt:
                self.report["antworten"][key] = a
                return a
            if a == "" and self.sim:
                self.report["antworten"][key] = erlaubt[0]
                return erlaubt[0]
            say("   Bitte eine dieser Antworten: " + ", ".join(erlaubt))

    def zahl(self, key, text):
        """Fragt nach einer Zahl (Komma oder Punkt). Enter = überspringen (None)."""
        while True:
            a = ask("   %s (Enter = überspringen): " % text).replace(",", ".").strip()
            if a == "":
                return None
            try:
                v = float(a)
                self.report["antworten"][key] = v
                return v
            except ValueError:
                say("   Bitte eine Zahl eingeben.")


# ---------------------------------------------------------------------------------------------
#  Abschnitte
# ---------------------------------------------------------------------------------------------
def abschnitt_start(T):
    R = T.report
    say("Schritt 0: Verbindung")
    t0 = time.time()
    while time.time() - t0 < 20 and T.last("HW") is None:
        time.sleep(0.2)
    if T.last("HW") is None:
        say("   FEHLER: Keine «HW,…»-Zeilen. Läuft die Firmware MFOS_hwtest auf diesem Port (nicht MFOS_Main)?")
        R["abbruch"] = "keine Daten"
        return False
    vorher = T.last("HW")
    w = T.hold(1.5, "stop", expect=lambda x: x.motor == 0 and x.frei == 0)
    ende = w[-1] if w else None
    war_aktiv = bool(vorher and vorher.attached)
    if war_aktiv:
        T.check("Startzustand der Firmware", None, "war schon aktiv (Rest eines früheren Laufs; das ESP startet beim Öffnen des Ports nicht neu). Für den Test des sicheren Starts das Boot kurz aus- und einschalten.")
    else:
        T.check("Firmware im sicheren Zustand", bool(ende) and ende.attached == 0 and ende.motor == 0, "attached=%s, Motor %s %%, motor_frei %s (erwartet 0, 0, 0)" % (ende.attached if ende else "?", ende.motor if ende else "?", ende.frei if ende else "?"))
    s = T.last("SN")
    if s:
        say("   Sensoren melden: Akku %.2f V, Strom %.0f mA" % (s.vbus, s.mA))
    return True


def abschnitt_ruder(T):
    R = T.report
    say("\n=== Ruder-Servo ===")
    say("   Gleich bekommt der Servo ein Signal und fährt in die MITTE. Schau auf das Ruder, vom HECK nach vorne gesehen (links = Backbord).")
    T.frage("start", "Bereit?", ["ja"])
    T.hold(2.5, "attach", expect=lambda x: x.attached == 1)
    a = T.frage("mitte", "Steht das Ruder in der MITTE (gerade)?", ["j", "n"])
    T.check("Ruder in der Mitte nach attach", a == "j", "Antwort %s" % a)
    mA_mid = mean([x.mA for x in T.hold(1.5, expect=lambda x: x.attached == 1)])
    out = {"strom_mitte_mA": mA_mid}
    for pct, name, erwartet in ((0, "0 % (ganz links)", "l"), (100, "100 % (ganz rechts)", "r")):
        say("\n   Ruder auf %s" % name)
        w = T.hold(2.5, "servo %d" % pct, expect=lambda x, p=pct: abs(x.servo - p) < 0.5)
        mA = mean([x.mA for x in (w[-15:] if len(w) > 15 else w)])
        a = T.frage("ruder_%d" % pct, "Wohin zeigt das Ruder-Blatt? l = links, r = rechts, m = bewegt sich nicht / mitte", ["l", "r", "m"])
        T.check("Ruder bei %s" % name, a == erwartet, "Antwort %s (erwartet %s)" % (a, erwartet))
        b = T.frage("brummen_%d" % pct, "Schlägt das Ruder mechanisch an oder brummt der Servo (Endanschlag)?", ["n", "j"])
        T.check("Kein Anschlag bei %s" % name, b == "n", "Antwort %s" % b)
        out[str(pct)] = {"strom_mA": mA, "antwort": a, "brummen": b}
    for pct in (0, 20, 40, 50, 60, 80, 100, 50):
        T.hold(1.0, "servo %d" % pct, expect=lambda x, p=pct: abs(x.servo - p) < 0.5)
    a = T.frage("sauber", "Lief das Ruder in allen Schritten sauber (kein Klemmen, Ruckeln, Brummen)?", ["j", "n"])
    T.check("Ruder läuft sauber", a == "j", "Antwort %s" % a)
    T.dev.send("servo 50")
    R["schritte"]["ruder"] = out


def abschnitt_motor(T):
    R = T.report
    say("\n=== Motor (ESC), SCHRAUBE AB ===")
    say("   Der Motor läuft gleich mit 5, 10 und 15 % Gas, je 3 s (Grenze in der Firmware).")
    ok = ask("   Ist die SCHRAUBE ABGENOMMEN und das Boot gesichert? Zum Starten SCHRAUBE AB eintippen: ")
    if ok != "SCHRAUBE AB" and not T.sim:
        T.check("Motor-Test", None, "nicht durchgeführt (Schraube-ab nicht bestätigt)")
        return
    if not (T.last("HW") and T.last("HW").attached):
        T.hold(2.0, "attach", expect=lambda x: x.attached == 1)
    w = T.hold(1.5, "unlock motor", expect=lambda x: x.frei == 1)
    s = w[-1] if w else T.last("HW")
    T.check("Motor freigegeben", bool(s) and s.frei == 1, "motor_frei = %s" % (s.frei if s else "?"))
    mA_idle = mean([x.mA for x in T.hold(1.5, expect=lambda x: x.frei == 1)])
    stufen = {}
    for pct in (5, 10, 15):
        say("\n   Gas %d %% für 3 s …" % pct)
        w = T.hold(3.0, "motor %d" % pct, refresh=0.2, expect=lambda x, p=pct: x.motor >= p - 0.5)
        if not w:
            T.check("Gas %d %% erreicht die Firmware" % pct, False, "die Firmware meldete nie Gas %d %%" % pct)
        mA = mean([x.mA for x in (w[len(w) // 3:] if len(w) > 6 else w)])
        stufen[pct] = {"strom_mA": mA, "delta_mA": mA - mA_idle}
        a = T.frage("motor_%d" % pct, "Hat sich der Motor gedreht? v = ja, vorwärts, r = ja, rückwärts, n = nein", ["v", "r", "n"])
        stufen[pct]["antwort"] = a
        T.hold(0.5, "motor 0", expect=lambda x: x.motor == 0)
        if a != "n":
            T.check("Motor bei %d %% Gas" % pct, a == "v", "Antwort %s" % ("vorwärts" if a == "v" else "rückwärts"))
            break
        T.check("Motor bei %d %% Gas" % pct, None, "keine Drehung")
    R["schritte"]["motor"] = {"strom_leerlauf_mA": mA_idle, "stufen": stufen}
    w = T.hold(1.0, "stop", expect=lambda x: x.motor == 0 and x.frei == 0)
    s = w[-1] if w else T.last("HW")
    T.check("Motor am Ende aus und gesperrt", bool(s) and s.motor == 0 and s.frei == 0, "Motor %s %%, frei %s" % (s.motor if s else "?", s.frei if s else "?"))


def abschnitt_spannung(T):
    R = T.report
    say("\n=== Spannung (INA226) gegen Multimeter ===")
    say("   Das Multimeter misst hier die SPANNUNG am Akku (Strommessung ist ein eigener Abschnitt, weil du dafür umstecken musst).")
    say("   Alles in Ruhe lassen (Motor und Pumpe aus), 10 s messen.")
    w = T.hold(10, stream="SN")
    v, i, p = [x.vbus for x in w], [x.mA for x in w], [x.mW for x in w]
    out = {"vbus_V": mean(v), "vbus_std": sd(v), "strom_mA": mean(i), "strom_std": sd(i), "leistung_mW": mean(p), "n": len(w)}
    say("   Spannung %s V (Streuung %s), Strom %s mA (Streuung %s), Leistung %s mW" % (fmt(out["vbus_V"], 3), fmt(out["vbus_std"], 3), fmt(out["strom_mA"], 0), fmt(out["strom_std"], 0), fmt(out["leistung_mW"], 0)))
    T.check("INA226 liefert Werte", bool(w) and not math.isnan(out["vbus_V"]), "%d Messwerte" % len(w))
    T.check("Spannung plausibel", 6.0 <= out["vbus_V"] <= 30.0 if not math.isnan(out["vbus_V"]) else False, "%s V" % fmt(out["vbus_V"], 2))
    say("\n   Abgleich der Spannung: Miss mit einem Multimeter die Spannung direkt am Akku (oder am selben Punkt wie der INA226).")
    ref = T.zahl("ref_spannung", "Multimeter-Spannung in V")
    if ref:
        scale = ref / out["vbus_V"]
        out["ref_spannung"] = ref
        out["vbus_faktor"] = scale
        gut = abs(scale - 1) <= 0.03
        T.check("Spannung gegen Multimeter", gut, "INA %.3f V, Multimeter %.3f V, Faktor %.4f (innerhalb 3 %% = gut)" % (out["vbus_V"], ref, scale))
        if gut:
            T.report["kalibrierung"]["VBUS_SCALE"] = scale
        else:
            say("   Der Unterschied ist zu gross für einen reinen Faktor. Wahrscheinlich liegt zwischen Akku und INA226 ein Spannungsabfall (Diode, Schalter, Stecker, Leitung).")
            say("   Der Test misst deshalb zusätzlich unter Last, um Festabfall und Widerstand zu trennen (alle LEDs an, etwa +700 mA).")
            a = T.frage("last_messen", "Unter Last messen?", ["j", "n"])
            if a == "j":
                w0 = T.hold(2.0, "pca on", stream="ST", expect=lambda x: x.pca == 1, show=False)
                if w0:
                    w1 = T.hold(1.5, "light 1", stream="ST", expect=lambda x: x.licht == 1 and x.direkt == 0, show=False)
                    wl = T.hold(8, stream="SN") if w1 else []
                    if wl:
                        v2, i2 = mean([x.vbus for x in wl]), mean([x.mA for x in wl])
                        say("   Unter Last: INA %.3f V bei %.0f mA. Miss JETZT die Spannung direkt am Akku mit dem Multimeter (LEDs sind an)." % (v2, i2))
                        ref2 = T.zahl("ref_spannung_last", "Multimeter-Spannung unter Last in V")
                        if ref2:
                            d1, d2 = ref - out["vbus_V"], ref2 - v2
                            i1 = out["strom_mA"]
                            c1 = (d2 - d1) / (i2 - i1) if abs(i2 - i1) > 100 else float("nan")
                            c0 = d1 - c1 * i1 if not math.isnan(c1) else float("nan")
                            out.update(last_V=v2, last_mA=i2, ref_last=ref2, abfall_fest_V=c0, abfall_ohm=c1 * 1000 if not math.isnan(c1) else None)
                            say("   Ergebnis: Festabfall %+.2f V, Widerstand %.2f Ohm (V_akku = V_ina + Festabfall + Widerstand * Strom)" % (c0, c1 * 1000))
                            if not math.isnan(c1):
                                T.report["kalibrierung"]["VBUS_OFFSET_V"] = c0
                                T.report["kalibrierung"]["VBUS_DROP_OHM"] = c1 * 1000
                            T.check("Spannungsabfall bestimmt", not math.isnan(c1), "Festabfall %+.2f V, Widerstand %.2f Ohm" % (c0, c1 * 1000))
                T.hold(1.0, "light 0", stream="ST", expect=lambda x: x.licht == 0, show=False)
    R["schritte"]["spannung"] = out


def abschnitt_strom(T):
    R = T.report
    say("\n=== Strom (INA226) gegen Messgerät ===")
    say("   Das Multimeter muss als AMPEREMETER in Reihe zwischen Akku und Boot hängen (Spannungsmessung ist ein eigener Abschnitt).")
    say("   Alles in Ruhe lassen (Motor und Pumpe aus), 10 s messen.")
    w = T.hold(10, stream="SN")
    i, p = [x.mA for x in w], [x.mW for x in w]
    out = {"strom_mA": mean(i), "strom_std": sd(i), "leistung_mW": mean(p), "n": len(w)}
    say("   Strom %s mA (Streuung %s)" % (fmt(out["strom_mA"], 0), fmt(out["strom_std"], 0)))
    T.check("INA226 liefert Strom", bool(w) and not math.isnan(out["strom_mA"]), "%d Messwerte" % len(w))
    T.check("Strom im Stand plausibel", 50 <= out["strom_mA"] <= 800 if not math.isnan(out["strom_mA"]) else False, "%s mA (erwartet etwa 270 bis 300 mA, nur ESP und Sensoren)" % fmt(out["strom_mA"], 0))
    say("\n   Lies am Multimeter den Strom ab, während der Test misst (Enter = überspringen).")
    refi = T.zahl("ref_strom", "Referenzstrom in mA")
    if refi:
        scale = refi / out["strom_mA"]
        out["ref_strom"] = refi
        out["strom_faktor"] = scale
        if abs(scale - 1) <= 0.10:
            T.report["kalibrierung"]["CURRENT_SCALE"] = scale
        T.check("Strom gegen Messgerät", abs(scale - 1) <= 0.05, "INA %.0f mA, Referenz %.0f mA, Faktor %.4f (innerhalb 5 %% = gut)" % (out["strom_mA"], refi, scale))
    R["schritte"]["strom"] = out


def abschnitt_temperatur(T):
    R = T.report
    say("\n=== Temperaturen (NTC am ADS1115, BMP280) und Wasser-Sensor ===")
    say("   Boot ruhig, alles aus, 15 s messen.")
    w = T.hold(15, stream="SN")
    ntc, bmp, hpa = [x.ntc_c for x in w], [x.bmp_c for x in w], [x.bmp_hpa for x in w]
    out = {"ntc_c": mean(ntc), "ntc_std": sd(ntc), "ntc_v": mean([x.ntc_v for x in w]), "ntc_ohm": mean([x.ntc_ohm for x in w]), "bmp_c": mean(bmp), "bmp_std": sd(bmp), "druck_hpa": mean(hpa), "n": len(w)}
    say("   NTC %s °C (%s V, %s Ohm), BMP280 %s °C, Druck %s hPa" % (fmt(out["ntc_c"]), fmt(out["ntc_v"], 3), fmt(out["ntc_ohm"], 0), fmt(out["bmp_c"]), fmt(out["druck_hpa"], 1)))
    T.check("NTC liefert einen Wert", not math.isnan(out["ntc_c"]), "%s °C" % fmt(out["ntc_c"]) + ("" if not math.isnan(out["ntc_c"]) else "   (NaN: NTC nicht angeschlossen oder Spannungsteiler falsch)"))
    if not math.isnan(out["ntc_c"]):
        T.check("NTC plausibel", -10 <= out["ntc_c"] <= 70, "%s °C" % fmt(out["ntc_c"]))
    T.check("BMP280 liefert einen Wert", not math.isnan(out["bmp_c"]), "%s °C" % fmt(out["bmp_c"]))
    if not (math.isnan(out["ntc_c"]) or math.isnan(out["bmp_c"])):
        T.check("NTC und BMP280 liegen nahe beieinander", abs(out["ntc_c"] - out["bmp_c"]) <= 5, "Unterschied %.1f °C (beide messen an verschiedenen Orten, bis 5 °C ist normal)" % (out["ntc_c"] - out["bmp_c"]))
    say("\n   Abgleich: Lege ein Referenzthermometer neben den jeweiligen Sensor und warte, bis sich alles angeglichen hat (einige Minuten).")
    r1 = T.zahl("ref_ntc", "Referenztemperatur am NTC in °C")
    if r1 is not None and not math.isnan(out["ntc_c"]):
        off = r1 - out["ntc_c"]
        out["ref_ntc"], out["ntc_offset"] = r1, off
        T.report["kalibrierung"]["TEMP_NTC_OFFSET_C"] = off
        T.check("NTC gegen Referenz", abs(off) <= 3, "Offset %+.2f °C (zu addieren)" % off)
    r2 = T.zahl("ref_bmp", "Referenztemperatur am BMP280 in °C")
    if r2 is not None and not math.isnan(out["bmp_c"]):
        off = r2 - out["bmp_c"]
        out["ref_bmp"], out["bmp_offset"] = r2, off
        T.report["kalibrierung"]["TEMP_BMP_OFFSET_C"] = off
        T.check("BMP280 gegen Referenz", abs(off) <= 3, "Offset %+.2f °C (zu addieren)" % off)

    say("\n   Wasser-/Leck-Sensor: erst TROCKEN (8 s), dann nass.")
    dry = T.hold(8, stream="SN")
    out["wasser_trocken_V"] = mean([x.water_v for x in dry])
    say("   Trocken: %s V" % fmt(out["wasser_trocken_V"], 3))
    ask("   Jetzt den Sensor NASS machen (Finger anfeuchten, Tropfen Wasser auf die Kontakte), dann Enter … ")
    if T.sim:
        T.dev.wet = True
    wet = T.hold(8, stream="SN")
    out["wasser_nass_V"] = mean([x.water_v for x in wet])
    out["wasser_nass_max_V"] = max([x.water_v for x in wet], default=float("nan"))
    say("   Nass: %s V (Maximum %s V). Bitte den Sensor wieder abtrocknen." % (fmt(out["wasser_nass_V"], 3), fmt(out["wasser_nass_max_V"], 3)))
    d = out["wasser_nass_V"] - out["wasser_trocken_V"]
    T.check("Wasser-Sensor reagiert", abs(d) >= 0.2, "Änderung %+.3f V (Firmware erwartet «nass» bei über 1,0 V; Richtung steigt: %s)" % (d, "ja" if d > 0 else "nein, sie fällt: Richtung in ADS1115::isWaterDetected() umdrehen"))
    out["schwelle_vorschlag_V"] = (out["wasser_trocken_V"] + out["wasser_nass_V"]) / 2
    T.report["kalibrierung"]["WATER_THRESHOLD_V"] = out["schwelle_vorschlag_V"]
    if T.sim:
        T.dev.wet = False
    R["schritte"]["temperatur"] = out


def strom_nach(T, cmd, st_expect, sek=2.5, refresh=None):
    """Sendet cmd, wartet bis die Firmware den Zustand im ST-Strom bestätigt, und mittelt dann den Strom (SN) über sek Sekunden."""
    w0 = T.hold(1.5, cmd, refresh=refresh, stream="ST", expect=st_expect, show=False)
    if not w0:
        return float("nan")
    w = T.hold(sek, cmd if refresh else None, refresh=refresh, stream="SN")
    return mean([x.mA for x in (w[len(w) // 3:] if len(w) > 4 else w)])


def abschnitt_led(T):
    R = T.report
    say("\n=== LEDs und Lichtmodi ===")
    say("   Die Ausgänge des PCA9685 werden freigegeben. Schau auf die Positionslichter und Blitzlichter.")
    T.frage("led_start", "Bereit?", ["ja"])
    w = T.hold(2.0, "pca on", stream="ST", expect=lambda x: x.pca == 1)
    T.check("PCA9685 antwortet", bool(w), "freigegeben" if w else "keine Rückmeldung (Chip nicht gefunden? I2C Bus 2)")
    if not w:
        return
    base = strom_nach(T, "light 0", lambda x: x.pca == 1 and x.licht == 0 and x.direkt == 0)
    out = {"strom_aus_mA": base, "leds": {}, "modi": {}}
    namen = (("red", "ROT (Backbord, links)", "r"), ("green", "GRÜN (Steuerbord, rechts)", "g"), ("w1", "WEISS 1", "w"), ("w2", "WEISS 2", "w"))
    for key, name, erwartet in namen:
        say("\n   LED %s auf 100 %% …" % name)
        mA = strom_nach(T, "led %s 100" % key, lambda x, k=key: x.direkt == 1 and abs(x.led - 100) < 0.5)
        a = T.frage("led_%s" % key, "Welche LED leuchtet? r = rot, g = grün, w = weiss, n = keine, m = mehrere", ["r", "g", "w", "n", "m"])
        T.check("LED %s leuchtet richtig" % name, a == erwartet, "Antwort %s (erwartet %s)" % (a, erwartet))
        ort = ask("   Wo sitzt sie am Boot? (kurz, z. B. «Bug links»; Enter = nichts): ")
        T.report["antworten"]["ort_%s" % key] = ort
        # Dimmen
        schritte = []
        for pct in (10, 50, 100):
            schritte.append(strom_nach(T, "led %s %d" % (key, pct), lambda x, p=pct: x.direkt == 1 and abs(x.led - p) < 0.5, sek=1.5))
        d = T.frage("dimmen_%s" % key, "Wurde sie in den Stufen 10, 50, 100 % deutlich heller?", ["j", "n"])
        T.check("LED %s lässt sich dimmen" % name, d == "j", "Strom %s mA (10/50/100 %%)" % "/".join(fmt(x, 0) for x in schritte))
        out["leds"][key] = {"antwort": a, "ort": ort, "strom_100_mA": mA, "delta_100_mA": mA - base, "dimmen": d, "strom_stufen_mA": schritte}
        T.hold(0.5, "led %s 0" % key, stream="ST", expect=lambda x: x.direkt == 1 and x.led == 0, show=False)
    say("\n   Jetzt die Lichtmodi der Hauptfirmware, je 6 s.")
    beschr = {0: "alle aus", 1: "alle an", 2: "Position: rot links, grün rechts", 3: "Position (rot, grün) und weisser Doppelblitz", 4: "nur weisser Doppelblitz", 5: "alle zusammen langsam blinken (je 0,5 s)"}
    for m in range(6):
        say("\n   Modus %d: soll sein: %s" % (m, beschr[m]))
        T.hold(6, "light %d" % m, stream="ST", expect=lambda x, mm=m: x.licht == mm and x.direkt == 0)
        a = T.frage("modus_%d" % m, "Stimmt das mit der Beschreibung überein?", ["j", "n"])
        T.check("Lichtmodus %d (%s)" % (m, beschr[m]), a == "j", "Antwort %s" % a)
        out["modi"][m] = a
    T.hold(1.0, "light 0", stream="ST", expect=lambda x: x.licht == 0)
    R["schritte"]["led"] = out


def abschnitt_pumpe(T):
    R = T.report
    say("\n=== Pumpe mit PWM ===")
    say("   Die Pumpe darf NICHT trocken laufen. Sie muss im Wasser stehen oder angeschlossen sein, mit Wasser im Schlauch.")
    ok = ask("   Ist Wasser an der Pumpe? Zum Starten WASSER eintippen: ")
    if ok != "WASSER" and not T.sim:
        T.check("Pumpentest", None, "nicht durchgeführt (Wasser nicht bestätigt)")
        return
    w = T.hold(2.0, "pca on", stream="ST", expect=lambda x: x.pca == 1)
    if not w:
        T.check("PCA9685 antwortet", False, "keine Rückmeldung")
        return
    base = strom_nach(T, "light 0", lambda x: x.pca == 1 and x.licht == 0 and x.direkt == 0)
    out = {"strom_aus_mA": base, "stufen": {}}
    stufen = (10, 20, 30, 40, 50, 60, 70, 80, 90, 100)
    say("   Jede Stufe läuft 3 s, dazwischen steht die Pumpe 1 s (die Firmware begrenzt einen Lauf auf 30 s am Stück). Merke dir, ab welcher Stufe Wasser kommt.")
    for pct in stufen:
        say("\n   Pumpe %d %% …" % pct)
        w0 = T.hold(1.5, "pump %d" % pct, refresh=0.25, stream="ST", expect=lambda x, p=pct: abs(x.pumpe - p) < 1, show=False)
        w = T.hold(3.0, "pump %d" % pct, refresh=0.25, stream="SN") if w0 else []
        mA = mean([x.mA for x in (w[len(w) // 3:] if len(w) > 4 else w)])
        out["stufen"][pct] = {"strom_mA": mA, "delta_mA": mA - base, "messwerte": len(w)}
        say("   Strom %.0f mA (%+.0f mA gegenüber aus)" % (mA, mA - base))
        if not w:
            T.check("Pumpe %d %% erreicht die Firmware" % pct, False, "die Firmware meldete die Stufe nie")
        T.hold(1.0, "pump 0", stream="ST", expect=lambda x: x.pumpe == 0, show=False)
    T.hold(1.0, "pump 0", stream="ST", expect=lambda x: x.pumpe == 0)
    a = T.frage("pumpe_ab", "Ab welcher Stufe hat die Pumpe Wasser gefördert (hörbar/sichtbar)? 10, 20 … 100 oder 0 = nie", ["10", "20", "30", "40", "50", "60", "70", "80", "90", "100", "0"])
    out["foerdert_ab_pct"] = int(a)
    T.check("Pumpe fördert", a != "0", "ab %s %%" % a if a != "0" else "nie")
    d = T.frage("pumpe_drehzahl", "Ändert sich die Drehzahl hörbar mit der Stufe (PWM wirkt)?", ["j", "n"])
    T.check("PWM wirkt auf die Pumpe", d == "j", "Antwort %s" % d)
    steigt = [out["stufen"][p]["delta_mA"] for p in stufen if p in out["stufen"] and not math.isnan(out["stufen"][p]["delta_mA"])]
    T.check("Strom steigt mit der Stufe", len(steigt) >= 2 and steigt[-1] > steigt[0] + 10, "Zuwachs je Stufe: %s mA (die Pumpe läuft erst ab einer Mindeststufe an, vorher steigt der Strom kaum)" % ", ".join("%+.0f" % x for x in steigt))
    R["schritte"]["pumpe"] = out


def abschnitt_gps(T):
    R = T.report
    say("\n=== GPS (M8N), draussen mit freier Sicht zum Himmel ===")
    say("   Das Boot ruhig hinstellen (nicht bewegen). Der Test wartet bis zu 5 Minuten auf den ersten Fix. Koordinaten werden nicht gespeichert.")
    T.frage("gps_start", "Bist du draussen und bereit?", ["ja"])
    t_start_ms = None
    first_fix_s = None
    t0 = time.time()
    last = None
    ok_chars = False
    while time.time() - t0 < 300:
        s = T.last("GP")
        if s:
            last = s
            if t_start_ms is None:
                t_start_ms = s.ms
            print("\r   %3d s   Zeichen %-8d Sätze %-5d Prüfsummenfehler %-3d  Fix %d  Satelliten %2d  HDOP %s " % (int((s.ms - t_start_ms) / 1000), s.chars, s.passed, s.failed, s.fix, s.sats, fmt(s.hdop, 1)), end="", flush=True)
            if s.fix:
                first_fix_s = (s.ms - t_start_ms) / 1000.0
                break
        time.sleep(0.5)
    print()
    if last is None:
        T.check("GPS-Daten kommen an", False, "keine «GP,…»-Zeilen")
        return
    T.check("GPS sendet Zeichen", last.chars > 0, "%d Zeichen, %d gültige Sätze, %d Prüfsummenfehler" % (last.chars, last.passed, last.failed) + ("" if last.chars > 0 else "   (keine Zeichen: Verdrahtung RX/TX, Spannung, Baudrate 9600?)"))
    if first_fix_s is None:
        T.check("GPS-Fix", False, "kein Fix in 300 s, Satelliten %d, HDOP %s" % (last.sats, fmt(last.hdop, 1)))
        R["schritte"]["gps"] = {"chars": last.chars, "passed": last.passed, "failed": last.failed, "sats": last.sats, "fix": 0}
        return
    T.check("GPS-Fix", True, "nach %.0f s (kein Kaltstart-Mass, wenn das Modul schon warm war)" % first_fix_s)
    out = {"zeit_bis_fix_s": first_fix_s}

    def messen(sekunden, label):
        w = T.hold(sekunden, stream="GP", show=True)
        if not w:
            return None
        res = {"pos_pro_s": mean([x.pos_s for x in w]), "saetze_pro_s": (w[-1].passed - w[0].passed) / max(1e-3, (w[-1].ms - w[0].ms) / 1000.0), "zeichen_pro_s": (w[-1].chars - w[0].chars) / max(1e-3, (w[-1].ms - w[0].ms) / 1000.0),
               "pruefsummenfehler": w[-1].failed - w[0].failed, "sats_mittel": mean([x.sats for x in w]), "sats_min": min(x.sats for x in w), "hdop_mittel": mean([x.hdop for x in w if x.hdop > 0]),
               "hdop_max": max([x.hdop for x in w if x.hdop > 0], default=float("nan")), "fix_anteil": mean([x.fix for x in w]), "tempo_kmh_mittel": mean([x.speed for x in w]), "tempo_kmh_max": max([x.speed for x in w if not math.isnan(x.speed)], default=float("nan")),
               "hoehe_m": mean([x.alt for x in w]), "alter_ms_max": max(x.age for x in w), "baud": w[-1].baud, "rate": w[-1].rate}
        say("   %s: %.1f Positionen/s, %.1f Sätze/s, %.0f Zeichen/s, Prüfsummenfehler %d, Satelliten %.1f (min %d), HDOP %s (max %s)" % (label, res["pos_pro_s"], res["saetze_pro_s"], res["zeichen_pro_s"], res["pruefsummenfehler"], res["sats_mittel"], res["sats_min"], fmt(res["hdop_mittel"], 1), fmt(res["hdop_max"], 1)))
        return res

    say("\n   Messung 1: Auslieferungszustand (9600 Baud, 1 Hz), 20 s")
    a = messen(20, "9600/1 Hz")
    out["standard"] = a
    if a:
        T.check("Satelliten", a["sats_min"] >= 5, "Mittel %.1f, kleinste Zahl %d (ab 5 brauchbar, besser ab 8)" % (a["sats_mittel"], a["sats_min"]))
        T.check("HDOP", a["hdop_max"] < 2.5, "Mittel %s, schlechtester %s (unter 2 sehr gut, unter 5 brauchbar)" % (fmt(a["hdop_mittel"], 1), fmt(a["hdop_max"], 1)))
        T.check("1 Position pro Sekunde", 0.8 <= a["pos_pro_s"] <= 1.3, "%.1f Positionen/s (die Firmware zählt Aenderungen der Fixzeit, nicht Sätze)" % a["pos_pro_s"])
        T.check("Keine Prüfsummenfehler bei 9600 Baud", a["pruefsummenfehler"] == 0, "%d Fehler in 20 s" % a["pruefsummenfehler"])
        T.check("Ruhiges Boot meldet kein Tempo", a["tempo_kmh_max"] < 2.0 if not math.isnan(a["tempo_kmh_max"]) else None, "Höchstwert %s km/h, Mittel %s km/h (Boot steht; GPS-Tempo im Stand rauscht, unter etwa 3 bis 5 km/h nicht für den Kurs benutzen)" % (fmt(a["tempo_kmh_max"], 1), fmt(a["tempo_kmh_mittel"], 1)))
    say("\n   Messung 2: 38400 Baud und 5 Hz. (Das gilt nur bis zum Neustart; am Ende stellt der Test alles zurück.)")
    T.dev.send("gps baud 38400")
    time.sleep(1.5)
    w = T.hold(3.0, stream="GP")
    wachst = bool(w) and w[-1].chars > w[0].chars and w[-1].baud == 38400
    T.check("Umschalten auf 38400 Baud", wachst, "Zeichen kommen weiter an" if wachst else "keine Zeichen nach dem Umschalten: stelle auf 9600 zurück")
    if not wachst:
        T.dev.send("gps baud 9600")
        time.sleep(1.5)
        R["schritte"]["gps"] = out
        return
    T.dev.send("gps rate 5")
    time.sleep(1.5)
    b = messen(20, "38400/5 Hz")
    out["5hz"] = b
    if b:
        T.check("5 Hz erreicht", b["pos_pro_s"] >= 4.0, "%.1f Positionen/s (erwartet etwa 5)" % b["pos_pro_s"])
        T.check("Keine Prüfsummenfehler bei 5 Hz", b["pruefsummenfehler"] == 0, "%d Fehler in 20 s (Fehler = Pufferüberlauf oder zu wenig Baudrate)" % b["pruefsummenfehler"])
    say("\n   Messung 3: 38400 Baud und 10 Hz")
    T.dev.send("gps rate 10")
    time.sleep(1.5)
    c = messen(20, "38400/10 Hz")
    out["10hz"] = c
    if c:
        T.check("10 Hz erreicht", c["pos_pro_s"] >= 8.0, "%.1f Positionen/s (erwartet etwa 10; bei weniger: Satz-Auswahl des Moduls reduzieren oder 115200 Baud)" % c["pos_pro_s"])
        T.check("Keine Prüfsummenfehler bei 10 Hz", c["pruefsummenfehler"] == 0, "%d Fehler in 20 s" % c["pruefsummenfehler"])
    say("\n   Messung 4: 38400 Baud, 10 Hz, nur GGA und RMC, Fahrzeugmodell «See» (weniger Last, weniger Rauschen im Stand)")
    T.dev.send("gps nmea min")
    T.dev.send("gps model sea")
    time.sleep(1.5)
    d = messen(20, "10 Hz, GGA+RMC, See")
    out["10hz_min_see"] = d
    if d:
        T.check("10 Hz mit wenig Sätzen", d["pos_pro_s"] >= 8.0, "%.1f Positionen/s, %.0f Zeichen/s (Grenze der Leitung bei 38400 Baud: etwa 3840)" % (d["pos_pro_s"], d["zeichen_pro_s"]))
        T.check("Ruhiges Boot im Modell See", d["tempo_kmh_max"] < 2.0 if not math.isnan(d["tempo_kmh_max"]) else None, "Höchstwert %s km/h, Mittel %s km/h (Boot steht; zum Vergleich ohne Modell: %s km/h Höchstwert)" % (fmt(d["tempo_kmh_max"], 1), fmt(d["tempo_kmh_mittel"], 1), fmt(out["10hz"]["tempo_kmh_max"], 1) if out.get("10hz") else "?"))
    say("\n   Zurück in den Auslieferungszustand …")
    T.dev.send("gps reset")
    time.sleep(2.0)
    w = T.hold(3.0, stream="GP")
    ok = bool(w) and w[-1].baud == 9600 and w[-1].rate == 1 and w[-1].chars > w[0].chars
    T.check("GPS wieder bei 9600 Baud und 1 Hz", ok, "Zeichen kommen an" if ok else "keine Zeichen: Boot aus- und einschalten, dann das Modul neu prüfen")
    R["schritte"]["gps"] = out


ABSCHNITTE = {"ruder": abschnitt_ruder, "motor": abschnitt_motor, "spannung": abschnitt_spannung, "strom": abschnitt_strom, "temperatur": abschnitt_temperatur, "led": abschnitt_led, "pumpe": abschnitt_pumpe, "gps": abschnitt_gps}


# ---------------------------------------------------------------------------------------------
def write_header(kal):
    """Schreibt die Offsets als C++-Kopfdatei (Standardwerte für nicht gemessene Grössen)."""
    d = {"TEMP_NTC_OFFSET_C": 0.0, "TEMP_BMP_OFFSET_C": 0.0, "VBUS_SCALE": 1.0, "VBUS_OFFSET_V": 0.0, "VBUS_DROP_OHM": 0.0, "CURRENT_SCALE": 1.0, "WATER_THRESHOLD_V": 1.0}
    d.update(kal)
    zeilen = [
        "// ERZEUGT von firmware/TESTS/hw_test/hw_test.py (%s). Nicht von Hand ändern: Test neu laufen lassen." % datetime.datetime.now().strftime("%Y-%m-%d %H:%M"),
        "// Offsets und Faktoren aus dem Abgleich gegen Referenzgeräte. Die Hauptfirmware wendet sie noch NICHT an.",
        "// Gebrauch: Temperatur = gemessen + OFFSET; Akkuspannung = V_ina * VBUS_SCALE + VBUS_OFFSET_V + VBUS_DROP_OHM * Strom_in_A; Strom = gemessen * CURRENT_SCALE.",
        "#pragma once",
        "",
        "static const float TEMP_NTC_OFFSET_C  = %.3ff;   // °C, zum NTC-Wert addieren" % d["TEMP_NTC_OFFSET_C"],
        "static const float TEMP_BMP_OFFSET_C  = %.3ff;   // °C, zum BMP280-Wert addieren" % d["TEMP_BMP_OFFSET_C"],
        "static const float VBUS_SCALE         = %.5ff;   // INA226 Spannung mal Faktor" % d["VBUS_SCALE"],
        "static const float VBUS_OFFSET_V      = %.3ff;   // Festabfall zwischen Akku und INA226 [V], zur INA-Spannung addieren" % d["VBUS_OFFSET_V"],
        "static const float VBUS_DROP_OHM      = %.3ff;   // Widerstand zwischen Akku und INA226 [Ohm] (Abfall wächst mit dem Strom)" % d["VBUS_DROP_OHM"],
        "static const float CURRENT_SCALE      = %.5ff;   // INA226 Strom mal Faktor" % d["CURRENT_SCALE"],
        "static const float WATER_THRESHOLD_V  = %.3ff;   // Wasser-Sensor: Schwelle (Vorschlag aus trocken/nass)" % d["WATER_THRESHOLD_V"],
        "",
    ]
    os.makedirs(os.path.dirname(HEADER_OUT), exist_ok=True)
    with open(HEADER_OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(zeilen))
    return d


def write_report(T, streams, gewaehlt):
    os.makedirs(OUT_DIR, exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    R = T.report
    R["beendet"] = datetime.datetime.now().isoformat(timespec="seconds")
    R["abschnitte"] = gewaehlt
    base = os.path.join(OUT_DIR, "hw_bericht_" + stamp)
    if R["kalibrierung"] and not T.sim:
        # frühere Abgleiche behalten: nur die in diesem Lauf neu bestimmten Werte überschreiben
        kal_pfad = os.path.join(OUT_DIR, "kalibrierung_sensoren.json")
        gesamt = {}
        try:
            with open(kal_pfad, encoding="utf-8") as f:
                gesamt = json.load(f)
        except (OSError, ValueError):
            pass
        gesamt.update(R["kalibrierung"])
        gesamt = {k: v for k, v in gesamt.items() if k in ("TEMP_NTC_OFFSET_C", "TEMP_BMP_OFFSET_C", "VBUS_SCALE", "VBUS_OFFSET_V", "VBUS_DROP_OHM", "CURRENT_SCALE", "WATER_THRESHOLD_V")}
        d = write_header(gesamt)
        with open(kal_pfad, "w", encoding="utf-8") as f:
            json.dump(gesamt, f, indent=2)
        R["header_geschrieben"] = HEADER_OUT
    with open(base + ".json", "w", encoding="utf-8") as f:
        json.dump(R, f, indent=2, ensure_ascii=False, default=lambda o: None)
    lines = ["Hardware-Test (%s)" % ", ".join(gewaehlt), "Start: %s" % R["gestartet"], "Ende:  %s" % R["beendet"], ""]
    if R.get("abbruch"):
        lines += ["ABBRUCH: %s" % R["abbruch"], ""]
    lines.append("Prüfungen:")
    for c in R["pruefungen"]:
        lines.append("  [%s] %s: %s" % ({True: "OK", False: "FEHLER", None: "OFFEN"}[c["ok"]], c["name"], c["detail"]))
    lines.append("")
    lines.append("Antworten: " + json.dumps(R["antworten"], ensure_ascii=False))
    if R["kalibrierung"]:
        lines.append("Kalibrierung (Offsets/Faktoren): " + json.dumps(R["kalibrierung"], ensure_ascii=False))
    for k, v in R["schritte"].items():
        lines.append("%s: %s" % (k, json.dumps(v, ensure_ascii=False, default=lambda o: None)))
    with open(base + ".txt", "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    with open(os.path.join(OUT_DIR, "hw_roh_" + stamp + ".csv"), "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["strom", "ms", "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n"])
        for kind, lst in streams.items():
            if kind == "GP":      # ohne Koordinaten
                for s in lst:
                    w.writerow([kind, s.ms, s.chars, s.passed, s.failed, s.fix, s.sats, s.hdop, s.alt, s.speed, s.course, s.age, s.pos_s, s.baud, s.rate])
            else:
                for s in lst:
                    w.writerow([kind] + [getattr(s, k) for k in vars(s) if k != "t"])
    return base


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--sim", action="store_true")
    ap.add_argument("--alle", action="store_true", help="auch Ruder und Motor")
    ap.add_argument("--nur", help="nur diese Abschnitte, kommagetrennt: " + ", ".join(ALLE))
    ap.add_argument("--ohne", help="diese Abschnitte weglassen, kommagetrennt")
    a = ap.parse_args()
    if a.list:
        from serial.tools import list_ports
        for p in sorted(list_ports.comports()):
            print(p.device, "-", p.description)
        return 0
    if a.nur:
        gewaehlt = [x.strip() for x in a.nur.split(",") if x.strip()]
    else:
        gewaehlt = list(ALLE if a.alle else STANDARD)
    if a.ohne:
        gewaehlt = [x for x in gewaehlt if x not in [y.strip() for y in a.ohne.split(",")]]
    unbekannt = [x for x in gewaehlt if x not in ABSCHNITTE]
    if unbekannt:
        print("Unbekannte Abschnitte: %s. Erlaubt: %s" % (", ".join(unbekannt), ", ".join(ALLE)))
        return 2
    gewaehlt = [x for x in ALLE if x in gewaehlt]
    if a.sim:
        dev = SimDevice()
    else:
        if not a.port:
            print("Bitte --port COMxx angeben (Ports: python hw_test.py --list)")
            return 2
        dev = SerialDevice(a.port, a.baud)
    dev.start()
    T = Test(dev, a.sim)
    say("\n=== Hardware-Test: %s ===" % ", ".join(gewaehlt))
    say("SCHRAUBE AB. Der Motor wird nur mit höchstens 15 %% Gas im Totmann angesteuert, die Pumpe höchstens 30 s am Stück (Grenzen in der Firmware).\n")
    try:
        if abschnitt_start(T):
            for name in gewaehlt:
                ABSCHNITTE[name](T)
            say("\nFertig.")
    except KeyboardInterrupt:
        T.report["abbruch"] = "mit Strg+C abgebrochen"
    finally:
        dev.stop()
    with dev.lock:
        streams = {k: list(v) for k, v in dev.streams.items()}
    base = write_report(T, streams, gewaehlt)
    n = T.report["pruefungen"]
    print("\nBericht geschrieben: %s.txt (und .json, hw_roh_….csv im selben Ordner)" % base)
    if T.report["kalibrierung"] and not T.sim:
        print("Offsets und Faktoren geschrieben: %s" % HEADER_OUT)
    print("Prüfungen: %d OK, %d FEHLER, %d OFFEN" % (sum(1 for c in n if c["ok"] is True), sum(1 for c in n if c["ok"] is False), sum(1 for c in n if c["ok"] is None)))
    print("Bitte die Datei hw_bericht_….txt weitergeben.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
