#!/usr/bin/env python3
"""
imu_tool.py  –  LSM9DS1 (9DOF im Boot) prüfen und kalibrieren, mit dem Referenz-Kompass als Gegenprobe.

Ablauf (Einzelheiten in ../README.md):
  check      10 s still liegen lassen: Rohdaten-Zustand des Chips (Rate, Rauschen, Gyro-Bias, Feldstärke)
  record     aufnehmen: Boot-ESP (Rohdaten) und, wenn vorhanden, der Referenz-Server (test_kompass) zugleich
  analyze    Aufnahme auswerten: Magnetometer-Kalibrierung (Hard- und Soft-Iron), Achsenlage, Einbaulage,
             Heading gegen Referenz, Ergebnis als cal_lsm9ds1.json und als C++-Konstanten
  live       laufend Heading des LSM9DS1 (mit Kalibrierung) neben dem der Referenz anzeigen

Koordinaten des Bootes («Bootrahmen»): X rechts (Steuerbord), Y vorne (Bug), Z oben.
Heading = Kompassrichtung der Y-Achse (Bug): 0 = Norden, 90 = Osten, im Uhrzeigersinn.

Einbau (Angaben des Besitzers):
  Referenz (WitMotion):  USB-C-Stecker zeigt nach vorne  → Boot-Y = −Y_Ref, Boot-X = −X_Ref, Z oben (REF_TO_BOAT)
  LSM9DS1 im Boot:       X-Achse zeigt nach vorne        → Boot-Y = X_Chip; bei Z oben ist Boot-X = −Y_Chip (LSM_TO_BOAT_EXPECTED)
Die Auswertung rechnet die Einbaulage aus den Daten und vergleicht sie mit dieser Erwartung.
"""
import argparse
import csv
import datetime
import itertools
import json
import math
import os
import sys
import threading
import time
import urllib.request

import numpy as np
from scipy.optimize import least_squares

COLS = ["t", "us", "ax", "ay", "az", "gx", "gy", "gz", "mx", "my", "mz", "mnew",
        "ref_t", "ref_heading", "ref_roll", "ref_pitch", "ref_mx", "ref_my", "ref_mz", "ref_face"]


# --------------------------------------------------------------------------------------
#  Mathe
# --------------------------------------------------------------------------------------
REF_TO_BOAT = np.diag([-1.0, -1.0, 1.0])                              # Referenzsensor, USB-C vorne, Z oben
# Beschleunigung des Chips -> Boot. Gemessen (Aufnahmen vom 29.11.): Chip-X zeigt nach vorne, Z nach oben, und die Beschleunigungs-Achsen
# sind gegenüber Gyro und Magnetometer GESPIEGELT (Determinante -1). Boot-X (rechts) = +Chip-Y statt -Chip-Y.
LSM_TO_BOAT_EXPECTED = np.array([[0.0, 1.0, 0.0], [1.0, 0.0, 0.0], [0.0, 0.0, 1.0]])
FACE_DEG = {"+Y": 0.0, "+X": 90.0, "-Y": 180.0, "-X": 270.0}          # Blickachse der Referenz (Einstellung im Server)


def wrap180(a):
    return (np.asarray(a, dtype=float) + 180.0) % 360.0 - 180.0


def unit(v):
    v = np.asarray(v, dtype=float)
    n = np.linalg.norm(v, axis=-1, keepdims=True)
    return v / np.where(n < 1e-12, 1.0, n)


def circ_mean_deg(a):
    a = np.radians(np.asarray(a, dtype=float))
    return math.degrees(math.atan2(np.sin(a).mean(), np.cos(a).mean()))


def proper_rotations():
    """Alle 24 Drehungen, die Achsen nur vertauschen/umkehren (Würfelgruppe)."""
    out = []
    for perm in itertools.permutations(range(3)):
        for signs in itertools.product([1, -1], repeat=3):
            P = np.zeros((3, 3))
            for i in range(3):
                P[i, perm[i]] = signs[i]
            if round(np.linalg.det(P)) == 1:
                out.append(P)
    return out


def mirrored_candidates():
    out = []
    for perm in itertools.permutations(range(3)):
        for signs in itertools.product([1, -1], repeat=3):
            P = np.zeros((3, 3))
            for i in range(3):
                P[i, perm[i]] = signs[i]
            if round(np.linalg.det(P)) == -1:
                out.append(P)
    return out


def up_from_roll_pitch(roll_deg, pitch_deg):
    """Richtung 'oben' im Sensorrahmen aus Roll (um X) und Pitch (um Y), Euler Z-Y-X, Z oben (WitMotion-Konvention)."""
    r, p = np.radians(roll_deg), np.radians(pitch_deg)
    return np.stack([-np.sin(p), np.sin(r) * np.cos(p), np.cos(r) * np.cos(p)], axis=-1)


def roll_pitch_from_up(u):
    u = unit(u)
    roll = np.degrees(np.arctan2(u[..., 1], u[..., 2]))
    pitch = np.degrees(np.arctan2(-u[..., 0], np.hypot(u[..., 1], u[..., 2])))
    return roll, pitch


def heading_from(u_body, m_body):
    """Heading der +Y-Achse (Bug). u_body = 'oben' (Beschleunigungs-Richtung), m_body = Magnetfeld, beide im Bootrahmen."""
    u = unit(u_body)
    m = np.asarray(m_body, dtype=float)
    h = m - (m * u).sum(-1, keepdims=True) * u          # waagrechter Anteil, zeigt nach magn. Norden
    n = unit(h)
    e = np.cross(n, u)                                  # Osten = Norden × oben
    fwd = np.array([0.0, 1.0, 0.0]) - u[..., 1:2] * u   # Bug-Achse in die Waagrechte projiziert
    return np.degrees(np.arctan2((fwd * e).sum(-1), (fwd * n).sum(-1))) % 360.0


def kabsch(A, B, w=None, proper=True):
    """Drehung R mit R·a ≈ b (kleinste Quadrate), A, B: n×3. proper=False erlaubt auch eine Spiegelung (Determinante -1)."""
    A = np.asarray(A)
    B = np.asarray(B)
    if w is not None:
        A = A * np.asarray(w)[:, None]
    H = A.T @ B
    U, S, Vt = np.linalg.svd(H)
    d = np.sign(np.linalg.det(Vt.T @ U.T)) if proper else 1.0
    R = Vt.T @ np.diag([1, 1, d]) @ U.T
    return R, S


def angle_deg(a, b):
    c = np.clip((unit(a) * unit(b)).sum(-1), -1, 1)
    return np.degrees(np.arccos(c))


