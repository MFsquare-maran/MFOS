"""Test der Fernsteuerung (SBUS) mit der Hauptfirmware: führt Schritt für Schritt durch und schreibt einen Bericht.

Die Hauptfirmware (firmware/firmware, Umgebung MFOS_Main) gibt alle 100 ms eine Zeile aus:
    RC,ms,signal,qualitaet,frames_pro_s,max_pause_ms,motor_frei,kanal1,...,kanal10      (Kanäle roh, SBUS 172..1811)

Aufruf:   python rc_test.py --port COM11
          python rc_test.py --list                (zeigt die COM-Ports)
          python rc_test.py --sim                 (ohne Hardware ausprobieren)

Ergebnis: im Ordner «ergebnisse» drei Dateien, bitte den .txt-Bericht (und gern die .json) weitergeben:
    rc_bericht_<Zeit>.txt   lesbare Zusammenfassung mit Prüfungen
    rc_bericht_<Zeit>.json  dieselben Werte maschinenlesbar
    rc_roh_<Zeit>.csv       alle Messwerte
Wichtig: Schraube ab. Der Motor wird in diesem Test nicht angesteuert (nur gelesen, was die Firmware meldet).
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

HERE = os.path.dirname(os.path.abspath(__file__))
OUT_DIR = os.path.join(HERE, "ergebnisse")
NCH = 10
SBUS_MIN, SBUS_MID, SBUS_MAX = 172, 992, 1811
RC_RE = re.compile(r"RC,(\d+),([01]),(\d+),(\d+),(\d+),([01])((?:,\d+){%d})(?:,([01]),([01]))?" % NCH)


# ---------------------------------------------------------------------------------------------
#  Quellen: serielle Schnittstelle oder Simulation
# ---------------------------------------------------------------------------------------------
class Sample:
    __slots__ = ("t", "ms", "signal", "lq", "rate", "gap", "motor", "ch", "lost", "fs")

    def __init__(self, t, ms, signal, lq, rate, gap, motor, ch, lost=None, fs=None):
        self.t, self.ms, self.signal, self.lq, self.rate, self.gap, self.motor, self.ch = t, ms, signal, lq, rate, gap, motor, ch
        self.lost, self.fs = lost, fs                      # Flags «Frame verloren» und «Failsafe» des letzten Frames (None = Firmware sendet sie nicht)


class SerialSource(threading.Thread):
    def __init__(self, port, baud):
        super().__init__(daemon=True)
        import serial
        self.ser = serial.Serial(port, baud, timeout=0.3)
        self.samples = []
        self.lines = 0
        self.run_flag = True
        self.lock = threading.Lock()
        try:                                                            # die Firmware ist still, bis man die Fernsteuer-Zeilen anfordert
            self.ser.write(b"rc 3600\n")
        except Exception:                                               # noqa: BLE001
            pass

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
                self._line(line.decode("ascii", "replace").strip())

    def _line(self, s):
        self.lines += 1
        m = RC_RE.search(s)
        if not m:
            return
        ch = [int(x) for x in m.group(7).split(",")[1:]]
        lost = int(m.group(8)) if m.group(8) is not None else None
        fs = int(m.group(9)) if m.group(9) is not None else None
        smp = Sample(time.time(), int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)), int(m.group(5)), int(m.group(6)), ch, lost, fs)
        with self.lock:
            self.samples.append(smp)

    def stop(self):
        self.run_flag = False
        try:
            self.ser.write(b"quiet\n")
            self.ser.close()
        except Exception:                                               # noqa: BLE001
            pass


class SimSource(threading.Thread):
    """Simulierter Sender und Empfänger, folgt dem aktuellen Schritt (self.scene)."""

    def __init__(self):
        super().__init__(daemon=True)
        self.samples = []
        self.lines = 0
        self.run_flag = True
        self.lock = threading.Lock()
        self.scene = "ruhe"
        self.scene_t0 = time.time()
        self.t0 = time.time()
        self.signal_since = None
        self.motor = 0

    def run(self):
        import random
        ms = 1000
        while self.run_flag:
            time.sleep(0.1)
            ms += 100
            sc = self.scene
            ch = [SBUS_MID, SBUS_MIN] + [SBUS_MID] * 8
            sig = 1
            if sc == "ruder_links":
                ch[0] = SBUS_MIN
            elif sc == "ruder_rechts":
                ch[0] = SBUS_MAX
            elif sc == "gas_oben":
                ch[1] = SBUS_MAX
            elif sc == "gas_auf":
                ch[1] = int(SBUS_MIN + (SBUS_MAX - SBUS_MIN) * min(1.0, (time.time() - self.scene_t0) / 5.0))
            elif sc == "gas_ab":
                ch[1] = int(SBUS_MAX - (SBUS_MAX - SBUS_MIN) * min(1.0, (time.time() - self.scene_t0) / 5.0))
            elif sc == "andere":
                k = int((time.time() - self.scene_t0) // 2.5)           # alle 2,5 s ein weiterer Schalter
                for j in range(min(k + 1, 8)):
                    ch[2 + j] = SBUS_MIN if (time.time() * 2) % 2 < 1 else SBUS_MAX
            elif sc == "aus":
                sig = 0
                ch = [SBUS_MID, SBUS_MIN] + [SBUS_MID] * 8
            for i in range(NCH):
                ch[i] = max(SBUS_MIN, min(SBUS_MAX, ch[i] + random.randint(-1, 1)))
            if sig:
                low = ch[1] <= 5 * 16 + SBUS_MIN
                if low:
                    if self.signal_since is None:
                        self.signal_since = time.time()          # Zeitpunkt, seit dem Gas unten steht
                else:
                    self.signal_since = None
                if not self.motor and low and time.time() - self.signal_since > 1.0:
                    self.motor = 1                               # Freigabe nach 1 s Gas unten
            else:
                self.signal_since = None
                self.motor = 0
            smp = Sample(time.time(), ms, sig, 100 if sig else 0, 71 if sig else 0, 15 if sig else 3000, self.motor, ch, 0 if sig else 1, 0 if sig else 1)
            self.lines += 1
            with self.lock:
                self.samples.append(smp)

    def stop(self):
        self.run_flag = False


# ---------------------------------------------------------------------------------------------
#  Hilfen
# ---------------------------------------------------------------------------------------------
def say(text=""):
    print(text, flush=True)


def ask(text):
    try:
        input(text)
    except EOFError:
        pass


def countdown(seconds, label):
    for k in range(int(seconds), 0, -1):
        print("\r   %s %2d s " % (label, k), end="", flush=True)
        time.sleep(1)
    print("\r" + " " * 40 + "\r", end="", flush=True)


class Recorder:
    def __init__(self, src, sim, kurz=False):
        self.src, self.sim, self.kurz = src, sim, kurz
        self.report = {"gestartet": datetime.datetime.now().isoformat(timespec="seconds"), "schritte": {}, "pruefungen": []}

    def scene(self, name):
        if self.sim:
            self.src.scene = name
            self.src.scene_t0 = time.time()

    def live(self, seconds, label, ch=None):
        """Wie window(), zeigt dabei den aktuellen Wert des Kanals ch (0-basiert) als Zahl, Prozent und Balken."""
        with self.src.lock:
            n0 = len(self.src.samples)
        t0 = time.time()
        while time.time() - t0 < seconds:
            s = self.last()
            rest = int(seconds - (time.time() - t0)) + 1
            if s is not None and ch is not None:
                pct = (s.ch[ch] - SBUS_MIN) / (SBUS_MAX - SBUS_MIN) * 100.0
                bar = "#" * int(max(0.0, min(100.0, pct)) / 5)
                print("\r   %s %2d s    Kanal %d: %4d  %5.1f %%  |%-20s| " % (label, rest, ch + 1, s.ch[ch], pct, bar), end="", flush=True)
            else:
                print("\r   %s %2d s " % (label, rest), end="", flush=True)
            time.sleep(0.1)
        print("\r" + " " * 78 + "\r", end="", flush=True)
        with self.src.lock:
            return list(self.src.samples[n0:])

    def window(self, seconds, label="messe"):
        with self.src.lock:
            n0 = len(self.src.samples)
        countdown(seconds, label)
        with self.src.lock:
            return list(self.src.samples[n0:])

    def last(self):
        with self.src.lock:
            return self.src.samples[-1] if self.src.samples else None

    def check(self, name, ok, detail):
        self.report["pruefungen"].append({"name": name, "ok": ok, "detail": detail})
        mark = {True: "OK     ", False: "FEHLER ", None: "OFFEN  "}[ok]
        say("   [%s] %s: %s" % (mark, name, detail))


def med(values):
    return statistics.median(values) if values else float("nan")


def chan_stats(samples):
    out = []
    for i in range(NCH):
        v = [s.ch[i] for s in samples]
        out.append({"median": med(v), "min": min(v) if v else None, "max": max(v) if v else None})
    return out


def detect_channel(base, pos):
    """Kanal, dessen Median sich gegenüber der Ruhe am stärksten geändert hat."""
    best, best_d = None, 0
    for i in range(NCH):
        d = abs(pos[i]["median"] - base[i]["median"])
        if d > best_d:
            best, best_d = i, d
    return best, best_d


# ---------------------------------------------------------------------------------------------
#  Ablauf
# ---------------------------------------------------------------------------------------------
def gas_schritte(rec, base):
    """Gas-Stick in fünf klaren Schritten. Der Motor läuft NICHT (nicht freigegeben, Schraube ab)."""
    R = rec.report
    say("\nSchritt 4: Gas-Stick, fünf Teilschritte (der Motor läuft NICHT)")
    say("   Der Balken zeigt dir live, was die Firmware vom Gas-Kanal sieht (erwartet: Kanal 2).")
    out = {}

    def teil(nr, text, scene, dauer, kanal=1):
        say("\n   Teil %d von 5: %s" % (nr, text))
        ask("   Enter drücken und dann sofort machen … ")
        rec.scene(scene)
        return rec.live(dauer, "Teil %d" % nr, kanal)

    w1 = teil(1, "Gas-Stick ganz UNTEN und still halten (3 s).", "ruhe", 3)
    w2 = teil(2, "Gas-Stick LANGSAM von unten nach OBEN schieben, in etwa 5 s bis ganz oben (insgesamt 7 s Zeit).", "gas_auf", 7)
    w3 = teil(3, "Gas-Stick ganz OBEN und still halten (3 s).", "gas_oben", 3)
    w4 = teil(4, "Gas-Stick LANGSAM von oben nach UNTEN schieben, in etwa 5 s bis ganz unten (insgesamt 7 s Zeit).", "gas_ab", 7)
    w5 = teil(5, "Gas-Stick ganz UNTEN und still halten (3 s).", "ruhe", 3)

    # Welcher Kanal hat sich beim Hochschieben am stärksten bewegt?
    st_unten, st_auf, st_oben = chan_stats(w1), chan_stats(w2), chan_stats(w3)
    ch_g, d_g = detect_channel(st_unten, st_oben)
    out["kanal"] = None if ch_g is None else ch_g + 1
    rec.check("Gas liegt auf Kanal 2", ch_g == 1, "erkannt: Kanal %s (erwartet 2)" % (ch_g + 1 if ch_g is not None else "keiner"))
    if ch_g is None:
        R["schritte"]["gas"] = out
        return
    c = ch_g
    unten1, oben, unten2 = med([s.ch[c] for s in w1]), med([s.ch[c] for s in w3]), med([s.ch[c] for s in w5])
    out.update(unten_vorher=unten1, oben=oben, unten_nachher=unten2)
    # Teil 1 und 5: unten und ruhig
    for nr, w, u in ((1, w1, unten1), (5, w5, unten2)):
        v = [s.ch[c] for s in w]
        rec.check("Teil %d: Gas unten und ruhig" % nr, u <= SBUS_MIN + 25 and (max(v) - min(v)) <= 12,
                  "Wert %d, Schwankung %d (unten erwartet bis %d, Schwankung bis 12)" % (u, max(v) - min(v), SBUS_MIN + 25))
    # Teil 3: oben
    v3 = [s.ch[c] for s in w3]
    rec.check("Teil 3: Gas oben erreicht und ruhig", oben >= SBUS_MAX - 30 and (max(v3) - min(v3)) <= 12,
              "Wert %d, Schwankung %d (erwartet ab %d; Firmware rechnet mit %d als 100 %%)" % (oben, max(v3) - min(v3), SBUS_MAX - 30, SBUS_MAX))
    # Teil 2 und 4: gleichmässig?
    for nr, w, name, rising in ((2, w2, "steigt", True), (4, w4, "fällt", False)):
        v = [s.ch[c] for s in w]
        # nur der bewegte Teil
        lo, hi = SBUS_MIN + 40, SBUS_MAX - 40
        seg = [x for x in v if lo <= x <= hi]
        diffs = [b - a for a, b in zip(v, v[1:])]
        wrong = [d for d in diffs if (d < -8 if rising else d > 8)]
        jumps = [d for d in diffs if abs(d) > 250]
        reach = (max(v) - min(v))
        ok = reach > (SBUS_MAX - SBUS_MIN) * 0.9 and len(wrong) <= max(3, len(diffs) // 50) and not jumps
        rec.check("Teil %d: Gas %s gleichmässig" % (nr, name), ok,
                  "Bereich %d bis %d, %d Messwerte im Zwischenbereich, %d Rückschritte, %d Sprünge über 250" % (min(v), max(v), len(seg), len(wrong), len(jumps)))
        out["teil%d" % nr] = {"min": min(v), "max": max(v), "rueckschritte": len(wrong), "spruenge": len(jumps), "messwerte": len(v)}
    # andere Kanäle während der Bewegung unverändert?
    nebenbei = []
    for i in range(NCH):
        if i == c:
            continue
        rng = st_auf[i]["max"] - st_auf[i]["min"]
        if rng > 60:
            nebenbei.append("Kanal %d (%d bis %d)" % (i + 1, st_auf[i]["min"], st_auf[i]["max"]))
    rec.check("Beim Gas bewegt sich kein anderer Kanal", not nebenbei, "bewegt: %s" % (", ".join(nebenbei) or "keiner"))
    out["firmware_prozent_oben"] = round(min(100.0, (oben - SBUS_MIN) / (SBUS_MAX - SBUS_MIN) * 100.0), 1)
    out["firmware_prozent_unten"] = round(max(0.0, (unten1 - SBUS_MIN) / (SBUS_MAX - SBUS_MIN) * 100.0), 1)
    say("\n   Die Firmware rechnet das als %.1f %% (unten) bis %.1f %% (oben)." % (out["firmware_prozent_unten"], out["firmware_prozent_oben"]))
    R["schritte"]["gas"] = out


def andere_kanaele(rec, base):
    """Alle übrigen Kanäle in Runden bewegen lassen, bis jeder einmal ausgeschlagen hat."""
    R = rec.report
    say("\nSchritt 5: Alle anderen Sticks, Drehregler und Schalter")
    say("   Gas und Ruder lässt du in Ruhe. Alles andere bewegst du: jeden Schalter und Regler bis zum Anschlag hin und her.")
    say("   Der Test führt Buch, welche Kanäle schon bewegt wurden, und fragt nach, bis alle dran waren. Du kannst so oft wiederholen, wie du willst.")
    seen = {i: [None, None] for i in range(2, NCH)}
    runde = 0
    dauer = 25
    while True:
        runde += 1
        offen = [i + 1 for i in seen if seen[i][0] is None]
        if not offen:
            break
        say("\n   Runde %d. Noch nicht bewegt: Kanal %s." % (runde, ", ".join(str(k) for k in offen)))
        ask("   Enter drücken, dann bewegen (%d s Zeit) … " % dauer)
        rec.scene("andere")
        with rec.src.lock:
            n0 = len(rec.src.samples)
        t0 = time.time()
        while time.time() - t0 < dauer:
            s = rec.last()
            if s:
                bewegt = [i + 1 for i in range(2, NCH) if abs(s.ch[i] - base[i]["median"]) > 60]
                print("\r   %2d s   gerade ausserhalb der Ruhe: %-28s " % (int(dauer - (time.time() - t0)) + 1, ", ".join(str(k) for k in bewegt) or "-"), end="", flush=True)
            time.sleep(0.1)
        print("\r" + " " * 78 + "\r", end="", flush=True)
        with rec.src.lock:
            w = list(rec.src.samples[n0:])
        st = chan_stats(w)
        for i in range(2, NCH):
            if st[i]["max"] - st[i]["min"] > 60:
                lo, hi = st[i]["min"], st[i]["max"]
                if seen[i][0] is None:
                    seen[i] = [lo, hi]
                else:
                    seen[i] = [min(seen[i][0], lo), max(seen[i][1], hi)]
        say("   Bis jetzt bewegt: " + (", ".join("Kanal %d (%d..%d)" % (i + 1, seen[i][0], seen[i][1]) for i in seen if seen[i][0] is not None) or "keiner"))
        offen = [i + 1 for i in seen if seen[i][0] is None]
        if not offen:
            say("   Alle Kanäle 3 bis 10 wurden bewegt.")
            break
        antwort = ""
        try:
            antwort = input("   Noch nicht bewegt: Kanal %s. Enter = noch eine Runde, f + Enter = fertig (diese Kanäle gar nicht vorhanden): " % ", ".join(str(k) for k in offen))
        except EOFError:
            antwort = "f" if runde >= 3 else ""
        if antwort.strip().lower().startswith("f"):
            break
    aktiv = [{"kanal": i + 1, "min": seen[i][0], "max": seen[i][1]} for i in seen if seen[i][0] is not None]
    nie = [i + 1 for i in seen if seen[i][0] is None]
    R["schritte"]["andere_kanaele"] = {"aktiv": aktiv, "nie_bewegt": nie, "ruhe": base}
    rec.check("Alle Kanäle 3 bis 10 bewegt", None if nie else True, ("nie bewegt: Kanal %s" % ", ".join(str(k) for k in nie)) if nie else "alle bewegt")
    say("   (Diese Kanäle wertet die Firmware nicht aus. Pumpe und Lichter über Kanal 9 und 10 gehören nach der Entscheidung vom 30.11. nicht mehr dem Sender.)")


def wait_sample(rec, cond, timeout, start_idx):
    """Wartet auf das erste Sample ab start_idx, für das cond(sample) gilt. Gibt (Index, Sample) oder (None, None)."""
    t0 = time.time()
    i = start_idx
    while time.time() - t0 < timeout:
        with rec.src.lock:
            n = len(rec.src.samples)
            while i < n:
                s = rec.src.samples[i]
                if cond(s):
                    return i, s
                i += 1
        time.sleep(0.05)
    return None, None


def funkverlust(rec):
    """Schritte 7 bis 9: Funkverlust und Motorfreigabe. Alle Zeiten kommen aus dem Zeitstempel der Firmware (ms), nicht von der PC-Uhr
    (der PC liest den seriellen Puffer in Stössen)."""
    R = rec.report

    def now_idx():
        with rec.src.lock:
            return len(rec.src.samples)

    # 7) Sender aus
    say("\nSchritt 7: Sender AUS (Verhalten bei Funkverlust)")
    say("   Ablauf: Enter drücken, DANN den Sender ausschalten. Der Test wartet, bis die Firmware den Verlust meldet.")
    ask("   Enter drücken … ")
    rec.scene("aus")
    i0 = now_idx()
    say("   Jetzt den SENDER AUSSCHALTEN …")
    # Beginn der verlorenen Frames (Qualität fällt) und Meldung «kein Signal» in Firmware-Zeit
    i_sig, s_sig = wait_sample(rec, lambda s: s.signal == 0, 60, i0)
    if s_sig is None:
        rec.check("Signalverlust erkannt", False, "in 60 s kein Funkverlust gemeldet (Sender wirklich ausgeschaltet?)")
        return
    time.sleep(0.8)                      # damit auch die Messwerte nach dem Verlust da sind
    with rec.src.lock:
        window = rec.src.samples[max(i0, i_sig - 60):i_sig + 12]
    # Beginn des Verlusts: erstes Sample mit gesetztem Flag nach dem letzten sauberen Stück (6 Messwerte ohne Flag)
    start_lost = None
    flags = [1 if (x.lost or x.fs) else 0 for x in window]
    if any(x.lost is not None for x in window):
        for k in range(len(window) - 1, 4, -1):
            if sum(flags[k - 5:k + 1]) == 0:
                for m in range(k + 1, len(window)):
                    if flags[m]:
                        start_lost = window[m]
                        break
                break
    ms_loss = max(0, s_sig.ms - start_lost.ms) if start_lost else None
    time.sleep(1.0)
    s = rec.last()
    R["schritte"]["sender_aus"] = {"verlust_ms_nach_erstem_verlorenem_paket": ms_loss, "motor_frei_danach": s.motor if s else None, "kanaele_danach": s.ch if s else None}
    rec.check("Signalverlust erkannt", True, ("%d ms nach Beginn der verlorenen Frames (Firmware-Zeit, Ziel unter 300 ms)" % ms_loss) if ms_loss is not None else "erkannt (ohne Flags in der Firmware-Zeile nicht genauer messbar)")
    if ms_loss is not None:
        rec.check("Funkverlust schnell genug erkannt", ms_loss <= 300, "%d ms (Ziel: höchstens 300 ms; der Empfänger selbst meldet Failsafe erst nach etwa 1,4 s)" % ms_loss)
    rec.check("Motor gesperrt bei Funkverlust", bool(s) and s.motor == 0, "motor_frei = %s (erwartet 0)" % (s.motor if s else "?"))

    # 8) Sender an, Gas unten: Freigabe
    say("\nSchritt 8: Sender wieder EIN, Gas-Stick UNTEN (Freigabe des Motors)")
    say("   Gas-Stick nach UNTEN stellen, dann den Sender EINSCHALTEN. (Erst einschalten, wenn dieser Text da ist.)")
    rec.scene("ruhe")
    i1 = now_idx()
    i_on, s_on = wait_sample(rec, lambda s: s.signal == 1, 90, i1)
    if s_on is None:
        rec.check("Motorfreigabe nach Gas unten", False, "Sender kam in 90 s nicht zurück")
        return
    i_fr, s_fr = wait_sample(rec, lambda s: s.motor == 1, 15, i_on)
    t_free = (s_fr.ms - s_on.ms) / 1000.0 if s_fr else None
    R["schritte"]["freigabe"] = {"sekunden_bis_freigabe": t_free, "gas_beim_einschalten": s_on.ch[1]}
    gas_low = s_on.ch[1] <= SBUS_MIN + 80
    if not gas_low:
        rec.check("Motorfreigabe nach Gas unten", None, "Gas war beim Einschalten nicht unten (%d): Messung ungültig, bitte wiederholen" % s_on.ch[1])
    else:
        rec.check("Motorfreigabe nach Gas unten", t_free is not None and 0.7 <= t_free <= 1.6, ("nach %.2f s (erwartet etwa 1 s)" % t_free) if t_free is not None else "nicht freigegeben in 15 s")

    # 9) Sender aus, mit Gas oben einschalten
    say("\nSchritt 9: Sicherheitsprobe: Mit Gas OBEN einschalten (der Motor darf NICHT freigegeben werden)")
    say("   a) Sender AUSSCHALTEN und warten, bis der Test das meldet.")
    rec.scene("aus")
    i2 = now_idx()
    i_off, _ = wait_sample(rec, lambda s: s.signal == 0, 60, i2)
    if i_off is None:
        rec.check("Motor bleibt gesperrt bei Gas oben", None, "Sender wurde nicht ausgeschaltet: Probe nicht durchgeführt")
        return
    say("   Signal weg erkannt. b) Gas-Stick nach OBEN und HALTEN, dann den Sender EINSCHALTEN und Gas oben lassen.")
    rec.scene("gas_oben")
    if rec.sim:
        time.sleep(1.0)
    i_back, s_back = wait_sample(rec, lambda s: s.signal == 1, 90, i_off)
    if s_back is None:
        rec.check("Motor bleibt gesperrt bei Gas oben", None, "Sender kam nicht zurück")
        return
    countdown(6, "Gas oben halten")
    with rec.src.lock:
        win = [x for x in rec.src.samples[i_back:] if x.signal == 1]
    high = [x for x in win if x.ch[1] > 400]
    if len(high) < 20:
        rec.check("Motor bleibt gesperrt bei Gas oben", None, "Gas war nicht oben gehalten (nur %d Messwerte mit Gas oben): Probe ungültig, bitte wiederholen" % len(high))
    else:
        released = [x for x in high if x.motor == 1]
        rec.check("Motor bleibt gesperrt bei Gas oben", len(released) == 0, "bei Gas oben %d von %d Messwerten mit Motor freigegeben (erwartet 0)" % (len(released), len(high)))
    say("   c) Jetzt Gas-Stick nach UNTEN.")
    rec.scene("ruhe")
    i_down, s_down = wait_sample(rec, lambda s: s.signal == 1 and s.ch[1] <= SBUS_MIN + 80, 60, i_back)
    if s_down is not None:
        i_fr2, s_fr2 = wait_sample(rec, lambda s: s.motor == 1, 15, i_down)
        t2 = (s_fr2.ms - s_down.ms) / 1000.0 if s_fr2 else None
        R["schritte"]["freigabe_nach_gas_oben"] = {"sekunden": t2}
        rec.check("Freigabe nach Gas unten (nach Gas oben)", t2 is not None and 0.7 <= t2 <= 1.6, ("nach %.2f s (erwartet etwa 1 s)" % t2) if t2 is not None else "nicht freigegeben")
    else:
        rec.check("Freigabe nach Gas unten (nach Gas oben)", None, "Gas wurde nicht nach unten gebracht")


def run(rec):
    R = rec.report
    say("\n=== Test der Fernsteuerung (SBUS) ===")
    say("SCHRAUBE AB. Der Motor wird nicht angesteuert. Sender ist bereit, aber noch AUS oder AN, wie du willst: der Test sagt dir, was du tun sollst.\n")

    # 0) Verbindung
    say("Schritt 0: Verbindung zum Boot-ESP")
    t0 = time.time()
    while time.time() - t0 < 25 and rec.last() is None:
        time.sleep(0.2)
    if rec.last() is None:
        say("   FEHLER: Es kommen keine «RC,…»-Zeilen. Läuft die neue Hauptfirmware (MFOS_Main) auf diesem Port?")
        R["abbruch"] = "keine RC-Zeilen empfangen"
        return
    say("   Daten laufen.")

    # 1) Signal
    say("\nSchritt 1: Sender einschalten")
    rec.scene("ruhe")
    t0 = time.time()
    shown = False
    while time.time() - t0 < 60:
        s = rec.last()
        if s and s.signal == 1:
            break
        if not shown:
            say("   Bitte den SENDER EINSCHALTEN und warten (Empfänger muss «Signal» melden) …")
            shown = True
        time.sleep(0.3)
    s = rec.last()
    rec.check("Funksignal", bool(s and s.signal == 1), "Signal %s" % ("da" if s and s.signal == 1 else "FEHLT nach 60 s"))
    if not (s and s.signal == 1):
        R["abbruch"] = "kein Funksignal"
        return

    if rec.kurz:
        funkverlust(rec)
        say("Fertig (Kurztest: nur Funkverlust und Motorfreigabe).")
        return

    # 2) Ruhe
    say("\nSchritt 2: Ruhestellung")
    say("   Alle Sticks in die Mitte, Gas ganz UNTEN, alle Schalter in der Grundstellung. Nichts anfassen.")
    ask("   Enter drücken, wenn bereit … ")
    rec.scene("ruhe")
    base_s = rec.window(4, "Ruhe")
    base = chan_stats(base_s)
    R["schritte"]["ruhe"] = {"kanaele": base, "n": len(base_s)}
    noise = max((c["max"] - c["min"]) for c in base)
    rec.check("Ruhewerte ruhig", noise <= 12, "größte Schwankung %d (bis 12 ist normal)" % noise)
    say("   Ruhewerte (Kanal 1..10): %s" % " ".join(str(int(c["median"])) for c in base))

    # 3) Ruder
    say("\nSchritt 3: Ruder-Stick")
    pos = {}
    for key, text, scene in (("links", "ganz nach LINKS", "ruder_links"), ("rechts", "ganz nach RECHTS", "ruder_rechts"), ("mitte", "in die MITTE", "ruhe")):
        say("   Ruder-Stick %s und HALTEN." % text)
        ask("   Enter drücken, sobald er dort steht … ")
        rec.scene(scene)
        w = rec.window(3, "halten")
        pos[key] = chan_stats(w)
    ch_l, d_l = detect_channel(base, pos["links"])
    ch_r, d_r = detect_channel(base, pos["rechts"])
    rud = ch_l if ch_l == ch_r else None
    res = {"kanal_links": None if ch_l is None else ch_l + 1, "kanal_rechts": None if ch_r is None else ch_r + 1}
    if rud is not None:
        res.update(kanal=rud + 1, links=pos["links"][rud]["median"], rechts=pos["rechts"][rud]["median"], mitte=pos["mitte"][rud]["median"])
    R["schritte"]["ruder"] = res
    rec.check("Ruder liegt auf Kanal 1", rud == 0, "erkannt: Kanal %s (erwartet 1)" % (rud + 1 if rud is not None else "uneindeutig %s/%s" % (res["kanal_links"], res["kanal_rechts"])))
    if rud is not None:
        l, r_, m = res["links"], res["rechts"], res["mitte"]
        rec.check("Ruder Endpunkte", min(l, r_) <= SBUS_MIN + 25 and max(l, r_) >= SBUS_MAX - 25, "links %d, rechts %d (erwartet etwa %d und %d)" % (l, r_, SBUS_MIN, SBUS_MAX))
        rec.check("Ruder Mitte", abs(m - SBUS_MID) <= 40, "Mitte %d (erwartet etwa %d)" % (m, SBUS_MID))
        rec.check("Ruder Richtung", l < r_, "links %d %s rechts %d (Firmware: 0 %% = links)" % (l, "<" if l < r_ else ">", r_) + ("" if l < r_ else " : Kanal am Sender umkehren"))

    # 4) Gas, in kleinen Schritten
    gas_schritte(rec, base)

    # 5) alle anderen Kanäle, bis jeder bewegt wurde
    andere_kanaele(rec, base)

    # 6) Funkqualität
    say("\nSchritt 6: Funkqualität (Sender in der Nähe, alles in Ruhe)")
    ask("   Enter drücken … ")
    rec.scene("ruhe")
    w = rec.window(10, "messe")
    rates = [s.rate for s in w]
    lqs = [s.lq for s in w]
    gaps = [s.gap for s in w]
    R["schritte"]["funk"] = {"frames_pro_s_median": med(rates), "qualitaet_min": min(lqs) if lqs else None, "qualitaet_mittel": statistics.mean(lqs) if lqs else None,
                             "max_pause_ms": max(gaps) if gaps else None}
    say("   Frames pro Sekunde: %s, Qualität: min %s %%, größte Pause %s ms" % (med(rates), min(lqs) if lqs else "?", max(gaps) if gaps else "?"))
    rec.check("Funkqualität", bool(lqs) and min(lqs) >= 95, "kleinste Qualität %s %% (mindestens 95 erwartet)" % (min(lqs) if lqs else "?"))
    rate = med(rates)
    rec.check("Frame-Rate", None, "%s Frames/s (normal wären etwa 71 oder 142; die Rate deines Empfängers ist noch nicht bekannt)" % rate)

    funkverlust(rec)

    say("\nFertig.")


def write_report(rec, samples):
    os.makedirs(OUT_DIR, exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    R = rec.report
    R["beendet"] = datetime.datetime.now().isoformat(timespec="seconds")
    base = os.path.join(OUT_DIR, "rc_bericht_" + stamp)
    with open(base + ".json", "w", encoding="utf-8") as f:
        json.dump(R, f, indent=2, ensure_ascii=False, default=lambda o: None if isinstance(o, float) and math.isnan(o) else o)
    lines = ["Test der Fernsteuerung (SBUS)", "Start: %s" % R["gestartet"], "Ende:  %s" % R["beendet"], ""]
    if R.get("abbruch"):
        lines.append("ABBRUCH: %s" % R["abbruch"])
        lines.append("")
    lines.append("Prüfungen:")
    for c in R["pruefungen"]:
        lines.append("  [%s] %s: %s" % ({True: "OK", False: "FEHLER", None: "OFFEN"}[c["ok"]], c["name"], c["detail"]))
    lines.append("")
    S = R["schritte"]
    if "ruhe" in S:
        lines.append("Ruhewerte Kanal 1..10: " + " ".join(str(int(c["median"])) for c in S["ruhe"]["kanaele"]))
    if "ruder" in S:
        lines.append("Ruder: " + json.dumps(S["ruder"], ensure_ascii=False))
    if "gas" in S:
        lines.append("Gas:   " + json.dumps(S["gas"], ensure_ascii=False))
    if "andere_kanaele" in S:
        lines.append("Weitere bewegte Kanäle: " + (", ".join("%d (%d..%d)" % (a["kanal"], a["min"], a["max"]) for a in S["andere_kanaele"]["aktiv"]) or "keine"))
        lines.append("Nie bewegt: " + (", ".join(str(k) for k in S["andere_kanaele"]["nie_bewegt"]) or "keine"))
    if "funk" in S:
        lines.append("Funk: " + json.dumps(S["funk"], ensure_ascii=False))
    for k in ("sender_aus", "freigabe"):
        if k in S:
            lines.append("%s: %s" % (k, json.dumps(S[k], ensure_ascii=False)))
    with open(base + ".txt", "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    with open(os.path.join(OUT_DIR, "rc_roh_" + stamp + ".csv"), "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["t", "ms", "signal", "qualitaet", "frames_s", "max_pause_ms", "motor_frei"] + ["k%d" % (i + 1) for i in range(NCH)] + ["frame_verloren", "failsafe"])
        for s in samples:
            w.writerow([round(s.t, 3), s.ms, s.signal, s.lq, s.rate, s.gap, s.motor] + s.ch + [s.lost, s.fs])
    return base


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="COM-Port des Boot-ESP, z. B. COM11")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--list", action="store_true", help="COM-Ports anzeigen")
    ap.add_argument("--sim", action="store_true", help="ohne Hardware ausprobieren")
    ap.add_argument("--kurz", action="store_true", help="nur Funkverlust und Motorfreigabe (Schritte 7 bis 9) testen")
    a = ap.parse_args()
    if a.list:
        from serial.tools import list_ports
        for p in sorted(list_ports.comports()):
            print(p.device, "-", p.description)
        return 0
    if a.sim:
        src = SimSource()
    else:
        if not a.port:
            print("Bitte --port COMxx angeben (Ports zeigt: python rc_test.py --list)")
            return 2
        src = SerialSource(a.port, a.baud)
    src.start()
    rec = Recorder(src, a.sim, a.kurz)
    try:
        run(rec)
    except KeyboardInterrupt:
        rec.report["abbruch"] = "mit Strg+C abgebrochen"
    finally:
        src.stop()
    with src.lock:
        samples = list(src.samples)
    base = write_report(rec, samples)
    fehler = [c for c in rec.report["pruefungen"] if c["ok"] is False]
    print("\nBericht geschrieben:\n  %s.txt\n  %s.json\n  rc_roh_….csv (im selben Ordner)" % (base, base))
    print("Prüfungen: %d OK, %d FEHLER, %d OFFEN" % (sum(1 for c in rec.report["pruefungen"] if c["ok"] is True), len(fehler), sum(1 for c in rec.report["pruefungen"] if c["ok"] is None)))
    print("Bitte die Datei rc_bericht_….txt (und die .json) weitergeben.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
