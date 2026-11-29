"""Schreibt die Kalibrierung (cal_lsm9ds1.json) als C++-Kopfdatei für die Hauptfirmware.

Aufruf:  python export_header.py                (Standard: ../../../firmware/lib/LSM9DS1Sensor/LSM9DS1Calibration.h)
         python export_header.py --cal andere.json --out pfad/zur/Datei.h
"""
import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_OUT = os.path.normpath(os.path.join(HERE, "..", "..", "..", "firmware", "lib", "LSM9DS1Sensor", "LSM9DS1Calibration.h"))


def mat(name, M, comment):
    rows = ",\n".join("    {" + ", ".join("%.6ff" % x for x in r) + "}" for r in M)
    return "static const float %s[3][3] = {\n%s\n};   // %s" % (name, rows, comment)


def vec(name, v, comment, fmt="%.5ff"):
    return "static const float %s[3] = {%s};   // %s" % (name, ", ".join(fmt % x for x in v), comment)


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser()
    ap.add_argument("--cal", default=os.path.join(HERE, "cal_lsm9ds1.json"))
    ap.add_argument("--out", default=DEFAULT_OUT)
    a = ap.parse_args()
    c = json.load(open(a.cal))
    swing = c.get("heading_swing") or [0.0, 0.0, 0.0, 0.0]
    s = [
        "// ERZEUGT von firmware/TESTS/test_imu/tools/export_header.py aus cal_lsm9ds1.json (Kalibrierung vom %s, %d Zeilen)." % (c["created"], c["samples"]),
        "// Nicht von Hand ändern: neu kalibrieren (Test-Assistent im cube_server) und dieses Skript neu laufen lassen.",
        "// Bootrahmen: X rechts, Y vorne, Z oben. Kurs = Richtung der Y-Achse, 0 = Norden, im Uhrzeigersinn.",
        "#pragma once",
        "",
        "namespace lsm9ds1cal {",
        "",
        "// Empfindlichkeit laut Datenblatt (LSM9DS1) für die eingestellten Bereiche ±4 g, ±500 °/s, ±4 gauss. Nicht 'Bereich / 32768'!",
        "static const float SENS_ACC_G  = 0.122e-3f;   // g je Zähler",
        "static const float SENS_GYRO_DPS = 17.5e-3f;  // °/s je Zähler",
        "static const float SENS_MAG_GAUSS = 0.14e-3f; // gauss je Zähler",
        "",
        vec("MAG_OFFSET", c["mag_offset_gauss"], "gauss, Chip-Achsen (Hard Iron)"),
        mat("MAG_TO_BOAT", c["mag_to_boat"], "Feld_Boot = MAG_TO_BOAT * (m_roh - MAG_OFFSET), enthält Skala und Achsenlage"),
        mat("ACC_TO_BOAT", c["acc_gyro_to_boat"], "Beschleunigung Chip -> Boot. Determinante -1: die Beschleunigungsachsen sind gegenüber Gyro und Magnetometer gespiegelt!"),
        mat("GYRO_TO_BOAT", c["gyro_to_boat"], "Gyro (°/s) Chip -> Boot, eine echte Drehung"),
        vec("ACC_OFFSET_G", c["acc_offset_g_chip_axes"], "g, Chip-Achsen: a = (a_roh - ACC_OFFSET_G) * ACC_SCALE"),
        vec("ACC_SCALE", c["acc_scale_chip_axes"], "", "%.5ff"),
        vec("GYRO_BIAS_DPS", c["gyro_bias_dps_chip_axes"], "°/s, nur Ersatzwert; die Firmware misst den Bias beim Start (Boot still)", "%.3ff"),
        "static const float FIELD_GAUSS = %.4ff;   // erwartete Feldstärke nach der Kalibrierung (Störungserkennung)" % c["field_gauss"],
        "static const float HEADING_OFFSET_DEG = %.2ff;   // zu addieren (Einbau + Missweisung + Ausrichtung beim Richtungstest)" % c["heading_offset_deg"],
        "static const float HEADING_SWING[4] = {%s};   // Deviation in Grad: dh = c0*cos(h)+c1*sin(h)+c2*cos(2h)+c3*sin(2h), h = gemessener Kurs" % ", ".join("%.4ff" % x for x in swing),
        "",
        "}  // namespace lsm9ds1cal",
        "",
    ]
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(s))
    print("geschrieben:", a.out)


if __name__ == "__main__":
    main()
