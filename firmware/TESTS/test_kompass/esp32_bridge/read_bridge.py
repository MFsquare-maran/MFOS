"""Liest die CSV-Zeilen der ESP32-Bridge. Aufruf: python read_bridge.py COM7"""
import sys
import serial  # pip install pyserial

port = sys.argv[1] if len(sys.argv) > 1 else "COM7"
with serial.Serial(port, 921600, timeout=1) as s:
    while True:
        line = s.readline().decode(errors="ignore").strip()
        if not line:
            continue
        if line.startswith("#") or not line.startswith("D,"):
            print(line)
            continue
        v = line.split(",")[1:]
        if len(v) == 10:
            print(f"Roll {float(v[7]):7.2f}  Pitch {float(v[8]):7.2f}  Yaw {float(v[9]):7.2f}")
