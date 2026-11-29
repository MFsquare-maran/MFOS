"""Simulationstest der Richtungs-Fusion (ohne Sensor). Aufruf:  python tests/test_fusion.py

Prueft mit kuenstlichen Daten: Start aus dem Magnetometer, Norden setzen, Drehung, Drift-Korrektur,
Magnetstoerung und ein dauerhaft verzerrtes Magnetfeld. Die Ergebnisse stehen in docs/FUSION.md.
"""
import importlib.util
import math
import random
from pathlib import Path

SERVER = Path(__file__).resolve().parent.parent / "cube_server" / "server.py"
spec = importlib.util.spec_from_file_location("server", SERVER)
srv = importlib.util.module_from_spec(spec)
spec.loader.exec_module(srv)
random.seed(1)


def body_field(roll, pitch, heading, scale=1.0, mag_err=0.0):
    """Erdfeld (Norden 300, unten 400) im Sensorrahmen; Heading der +Y-Achse = heading, Yaw = -heading."""
    yaw = -(heading + mag_err)
    R = srv._rot(math.radians(roll), math.radians(pitch), math.radians(yaw))
    return [x * scale for x in srv._to_body(R, (0, 300, -400))]


def run(mag_mode, drift, sensor_noise, t_end, events, mag_noise=5.0):
    """events: Funktion t -> (wahres Heading, Feldskala, Magnet-Fehler in Grad). Norden wird bei t=5 s gesetzt."""
    f = srv.Fusion()
    f.cfg["mag"] = mag_mode
    now, next_mag, pressed, h0 = 0.0, 0.0, False, 0.0
    yaw_off = 123.0  # beliebiger Start-Bezug des Sensor-Yaw
    log = []
    while now < t_end:
        hd, sc, me = events(now)
        roll, pitch = 8 * math.sin(now * 0.7), 5 * math.sin(now * 0.4)
        yaw_s = -hd + yaw_off + drift * now + random.gauss(0, sensor_noise)
        d = {"roll": roll, "pitch": pitch, "yaw": ((yaw_s + 180) % 360) - 180}
        f.on_data(d)
        if now >= next_mag:
            fm = body_field(roll, pitch, hd + random.gauss(0, mag_noise), sc, me)
            f.on_mag({"x": fm[0], "y": fm[1], "z": fm[2]}, now=now)
            next_mag += 0.06
        if not pressed and now >= 5.0:
            f.set_north()
            pressed, h0 = True, hd
        log.append((now, d["hdg"], hd - h0 if pressed else None))
        now += 0.02
    return log


def err_stats(log, t0):
    errs = [srv.wrap180(h - tr) for t, h, tr in log if tr is not None and t > t0]
    return max(abs(e) for e in errs), sum(abs(e) for e in errs) / len(errs)


def at(log, t):
    return [h for tt, h, _ in log if abs(tt - t) < 0.011][0]


def check(name, ok, detail):
    print(("OK     " if ok else "FEHLER ") + name + ": " + detail)
    return ok


results = []

# 1) kein Drift: Start aus Magnet, Knopf, Drehung
log = run("weak", 0.0, 0.0, 40, lambda t: (137.0 if t < 20 else 187.0, 1.0, 0.0))
results.append(check("Start aus Magnetometer", abs(srv.wrap180(at(log, 4.9) - 137)) < 3, f"{at(log, 4.9):.1f}° (wahr 137°)"))
results.append(check("Knopfdruck setzt 0°", abs(srv.wrap180(at(log, 5.1))) < 1, f"{at(log, 5.1):.1f}°"))
results.append(check("Drehung um +50°", abs(srv.wrap180(at(log, 39) - 50)) < 1, f"{at(log, 39):.1f}° (soll 50°)"))

# 2) Sensor-Drift 0,02 Grad/s, 900 s
for mode, limit in (("off", None), ("weak", 3.0), ("mid", 1.5), ("strong", 1.5)):
    log = run(mode, 0.02, 0.05, 900, lambda t: (200.0, 1.0, 0.0))
    end = srv.wrap180(log[-1][1])
    ok = True if limit is None else abs(end) < limit
    results.append(check(f"Drift 0,02 °/s, Magnet {mode}", ok, f"Endfehler {end:+.1f}°" + ("" if limit is None else f" (Grenze {limit}°)")))

# 3) Magnetstoerung
log = run("mid", 0.0, 0.05, 420, lambda t: (200.0, 1.3 if 300 <= t < 330 else 1.0, 40.0 if 300 <= t < 330 else 0.0))
dev = max(abs(srv.wrap180(h)) for t, h, _ in log if 300 <= t < 330)
results.append(check("Magnetstoerung 30 s (+30 %, 40° falsch)", dev < 3.0, f"max. Abweichung {dev:.1f}°"))

# 4) dauerhaft verzerrtes Feld
log = run("mid", 0.0, 0.05, 300, lambda t: (200.0, 1.0, 60.0))
end = srv.wrap180(log[-1][1])
results.append(check("dauerhaft um 60° verzerrtes Magnetfeld", abs(end) < 3.0, f"Endfehler {end:+.1f}°"))

print("\nAlle Tests bestanden." if all(results) else "\nMindestens ein Test ist fehlgeschlagen.")
raise SystemExit(0 if all(results) else 1)
