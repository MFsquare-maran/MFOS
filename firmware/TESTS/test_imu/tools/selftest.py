#!/usr/bin/env python3
"""Selbsttest der Auswertung mit künstlichen Daten (ohne Hardware).

Simuliert: Boot mit bekannter Drehung, Magnetfeld Bern (Inklination 63°), Hard- und Soft-Iron, Achsentausch des
Magnetometer-Chips, Referenzsensor mit USB-C vorne und einem von Hand gesetzten Norden (7° daneben).
Prüft, ob analyze() Einbaulage, Versatz und Heading wieder findet.
Aufruf:  python selftest.py
"""
import sys

import numpy as np

import imu_tool as T

try:
    sys.stdout.reconfigure(encoding="utf-8")
except Exception:                                                            # noqa: BLE001
    pass

rng = np.random.default_rng(5)


def rot_zyx(yaw, pitch, roll):
    cz, sz, cy, sy, cx, sx = np.cos(yaw), np.sin(yaw), np.cos(pitch), np.sin(pitch), np.cos(roll), np.sin(roll)
    Rz = np.array([[cz, -sz, 0], [sz, cz, 0], [0, 0, 1]])
    Ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    Rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]])
    return Rz @ Ry @ Rx


def small_rot(deg, axis):
    a = np.radians(deg)
    k = np.array(axis, float) / np.linalg.norm(axis)
    K = np.array([[0, -k[2], k[1]], [k[2], 0, -k[0]], [-k[1], k[0], 0]])
    return np.eye(3) + np.sin(a) * K + (1 - np.cos(a)) * K @ K


def make(n=4000, north_err=7.0):
    # wahre Einbaulage des Chips: Erwartung plus 4° schief (R: Chip → Boot)
    R_true = small_rot(4, [1, 0.3, 0.2]) @ T.LSM_TO_BOAT_EXPECTED
    # Magnetometer-Die: Achsen gegenüber Beschleunigung vertauscht/gedreht
    Pm = np.array([[0, -1, 0], [-1, 0, 0], [0, 0, -1.0]])
    Pm = Pm if round(np.linalg.det(Pm)) == 1 else -Pm
    S = np.diag([1.12, 0.93, 1.05]) @ small_rot(20, [1, 1, 0]) @ np.diag([1, 1, 1]) @ small_rot(-20, [1, 1, 0])
    S = (S + S.T) / 2
    bias = np.array([0.11, -0.07, 0.19])
    dip = np.radians(63.0)
    Bw = 0.48 * np.array([0.0, np.cos(dip), -np.sin(dip)])
    rows = []
    t0 = 1.0e9
    for i in range(n):
        if i % 9 == 0:                                          # ein Teil der Lagen über die ganze Kugel (auch auf dem Kopf)
            roll = np.radians(rng.uniform(-180, 180)); pitch = np.radians(rng.uniform(-90, 90))
        else:
            roll = np.radians(rng.uniform(-70, 70)) if i % 3 else np.radians(rng.uniform(-10, 10))
            pitch = np.radians(rng.uniform(-60, 60)) if i % 3 else np.radians(rng.uniform(-10, 10))
        psi = np.radians(rng.uniform(0, 360))                   # Heading, im Uhrzeigersinn
        R = rot_zyx(-psi, pitch, roll)                          # Boot → Welt (Yaw = −Heading)
        u_b = R.T @ np.array([0, 0, 1.0])
        m_b = R.T @ Bw
        a_l = (R_true.T @ u_b) * np.array([1.02, 0.99, 1.03]) + np.array([0.012, -0.02, 0.015]) + rng.normal(0, 0.003, 3)   # Nullpunkt und Skala wie beim echten Chip
        m_acc = R_true.T @ m_b
        m_die = Pm.T @ m_acc
        raw = np.linalg.inv(S) @ m_die + bias + rng.normal(0, 0.002, 3)
        # Referenz (WitMotion, USB-C vorne): Rahmen = REF_TO_BOAT · Boot
        u_wt = T.REF_TO_BOAT @ u_b
        m_wt = T.REF_TO_BOAT @ m_b * 1000 + rng.normal(0, 8, 3)  # mG
        r_wt, p_wt = T.roll_pitch_from_up(u_wt)
        R_wt = R @ T.REF_TO_BOAT                                 # WitMotion-Rahmen → Welt
        yaw_wt = np.arctan2(R_wt[1, 0], R_wt[0, 0])
        head_boat = (-np.degrees(yaw_wt) + 180.0 + north_err) % 360   # Server: heading = −yaw + Versatz der Blickachse (−Y: 180°)
        # Server mit Blickachse −Y: heading = Heading der Bug-Achse (+ Norden-Fehler)
        rows.append((t0 + i * 0.02, i * 20000, *a_l, *rng.normal(0, 0.05, 3), *raw, 1,
                     t0 + i * 0.02, head_boat + rng.normal(0, 0.3), r_wt + rng.normal(0, 0.1), p_wt + rng.normal(0, 0.1), *m_wt, 180.0))
    return rows, R_true


def main():
    rows, R_true = make()
    T.save_csv("selftest.csv", rows)
    d = T.load_csv("selftest.csv")
    cal = T.analyze(d)
    R = np.array(cal["acc_gyro_to_boat"])
    err = np.degrees(np.arccos(np.clip((np.trace(R_true.T @ R) - 1) / 2, -1, 1)))
    print(f"\n--- Selbsttest ---\nEinbaulage-Fehler: {err:.2f}°   (Soll < 1°)")
    print(f"Heading-Versatz: {cal['heading_offset_deg']:+.2f}°   (Soll +7.0°: Referenz-Norden war 7° daneben, also Ref − LSM = +7°)")
    print(f"Heading-Restfehler Std: {cal['quality'].get('heading_err_std_deg', float('nan')):.2f}°   (Soll < 1°)")
    ok = err < 1.5 and abs(cal["heading_offset_deg"] - 7.0) < 1.5 and cal["quality"].get("heading_err_std_deg", 99) < 1.5
    print("ERGEBNIS:", "BESTANDEN" if ok else "FEHLGESCHLAGEN")
    import os
    os.remove("selftest.csv")
    raise SystemExit(0 if ok else 1)


if __name__ == "__main__":
    main()