# --------------------------------------------------------------------------------------
#  Daten laden und speichern
# --------------------------------------------------------------------------------------
def save_csv(path, rows):
    with open(path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(COLS)
        for r in rows:
            w.writerow([("" if (isinstance(v, float) and math.isnan(v)) else v) for v in r])


def load_csv(path):
    data = {c: [] for c in COLS}
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            for c in COLS:
                v = row.get(c, "")
                data[c].append(float(v) if v not in ("", None) else float("nan"))
    return {c: np.array(v) for c, v in data.items()}


def accel(d):
    return np.stack([d["ax"], d["ay"], d["az"]], axis=1)


def gyro(d):
    return np.stack([d["gx"], d["gy"], d["gz"]], axis=1)


def mag(d):
    return np.stack([d["mx"], d["my"], d["mz"]], axis=1)


def static_mask(d):
    a = accel(d)
    g = gyro(d)
    na = np.linalg.norm(a, axis=1)
    k = 5
    gs = np.convolve(np.linalg.norm(g, axis=1), np.ones(k) / k, mode="same")
    return (np.abs(na - 1.0) < 0.06) & (gs < 60.0)


# --------------------------------------------------------------------------------------
#  Kalibrierung: Magnetometer
# --------------------------------------------------------------------------------------
def fit_mag(M, full=True):
    """Hard-Iron (b) und Soft-Iron (W): |W·(m − b)| = r konstant. full=True: W symmetrisch 3×3 (braucht Lagen über die ganze Kugel),
    full=False: nur Skala je Achse (reicht bei begrenzter Kippung, z. B. wenn das Boot nicht auf den Kopf gedreht werden kann)."""
    M = np.asarray(M, dtype=float)
    lo, hi = M.min(0), M.max(0)
    b0 = (lo + hi) / 2
    half = np.maximum((hi - lo) / 2, 1e-6)
    r0 = float(np.linalg.norm(M - b0, axis=1).mean())

    def unpack(p):
        off = (p[6], p[7], p[8]) if full else (0.0, 0.0, 0.0)
        W = np.array([[p[3], off[0], off[1]], [off[0], p[4], off[2]], [off[1], off[2], p[5]]])
        return p[:3], W

    def resid(p):
        b, W = unpack(p)
        return np.linalg.norm((M - b) @ W.T, axis=1) - r0

    p0 = np.r_[b0, r0 / half, 0, 0, 0]
    sol = least_squares(resid, p0, method="trf")
    b, W = unpack(sol.x)
    # Das Vorzeichen der Skala ist für den Fehler egal (Betrag), darf aber nie spiegeln: Diagonale positiv, Matrix positiv definit
    if not full:
        W = np.diag(np.abs(np.diag(W)))
    elif np.trace(W) < 0:
        W = -W
    before = float(np.linalg.norm(M - b0, axis=1).std() / r0)
    after = float((np.linalg.norm((M - b) @ W.T, axis=1)).std() / r0)
    return b, W, r0, before, after


def coverage(M, b):
    v = unit(M - b)
    cnt = {}
    for s in itertools.product([1, -1], repeat=3):
        cnt[s] = int(((v * np.array(s)) > 0.25).all(axis=1).sum())
    ok = sum(1 for c in cnt.values() if c >= max(10, 0.005 * len(v)))
    return ok, cnt


def align_mag(a_hat, m_cal):
    """Welche Achsenzuordnung P (Vertauschung, Vorzeichen, auch Spiegelung) legt das Magnetometer in den Beschleunigungsrahmen?
    Mass: der Winkel zwischen Schwerkraft und Magnetfeld (Inklination) muss in allen Lagen gleich bleiben UND das Feld muss
    nach unten zeigen (Skalarprodukt mit 'oben' negativ, nördliche Halbkugel). Der LSM9DS1 hat das Magnetometer gegenüber
    Beschleunigung und Gyro gespiegelt (eine Achse umgekehrt), darum zählen auch Zuordnungen mit Determinante -1.
    Rückgabe: (Liste der Kandidaten mit Feld nach unten, nach Streuung sortiert; bester Kandidat mit Feld nach oben)."""
    good, bad = [], []
    for P in list(proper_rotations()) + list(mirrored_candidates()):
        mm = unit(m_cal @ P.T)
        c = (a_hat * mm).sum(1)
        (good if c.mean() < 0 else bad).append((float(c.std()), float(c.mean()), P))
    good.sort(key=lambda t: t[0])
    bad.sort(key=lambda t: t[0])
    return good, bad[0]


def fit_rotation(a_ls, m_ls, d, mask):
    """Drehung R: Rahmen des LSM9DS1 → Bootrahmen (= Rahmen des Referenzsensors). Aus Schwerkraft und (wenn da) Magnetfeld."""
    ok = mask & ~np.isnan(d["ref_roll"]) & ~np.isnan(d["ref_pitch"])
    if ok.sum() < 30:
        return None
    best = None
    # Die Euler-Winkel der Referenz gelten als bekannt (rechtshändig, Roll um X, Pitch um Y). Eine Vorzeichen-Suche würde eine Spiegelung
    # des Chips als Vorzeichenfehler der Referenz tarnen und alle Richtungen im falschen Drehsinn liefern. Darum: Vorzeichen fest,
    # Drehung allgemein (auch gespiegelt) anpassen.
    for sr, sp in [(1, 1)]:
        u = up_from_roll_pitch(sr * d["ref_roll"][ok], sp * d["ref_pitch"][ok]) @ REF_TO_BOAT.T
        A, B = a_ls[ok], u
        cands = [(A, B, False)]                                              # nur Schwerkraft
        if not np.isnan(d["ref_mx"][ok]).any():
            mr = unit(np.stack([d["ref_mx"][ok], d["ref_my"][ok], d["ref_mz"][ok]], 1) @ REF_TO_BOAT.T)
            cands.append((np.vstack([A, m_ls[ok]]), np.vstack([B, mr]), True))   # Schwerkraft und Magnetfeld
        fits = []
        for AA, BB, used_mag in cands:
            R, S = kabsch(AA, BB, proper=False)
            # Güte immer an der Schwerkraft gemessen (die Magnetwerte beider Sensoren können einzeln schlecht kalibriert sein)
            err = angle_deg(A @ R.T, u)
            fits.append((float(np.median(err)), sr, sp, R, S, err, int(ok.sum()), used_mag))
        cand = fits[0]
        if len(fits) > 1 and fits[1][0] <= fits[0][0] + 1.0:                # mit Magnetfeld, wenn die Schwerkraft nicht merklich leidet
            cand = fits[1]
        if best is None or cand[0] < best[0]:
            best = cand
    return best


# --------------------------------------------------------------------------------------
#  Aufnahme
# --------------------------------------------------------------------------------------
class BoatReader(threading.Thread):
    def __init__(self, port, baud=921600):
        super().__init__(daemon=True)
        import serial
        self.ser = serial.Serial(port, baud, timeout=0.2)
        self.ser.reset_input_buffer()                                       # alte Daten im Puffer verwerfen
        self.rows = []
        self.info = []
        self.temp = float("nan")
        self.run_flag = True
        self.lock = threading.Lock()

    def run(self):
        buf = b""
        while self.run_flag:
            try:
                chunk = self.ser.read(4096)
            except Exception as e:                                           # noqa: BLE001
                self.info.append(f"Serialfehler: {e}")
                break
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                self._line(line.decode("ascii", "replace").strip(), time.time())

    def _line(self, s, t):
        if s.startswith("I,"):
            p = s.split(",")
            if len(p) == 12:
                try:
                    v = [float(x) for x in p[1:]]
                except ValueError:
                    return
                with self.lock:
                    self.rows.append((t, *v))
        elif s.startswith("T,"):
            try:
                self.temp = float(s[2:])
            except ValueError:
                pass
        elif s.startswith("H,") or s.startswith("#"):
            self.info.append(s)

    def snapshot(self):
        with self.lock:
            return list(self.rows)

    def stop(self):
        self.run_flag = False
        time.sleep(0.3)
        self.ser.close()


class RefReader(threading.Thread):
    def __init__(self, base):
        super().__init__(daemon=True)
        self.url = base.rstrip("/") + "/api/latest"
        self.rows = []
        self.err = None
        self.run_flag = True
        self.north_set = None

    def run(self):
        while self.run_flag:
            t0 = time.time()
            try:
                with urllib.request.urlopen(self.url, timeout=0.5) as r:
                    j = json.loads(r.read().decode())
                age = float(j.get("age_s") or 0.0)
                mm = j.get("mag_mg") or [float("nan")] * 3
                self.north_set = bool(j.get("north_set"))
                face = FACE_DEG.get(str(j.get("facing", "+Y")), 0.0)
                self.rows.append((t0 - age, float(j.get("heading", float("nan"))), float(j.get("roll", float("nan"))),
                                  float(j.get("pitch", float("nan"))), *[float(x) for x in mm], face))
                self.err = None
            except Exception as e:                                           # noqa: BLE001
                self.err = str(e)
            time.sleep(max(0.0, 0.02 - (time.time() - t0)))


def merge(boat_rows, ref_rows):
    ref = np.array(ref_rows) if ref_rows else np.zeros((0, 8))
    out = []
    for r in boat_rows:
        if len(ref):
            i = int(np.searchsorted(ref[:, 0], r[0]))
            cand = [j for j in (i - 1, i) if 0 <= j < len(ref)]
            j = min(cand, key=lambda k: abs(ref[k, 0] - r[0]))
            rr = tuple(ref[j]) if abs(ref[j, 0] - r[0]) < 0.15 else (float("nan"),) * 8
        else:
            rr = (float("nan"),) * 8
        out.append(tuple(r) + rr)
    return out


def cmd_record(a):
    boat = BoatReader(a.port, a.baud)
    boat.start()
    ref = None
    if not a.no_ref:
        ref = RefReader(a.ref)
        ref.start()
    print(f"Aufnahme {a.seconds:.0f} s. Das Boot (bzw. den Aufbau) langsam in ALLE Richtungen drehen und kippen:")
    print("  aufrecht, auf die Seite, auf den Kopf, alle Kanten, dazu eine volle Drehung flach. Weg von Metall.\n")
    t0 = time.time()
    last = 0
    try:
        while time.time() - t0 < a.seconds:
            time.sleep(0.25)
            if time.time() - last > 1.0:
                last = time.time()
                rows = boat.snapshot()
                n = len(rows)
                rate = n / max(time.time() - t0, 1e-3)
                s = f"\r{time.time() - t0:5.0f}/{a.seconds:.0f} s  Boot: {n} Zeilen ({rate:4.0f}/s)"
                if n > 50:
                    M = np.array([[r[8], r[9], r[10]] for r in rows])
                    s += f"  Mag-Spanne X {np.ptp(M[:, 0]):.2f} Y {np.ptp(M[:, 1]):.2f} Z {np.ptp(M[:, 2]):.2f} G"
                if ref is not None:
                    s += f"  Ref: {len(ref.rows)}" + (f" (Fehler: {ref.err[:30]})" if ref.err else "")
                print(s + "   ", end="", flush=True)
    except KeyboardInterrupt:
        print("\nabgebrochen, speichere was da ist")
    rows = boat.snapshot()
    info = list(boat.info)
    boat.stop()
    if ref is not None:
        ref.run_flag = False
    if not rows:
        print("\nKeine Daten vom Boot-ESP. Port, Baudrate (921600) und ob die Test-Firmware läuft prüfen.")
        for i in info[-5:]:
            print(" ", i)
        return 1
    merged = merge(rows, ref.rows if ref is not None else [])
    # us-Spalte ist die ESP-Zeit; t = PC-Zeit
    out = a.out or time.strftime("rec_%Y%m%d_%H%M%S.csv")
    save_csv(out, merged)
    have_ref = sum(1 for r in merged if not math.isnan(r[13]))
    print(f"\n{len(merged)} Zeilen gespeichert: {out}  (davon mit Referenz: {have_ref})")
    if ref is not None and ref.north_set is False:
        print("Hinweis: In der Referenz ist Norden NICHT gesetzt. Das Heading der Referenz ist dann nur vorläufig.")
    for i in info[:3]:
        print(" ", i)
    return 0


# --------------------------------------------------------------------------------------
#  check: Zustand der Rohdaten
# --------------------------------------------------------------------------------------
def cmd_check(a):
    boat = BoatReader(a.port, a.baud)
    boat.start()
    print(f"Prüfung {a.seconds:.0f} s: Aufbau flach hinlegen und NICHT berühren.")
    time.sleep(a.seconds)
    rows = boat.snapshot()
    info = list(boat.info)
    temp = boat.temp
    boat.stop()
    if len(rows) < 20:
        print("Zu wenige Daten:", len(rows), info[-3:])
        return 1
    R = np.array(rows)
    t = R[:, 0]
    A, G, Mg = R[:, 2:5], R[:, 5:8], R[:, 8:11]
    mnew = R[:, 11]
    rate = (len(R) - 1) / ((R[-1, 1] - R[0, 1]) / 1e6)                    # aus der ESP-Zeit (µs), nicht aus der PC-Ankunftszeit
    print(f"\nZeilenrate: {rate:.1f}/s    Chip-Temperatur: {temp:.1f} °C")
    for i in info[:2]:
        print(" ", i)
    na = np.linalg.norm(A, axis=1)
    print(f"Beschleunigung |a|: {na.mean():.4f} g  (Soll ≈ 1.000; Abweichung {abs(na.mean() - 1) * 100:.1f} %)   Rauschen {A.std(0).round(5)} g")
    print(f"   Mittel pro Achse: {A.mean(0).round(4)} g")
    print(f"Gyro-Bias: {G.mean(0).round(3)} °/s   Rauschen {G.std(0).round(3)} °/s")
    nm = np.linalg.norm(Mg, axis=1)
    print(f"Magnetfeld |m|: {nm.mean():.4f} G   (Erdfeld in der Schweiz ≈ 0.48 G, im Boot mit Eisen anders)   Rauschen {Mg.std(0).round(5)} G")
    print(f"Magnet-Aktualisierungen: {mnew.sum() / (t[-1] - t[0]):.1f}/s")
    warn = []
    if abs(na.mean() - 1) > 0.05:
        warn.append("Beschleunigung weicht mehr als 5 % von 1 g ab: Skala/Bereich prüfen")
    if np.abs(G.mean(0)).max() > 5:
        warn.append("Gyro-Bias gross (> 5 °/s): Aufbau bewegt oder Chip ungewöhnlich")
    if mnew.sum() / (t[-1] - t[0]) < 20:
        warn.append("Magnet liefert weniger als 20 neue Werte/s")
    if rate < 0.8 * 50:
        warn.append("Zeilenrate deutlich unter dem Soll")
    print("\n" + ("\n".join("! " + w for w in warn) if warn else "Keine Auffälligkeiten in den Rohdaten."))
    return 0


# --------------------------------------------------------------------------------------
#  analyze
# --------------------------------------------------------------------------------------
def analyze(d, verbose=True, force_diag=False, log=None):
    P = log if log else (print if verbose else (lambda *x, **k: None))
    n = len(d["t"])
    A = accel(d)
    Mg = mag(d)
    m_new = d["mnew"] > 0.5
    Gy = gyro(d)
    mask = static_mask(d)
    acc_off = np.zeros(3)
    acc_scale = np.ones(3)
    P(f"{n} Zeilen, davon {int(mask.sum())} ruhig (für Schwerkraft-Auswertung), Magnet-Werte (neu): {int(m_new.sum())}")
    if m_new.sum() < 200:
        raise SystemExit("Zu wenige Magnet-Messungen für die Kalibrierung (mindestens etwa 200, besser 2000).")

    # 0) Beschleunigung: Nullpunkt und Skala je Achse (ruhig = |a| muss 1 g sein)
    if mask.sum() >= 200:
        ba, Wa, ra, bef, aft = fit_mag(A[mask], full=False)
        okc, _ = coverage(A[mask], ba)
        if okc >= 6:
            acc_off = ba
            acc_scale = np.diag(Wa) / ra                              # auf 1 g normiert
            A = (A - acc_off) * acc_scale
            P("\n== Beschleunigung ==")
            P(f"  Nullpunkt {acc_off.round(4)} g, Skala {acc_scale.round(4)}   |a| Streuung vorher {bef * 100:.2f} %, nachher {aft * 100:.2f} %   (Lagen: {okc}/8 Oktanten)")
        else:
            P(f"\n== Beschleunigung ==\n  Zu wenige Lagen ({okc}/8 Oktanten, mind. 6) für Nullpunkt und Skala: nicht kalibriert. Aufnahme mit allen Seiten nach unten wiederholen.")
    # 1) Magnetometer: Hard-/Soft-Iron
    Mu = Mg[m_new]
    b0_, _, _, _, _ = fit_mag(Mu, full=False)
    ok_cov, cnt = coverage(Mu, b0_)
    full = ok_cov >= 7 and not force_diag
    b, W, r0, before, after = fit_mag(Mu, full=full)
    P("\n== Magnetometer (Rohachsen des Chips) ==")
    P(f"  Modell: " + ("volle Soft-Iron-Matrix (Lagen über die ganze Kugel)" if full else "Versatz + Skala je Achse (zu wenig Lagen für die volle Matrix)"))
    P(f"  Hard-Iron-Versatz b = {b.round(4)} G")
    P(f"  Feldstärke nach Kalibrierung: {r0:.3f} G")
    P(f"  Abweichung der Feldstärke (Std/Mittel): vorher {before * 100:.1f} %, nachher {after * 100:.1f} %"
      + ("   (gut)" if after < 0.03 else "   (UNSICHER: noch einmal aufnehmen, mehr Lagen)"))
    P(f"  Abdeckung: {ok_cov}/8 Oktanten der Richtungen belegt" + ("" if ok_cov >= 7 else "   (begrenzt: ohne Kopfstand/Kippen auf alle Seiten bleibt die Kalibrierung ungenauer)"))
    m_cal_all = (Mg - b) @ W.T

    # 2) Achsenlage Magnetometer gegen Beschleunigung (Inklination konstant)
    ms = mask & True
    a_hat = unit(A[ms])
    m_hat = m_cal_all[ms]
    if ms.sum() < 100:
        raise SystemExit("Zu wenige ruhige Lagen (Beschleunigung ≈ 1 g, Gyro ruhig). Langsamer drehen, kurze Pausen in den Lagen.")
    res, mir = align_mag(a_hat, m_hat)
    (s1, mean1, Pm), (s2, mean2, _) = res[0], res[1]
    dip = math.degrees(math.asin(min(1, abs(mean1))))
    P("\n== Achsenlage des Magnetometers im Beschleunigungsrahmen ==")
    P(f"  beste Zuordnung P (Streuung des Winkels Schwerkraft/Feld: {math.degrees(math.asin(min(1, s1))):.2f}°):")
    P("  " + "\n  ".join(str(r.astype(int).tolist()) for r in Pm))
    P(f"  zweitbeste Streuung: {math.degrees(math.asin(min(1, s2))):.2f}°   (je grösser der Abstand, desto sicherer)")
    P(f"  Inklination des Feldes aus den Daten: {dip:.0f}°   (Bern ≈ 63°)   Mittelwert Skalarprodukt {mean1:+.3f} (Soll < 0)")
    if round(np.linalg.det(Pm)) < 0:
        P("  Hinweis: Das Magnetometer ist gegenüber der Beschleunigung GESPIEGELT (eine Achse umgekehrt). Das ist beim LSM9DS1 normal.")
    if mir[0] < s1 * 0.8:
        P("  ! Eine Zuordnung mit Feld nach OBEN passt klar besser: Vorzeichen oder Achsen prüfen (Südhalbkugel? Beschleunigung falsch herum?).")

    m_al = m_cal_all @ Pm.T                      # Magnetfeld im Beschleunigungsrahmen (Chip-Achsen)

    # 3) Einbaulage gegen die Referenz
    R = LSM_TO_BOAT_EXPECTED.copy()
    ref_sign = [1, 1]
    heading_offset = 0.0
    quality = {}
    fitres = fit_rotation(A, m_al, d, mask)
    if fitres is None:
        P("\n== Einbaulage ==\n  Keine Referenz-Daten: es gilt die Erwartung (Chip-X vorne, Z oben). Heading-Versatz bleibt 0.")
    else:
        med, sr, sp, R, S, err, nref, used_mag = fitres
        P('  (Drehung aus Schwerkraft ' + ('und Magnetfeld' if used_mag else 'allein; die Magnetwerte beider Sensoren passten nicht zusammen') + ')')
        P("\n== Einbaulage (Chip-Rahmen → Bootrahmen X rechts, Y vorne, Z oben) ==")
        P(f"  Drehung R (aus {nref} Lagen mit Referenz; Winkelfehler Median {med:.1f}°, 95 % {np.percentile(err, 95):.1f}°):")
        P("  " + "\n  ".join(str(np.round(r, 3).tolist()) for r in R))
        P(f"  nächste Achsenzuordnung: " + "; ".join(f"Boot-{'XYZ'[i]} = {'+-'[int(R[i, np.argmax(np.abs(R[i]))] < 0)]}Chip-{'XYZ'[int(np.argmax(np.abs(R[i])))]}" for i in range(3)))
        P(f"  Vorzeichen der Referenz-Winkel (Roll, Pitch): ({sr:+d}, {sp:+d}),  kleinster Singulärwert {S.min():.2f}"
          + ("   (Lagen zu ähnlich: mehr kippen!)" if S.min() < 5 else ""))
        if med > 4:
            P("  ! Winkelfehler gross: Referenz-Roll/Pitch oder Zuordnung zweifelhaft (siehe Hinweis im test_kompass zum eingefrorenen Gyro).")
        quality["rotation_median_err_deg"] = med
        ref_sign = [sr, sp]
        dev = math.degrees(math.acos(max(-1, min(1, (np.trace(LSM_TO_BOAT_EXPECTED.T @ R) - 1) / 2))))
        P(f"  Abweichung von der Erwartung (Chip-X vorne, Z oben, Y links): {dev:.1f}°" + ("" if dev < 15 else "   ← Einbau anders als angenommen? Z nach unten oder anders gedreht"))
        quality["rotation_vs_expected_deg"] = dev

    # 4) Heading und Vergleich
    u_b = unit(A @ R.T)
    m_b = m_al @ R.T
    hd = heading_from(u_b, m_b)
    rr, pp = roll_pitch_from_up(u_b)
    have = ~np.isnan(d["ref_heading"]) & m_new
    face = np.where(np.isnan(d["ref_face"]), 0.0, d["ref_face"])
    ref_head = (d["ref_heading"] + 180.0 - face) % 360.0                  # Heading der Boot-Vorwärtsachse (= −Y der Referenz)
    P("\n== Heading ==")
    if have.sum() > 50:
        diff = wrap180(ref_head[have] - hd[have])
        # nur Lagen mit kleiner Neigung (wie im Boot): bei grosser Neigung unterscheidet sich das Euler-Yaw der Referenz vom Heading der Bug-Achse
        flat = (np.abs(rr[have]) < 15) & (np.abs(pp[have]) < 15)
        dd = diff[flat] if flat.sum() > 50 else diff
        heading_offset = circ_mean_deg(dd)
        e = wrap180(dd - heading_offset)
        P(f"  Versatz Referenz − LSM (konstant): {heading_offset:+.1f}°   (enthält Einbauwinkel, Missweisung und wie Norden in der Referenz gesetzt wurde)")
        P(f"  Restfehler nach Abzug des Versatzes: Std {e.std():.2f}°, 95 % {np.percentile(np.abs(e), 95):.2f}°, max {np.abs(e).max():.2f}°  (aus {len(e)} Werten)")
        hh = hd[have][flat] if flat.sum() > 50 else hd[have]
        X = np.stack([np.ones_like(hh), np.cos(np.radians(hh)), np.sin(np.radians(hh)), np.cos(np.radians(2 * hh)), np.sin(np.radians(2 * hh))], 1)
        coef, *_ = np.linalg.lstsq(X, e, rcond=None)
        P(f"  Fehlerform: 1×Heading-Anteil {math.hypot(coef[1], coef[2]):.2f}° (Hard-Iron-Rest), 2×Heading-Anteil {math.hypot(coef[3], coef[4]):.2f}° (Soft-Iron-Rest)")
        quality.update(heading_err_std_deg=float(e.std()), heading_err_p95_deg=float(np.percentile(np.abs(e), 95)))
        # Fehler nach Heading in 12 Sektoren
        P("  Fehler je Richtung (Mittel in 12 Sektoren zu 30°):")
        s = ""
        for k in range(12):
            sel = (hh >= k * 30) & (hh < (k + 1) * 30)
            s += f"   {k * 30:3d}°: " + (f"{e[sel].mean():+5.1f}°" if sel.sum() > 5 else "  –  ")
            if k % 4 == 3:
                P(" " + s)
                s = ""
    else:
        P("  Ohne Referenz-Heading: kein Vergleich möglich. Heading unten ist magnetisch, Einbauwinkel offen.")
    # Gyro-Bias aus ruhigen Stellen
    still = static_mask(d) & (np.linalg.norm(Gy, axis=1) < 2.5)
    gbias = np.median(Gy[still], axis=0) if still.sum() > 30 else np.zeros(3)
    quality["gyro_bias_samples"] = int(still.sum())
    M_total = R @ Pm @ W                         # Roh-Mag minus b → Feld im Bootrahmen (Gauss)
    cal = {
        "version": 1,
        "created": datetime.datetime.now().isoformat(timespec="seconds"),
        "samples": int(n),
        "boat_frame": "X rechts, Y vorne, Z oben",
        "mag_offset_gauss": [float(x) for x in b],
        "mag_to_boat": [[float(x) for x in row] for row in M_total],
        "acc_gyro_to_boat": [[float(x) for x in row] for row in R],        # nur Beschleunigung (kann gespiegelt sein)
        "gyro_to_boat": [[float(x) for x in row] for row in (R @ Pm)],     # Gyro (Chip-Achsen wie das Magnetometer) -> Boot, eine echte Drehung
        "acc_offset_g_chip_axes": [float(x) for x in acc_off],
        "acc_scale_chip_axes": [float(x) for x in acc_scale],
        "gyro_bias_dps_chip_axes": [float(x) for x in gbias],
        "heading_offset_deg": float(heading_offset),
        "ref_roll_pitch_sign": [int(x) for x in ref_sign],
        "field_gauss": float(r0),
        "mag_sphere_error_pct": float(after * 100),
        "quality": quality,
    }
    return cal



def refine_flat(cal, d, log=print):
    """Feinabgleich des Magnetometers aus einer flachen, vollen Drehung (Richtungstest): in der Waagrechten liegen die Feldwerte auf einem
    Kreis. Mittelpunkt und Form (Ellipse) dieses Kreises liefern Hard- und Soft-Iron in der Waagrechten, genauer als die Kippaufnahme,
    die waagrecht kaum Richtungen sieht. Gibt eine neue Kalibrierung zurück oder None."""
    a = (accel(d) - np.array(cal.get("acc_offset_g_chip_axes", [0, 0, 0]))) * np.array(cal.get("acc_scale_chip_axes", [1, 1, 1]))
    u = unit(a @ np.array(cal["acc_gyro_to_boat"]).T)
    rr, pp = roll_pitch_from_up(u)
    flat = (np.abs(rr) < 15) & (np.abs(pp) < 15)
    M = np.array(cal["mag_to_boat"])
    b = np.array(cal["mag_offset_gauss"])
    mb = (mag(d) - b) @ M.T
    mh = mb - (mb * u).sum(1, keepdims=True) * u
    P2 = mh[flat][:, :2]
    if len(P2) < 200:
        log("Feinabgleich übersprungen: zu wenige flache Werte (%d)." % len(P2))
        return None
    ang = np.degrees(np.arctan2(P2[:, 1] - P2[:, 1].mean(), P2[:, 0] - P2[:, 0].mean()))
    cover = len(np.unique((ang // 45).astype(int)))
    if cover < 8:
        log("Feinabgleich übersprungen: die Drehung deckt nur %d von 8 Richtungssektoren ab." % cover)
        return None
    c0 = (P2.min(0) + P2.max(0)) / 2
    r0 = float(np.linalg.norm(P2 - c0, axis=1).mean())

    def unpack(q):
        return q[:2], np.array([[q[2], q[3]], [q[3], q[4]]])

    def resid(q):
        c, W = unpack(q)
        return np.linalg.norm((P2 - c) @ W.T, axis=1) - r0

    sol = least_squares(resid, np.r_[c0, 1.0, 0.0, 1.0], method="trf")
    c, W = unpack(sol.x)
    if np.trace(W) < 0:
        W = -W
    A3 = np.eye(3)
    A3[:2, :2] = W
    c3 = np.array([c[0], c[1], 0.0])
    before = float(np.linalg.norm(P2 - c0, axis=1).std() / r0)
    after = float(np.linalg.norm((P2 - c) @ W.T, axis=1).std() / r0)
    log("Feinabgleich (waagrechte Drehung): Kreis-Streuung vorher %.1f %%, nachher %.1f %%, Versatz des Mittelpunkts %.3f G, Achsen-Verhältnis %.2f"
        % (before * 100, after * 100, float(np.linalg.norm(c)), float(np.linalg.eigvalsh(W).max() / np.linalg.eigvalsh(W).min())))
    new = dict(cal)
    new["mag_to_boat"] = [[float(x) for x in row] for row in (A3 @ M)]
    new["mag_offset_gauss"] = [float(x) for x in (b + np.linalg.solve(M, c3))]
    new["refined_from_flat_rotation"] = True
    return new


def from_rows(rows):
    """Zeilen (Reihenfolge wie COLS) -> dict von Arrays, wie load_csv."""
    arr = np.array(rows, dtype=float).reshape(-1, len(COLS))
    return {c: arr[:, i] for i, c in enumerate(COLS)}


def apply_cal_arrays(cal, d):
    """Kalibrierung auf eine ganze Aufnahme anwenden: gibt Bootrahmen-Werte zurueck."""
    a = (accel(d) - np.array(cal.get("acc_offset_g_chip_axes", [0, 0, 0]))) * np.array(cal.get("acc_scale_chip_axes", [1, 1, 1]))
    u = unit(a @ np.array(cal["acc_gyro_to_boat"]).T)
    mb = (mag(d) - np.array(cal["mag_offset_gauss"])) @ np.array(cal["mag_to_boat"]).T
    hd = heading_from(u, mb)
    if cal.get("heading_swing"):
        hd = (hd + swing_eval(cal["heading_swing"], hd)) % 360.0
    rr, pp = roll_pitch_from_up(u)
    return hd, rr, pp, u


def swing_basis(h, order=2):
    r_ = np.radians(h)
    cols = []
    for j in range(1, order + 1):
        cols += [np.cos(j * r_), np.sin(j * r_)]
    return np.stack(cols, -1)


def swing_eval(coef, h):
    """Kompass-Deviationstabelle: Korrektur in Grad als Fourier-Reihe (cos1, sin1, cos2, sin2) des gemessenen Kurses h. Ohne konstanten Anteil."""
    c = np.asarray(coef, dtype=float)
    return swing_basis(np.asarray(h, dtype=float), len(c) // 2) @ c


def fit_swing(hd, truth, order=2):
    """Passt die Deviationstabelle an: Fehler (wahr - gemessen) als Funktion des gemessenen Kurses. Rückgabe (Konstante, Koeffizienten)."""
    e = wrap180(truth - hd)
    X = np.hstack([np.ones((len(hd), 1)), swing_basis(hd, order)])
    c, *_ = np.linalg.lstsq(X, e, rcond=None)
    return float(c[0]), [float(x) for x in c[1:]]


def gyro_truth(cal, d, hd, ref_head, P=print):
    """Wahrer Kurs aus dem Gyro des Chips (nicht aus dem Referenzsensor, dessen Yaw sich bei langsamer Drehung als unzuverlässig gezeigt hat:
    Gesamtdrehung zwischen 322 und 360 Grad bei derselben Drehung). Anker: der gesetzte Anfangskurs. Der Gyro-Bias wird aus den ruhigen
    Stellen der Aufnahme geschätzt (Boot steht, Kurs ändert sich nicht), der Massstab so, dass die Drehung am Ende wieder 360 Grad ergibt,
    wenn das Boot zur Anfangsrichtung zurückkehrt."""
    if "gyro_to_boat" not in cal:
        return None
    g = (gyro(d) - np.array(cal.get("gyro_bias_dps_chip_axes", [0, 0, 0]))) @ np.array(cal["gyro_to_boat"]).T
    gz = -g[:, 2]                                                   # Uhrzeigersinn positiv, Grad/s
    n = len(gz)
    t = d["us"] / 1e6
    dt = (t[-1] - t[0]) / max(n - 1, 1)
    if dt <= 0:
        dt = 0.02
    k = max(int(1.0 / dt), 5)
    uh = np.degrees(np.unwrap(np.radians(hd)))
    quiet = np.zeros(n, bool)
    quiet[k:-k] = (np.abs(uh[2 * k:] - uh[:-2 * k]) < 1.5) & (np.abs(gz[k:-k]) < 3.0)
    if quiet.sum() > 50:
        bias = float(np.median(gz[quiet]))
        gz = gz - bias
    else:
        bias = 0.0
    cum = np.concatenate([[0.0], np.cumsum(0.5 * (gz[1:] + gz[:-1]) * dt)])
    total = float(cum[-1])
    s = 1.0
    if abs(total - 360.0) < 25.0:
        s = 360.0 / total
    h0 = circ_mean_deg(ref_head[:25])
    P("Wahrer Kurs aus dem Gyro: Gesamtdrehung %.0f Grad%s, Gyro-Bias-Korrektur %+.2f Grad/s (aus %d ruhigen Werten)%s" % (
        total, " (auf 360 skaliert)" if s != 1.0 else " (nicht auf 360 skaliert: Drehung nicht ganz herum?)", bias, int(quiet.sum()),
        "" if abs(total - 360) < 25 else "   WARNUNG: Drehung weicht stark von einer vollen Runde ab"))
    out = (h0 + s * cum) % 360.0
    return out


def evaluate(cal, d, kind="heading", log=print):
    """Pruefen einer fertigen Kalibrierung an einer neuen Aufnahme gegen die Referenz.
    kind='heading': Richtung (flach drehen), kind='tilt': Roll und Pitch. Gibt Kennzahlen zurueck."""
    P = log
    hd, rr, pp, u = apply_cal_arrays(cal, d)
    face = np.where(np.isnan(d["ref_face"]), 0.0, d["ref_face"])
    out = {"kind": kind, "n": int(len(hd))}
    if kind == "heading":
        ref_head = (d["ref_heading"] + 180.0 - face) % 360.0
        gt = gyro_truth(cal, d, hd, ref_head, P)
        if gt is not None:
            ref_head = gt
        have = ~np.isnan(ref_head) & (d["mnew"] > 0.5)
        flat = have & (np.abs(rr) < 15) & (np.abs(pp) < 15)
        if flat.sum() < 50:
            P("Zu wenige flache Lagen mit Referenz (%d). Boot flach halten und die Referenz-Verbindung prüfen." % int(flat.sum()))
            out["ok"] = False
            return out
        diff = wrap180(ref_head[flat] - hd[flat])
        off = circ_mean_deg(diff)
        e = wrap180(diff - off)
        out.update(ok=True, offset_deg=float(off), std_deg=float(e.std()), p95_deg=float(np.percentile(np.abs(e), 95)),
                   max_deg=float(np.abs(e).max()), used=int(flat.sum()))
        P("Versatz Referenz - LSM: %+.1f Grad (Einbau, Missweisung, Norden der Referenz)" % off)
        P("Restfehler nach Abzug des Versatzes: Std %.2f Grad, 95 Prozent %.2f Grad, max %.2f Grad (aus %d Werten)" % (e.std(), np.percentile(np.abs(e), 95), np.abs(e).max(), flat.sum()))
        hh = hd[flat]
        sectors = []
        for k in range(12):
            sel = (hh >= k * 30) & (hh < (k + 1) * 30)
            sectors.append(float(e[sel].mean()) if sel.sum() > 5 else None)
        out["sectors"] = sectors
        out["curve"] = [[float(a), float(b)] for a, b in zip(hh[::5], e[::5])]
        # Drehsinn-Probe mit dem Gyro: bei Drehung im Uhrzeigersinn muss der Kurs steigen
        if "gyro_to_boat" in cal:
            gb = (gyro(d) - np.array(cal.get("gyro_bias_dps_chip_axes", [0, 0, 0]))) @ np.array(cal["gyro_to_boat"]).T
            t = d["us"] / 1e6
            dt = (t[-1] - t[0]) / max(len(t) - 1, 1)
            if dt <= 0:
                dt = 0.02
            gyro_cw = float(-np.sum(gb[:, 2]) * dt)                       # Z oben, gegen den Uhrzeigersinn positiv
            head_cw = float(np.degrees(np.unwrap(np.radians(hd)))[-1] - np.degrees(np.unwrap(np.radians(hd)))[0])
            out.update(gyro_turn_deg=gyro_cw, heading_turn_deg=head_cw)
            P("Drehung laut Gyro: %+.0f Grad, laut Kurs: %+.0f Grad (Uhrzeigersinn positiv)%s" % (
                gyro_cw, head_cw, "" if gyro_cw * head_cw > 0 else "   ← VORZEICHEN WIDERSPRÜCHLICH: Kurs läuft im falschen Drehsinn"))
        P("Fehler je Richtung (Mittel in 12 Sektoren zu 30 Grad): " + "  ".join(("%d:%+.1f" % (k * 30, v)) if v is not None else ("%d:-" % (k * 30)) for k, v in enumerate(sectors)))
    else:
        sr, sp = cal.get("ref_roll_pitch_sign", [1, 1])
        ok = ~np.isnan(d["ref_roll"]) & ~np.isnan(d["ref_pitch"])
        if ok.sum() < 50:
            P("Zu wenige Werte mit Referenz.")
            out["ok"] = False
            return out
        uref = up_from_roll_pitch(sr * d["ref_roll"][ok], sp * d["ref_pitch"][ok]) @ REF_TO_BOAT.T
        r_ref, p_ref = roll_pitch_from_up(uref)
        er, ep = rr[ok] - r_ref, pp[ok] - p_ref
        ang = angle_deg(u[ok], uref)
        out.update(ok=True, roll_std_deg=float(er.std()), pitch_std_deg=float(ep.std()), roll_bias_deg=float(er.mean()), pitch_bias_deg=float(ep.mean()),
                   angle_p95_deg=float(np.percentile(ang, 95)), roll_range=[float(rr.min()), float(rr.max())], pitch_range=[float(pp.min()), float(pp.max())], used=int(ok.sum()))
        P("Roll: Versatz %+.2f Grad, Streuung %.2f Grad; Pitch: Versatz %+.2f Grad, Streuung %.2f Grad (aus %d Werten)" % (er.mean(), er.std(), ep.mean(), ep.std(), ok.sum()))
        P("Winkel zwischen den beiden Schwerkraft-Richtungen: 95 Prozent unter %.2f Grad" % np.percentile(ang, 95))
        P("Erreichte Neigung: Roll %.0f bis %.0f Grad, Pitch %.0f bis %.0f Grad" % (rr.min(), rr.max(), pp.min(), pp.max()))
    return out


def cpp_snippet(cal):
    def mat(name, M):
        rows = ",\n".join("    {" + ", ".join(f"{x:.6f}f" for x in r) + "}" for r in M)
        return f"static const float {name}[3][3] = {{\n{rows}\n}};"
    s = ["// aus tools/imu_tool.py analyze  (" + cal["created"] + ", " + str(cal["samples"]) + " Zeilen)",
         "// Bootrahmen: X rechts, Y vorne, Z oben.  Heading = Richtung der Y-Achse, 0 = Norden, im Uhrzeigersinn.",
         "static const float MAG_OFFSET[3] = {" + ", ".join(f"{x:.5f}f" for x in cal["mag_offset_gauss"]) + "};   // gauss, Chip-Achsen",
         mat("MAG_TO_BOAT", cal["mag_to_boat"]) + "   // Feld_Boot = MAG_TO_BOAT * (m_roh - MAG_OFFSET)",
         mat("ACC_TO_BOAT", cal["acc_gyro_to_boat"]) + "   // Beschleunigung Chip -> Boot (gegenüber Gyro/Magnetometer gespiegelt!)",
         mat("GYRO_TO_BOAT", cal["gyro_to_boat"]) + "   // Gyro (dps) Chip -> Boot",
         "static const float ACC_OFFSET_G[3] = {" + ", ".join(f"{x:.5f}f" for x in cal["acc_offset_g_chip_axes"]) + "};   // g, Chip-Achsen: a = (a_roh - ACC_OFFSET_G) * ACC_SCALE",
         "static const float ACC_SCALE[3] = {" + ", ".join(f"{x:.5f}f" for x in cal["acc_scale_chip_axes"]) + "};",
         "static const float GYRO_BIAS_DPS[3] = {" + ", ".join(f"{x:.3f}f" for x in cal["gyro_bias_dps_chip_axes"]) + "};  // Chip-Achsen, nur Startwert (driftet mit der Temperatur)",
         f"static const float HEADING_OFFSET_DEG = {cal['heading_offset_deg']:.2f}f;   // zu addieren (Einbau + Missweisung + Referenz-Norden)"]
    if cal.get("heading_swing"):
        s.append("static const float HEADING_SWING[4] = {" + ", ".join(f"{x:.4f}f" for x in cal["heading_swing"]) + "};   // Deviation in Grad: dh = c0*cos(h)+c1*sin(h)+c2*cos(2h)+c3*sin(2h), h = gemessener Kurs; Kurs = h + dh + HEADING_OFFSET_DEG")
    return "\n".join(s)


def cmd_analyze(a):
    d = load_csv(a.file)
    cal = analyze(d, force_diag=a.diag)
    out = a.out or os.path.join(os.path.dirname(os.path.abspath(a.file)), "cal_lsm9ds1.json")
    with open(out, "w") as f:
        json.dump(cal, f, indent=2)
    print(f"\nKalibrierung gespeichert: {out}\n\nFür die Firmware:\n")
    print(cpp_snippet(cal))
    return 0


# --------------------------------------------------------------------------------------
#  live
# --------------------------------------------------------------------------------------
def apply_cal(cal, row):
    a = (np.array(row[2:5]) - np.array(cal.get("acc_offset_g_chip_axes", [0, 0, 0]))) * np.array(cal.get("acc_scale_chip_axes", [1, 1, 1]))
    m = np.array(row[8:11])
    R = np.array(cal["acc_gyro_to_boat"])
    M = np.array(cal["mag_to_boat"])
    u = unit(a @ R.T)
    mb = (m - np.array(cal["mag_offset_gauss"])) @ M.T
    h = float(heading_from(u, mb))
    if cal.get("heading_swing"):
        h += float(swing_eval(cal["heading_swing"], h))
    h += cal.get("heading_offset_deg", 0.0)
    r, p = roll_pitch_from_up(u)
    return h % 360.0, float(r), float(p)


def cmd_live(a):
    cal = json.load(open(a.cal))
    boat = BoatReader(a.port, a.baud)
    boat.start()
    ref = None if a.no_ref else RefReader(a.ref)
    if ref:
        ref.start()
    print("laufender Vergleich (Strg+C beendet). Spalten: LSM-Heading, Referenz-Heading, Differenz | Roll/Pitch LSM, Referenz")
    try:
        while True:
            time.sleep(0.5)
            rows = boat.snapshot()
            if not rows:
                continue
            h, r, p = apply_cal(cal, rows[-1])
            s = f"LSM {h:6.1f}°  R {r:+6.1f} P {p:+6.1f}"
            if ref and ref.rows:
                rt = ref.rows[-1]
                rh = (rt[1] + 180.0 - rt[7]) % 360.0
                ru = unit(up_from_roll_pitch(rt[2], rt[3]) @ REF_TO_BOAT.T)
                rr_, rp_ = roll_pitch_from_up(ru)
                s += f" | Ref {rh:6.1f}°  Δ {float(wrap180(rh - h)):+6.1f}°  R {float(rr_):+6.1f} P {float(rp_):+6.1f}"
            print(s)
    except KeyboardInterrupt:
        pass
    boat.stop()
    return 0


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8")
    except Exception:                                                        # noqa: BLE001
        pass
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    def common(p, ref=True):
        p.add_argument("--port", required=True, help="COM-Port des Boot-ESP (Test-Firmware test_imu), z. B. COM5")
        p.add_argument("--baud", type=int, default=921600)
        if ref:
            p.add_argument("--ref", default="http://127.0.0.1:8765", help="Adresse des Referenz-Servers (test_kompass/cube_server)")
            p.add_argument("--no-ref", action="store_true", help="ohne Referenz aufnehmen")

    p = sub.add_parser("check", help="Rohdaten prüfen (ruhig liegen)")
    common(p, ref=False)
    p.add_argument("--seconds", type=float, default=10)
    p.set_defaults(fn=cmd_check)

    p = sub.add_parser("record", help="aufnehmen")
    common(p)
    p.add_argument("--seconds", type=float, default=90)
    p.add_argument("--out", help="CSV-Datei (Standard: rec_<Zeit>.csv)")
    p.set_defaults(fn=cmd_record)

    p = sub.add_parser("analyze", help="Aufnahme auswerten und kalibrieren")
    p.add_argument("file")
    p.add_argument("--out", help="Ergebnis-JSON (Standard: cal_lsm9ds1.json neben der CSV)")
    p.add_argument("--diag", action="store_true", help="nur Versatz und Skala je Achse (statt voller Soft-Iron-Matrix)")
    p.set_defaults(fn=cmd_analyze)

    p = sub.add_parser("live", help="laufender Vergleich mit Kalibrierung")
    common(p)
    p.add_argument("--cal", default="cal_lsm9ds1.json")
    p.set_defaults(fn=cmd_live)

    a = ap.parse_args()
    sys.exit(a.fn(a))


if __name__ == "__main__":
    main()
