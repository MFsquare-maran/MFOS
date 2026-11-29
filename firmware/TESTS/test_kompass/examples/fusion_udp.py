"""Empfaengt Fusionspakete per UDP.

Server vorher mit --udp starten, z. B.:
    python server.py --port COM7 --udp 127.0.0.1:9000 --udp-hz 50
Aufruf:  python fusion_udp.py [Port]      (Standard 9000)
"""
import json
import socket
import sys

port = int(sys.argv[1]) if len(sys.argv) > 1 else 9000
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("127.0.0.1", port))
print(f"Warte auf UDP-Pakete auf Port {port} …")
last_seq = None
while True:
    p = json.loads(sock.recv(65535))
    lost = "" if last_seq is None or p["seq"] - last_seq == 1 else f"  ({p['seq'] - last_seq - 1} uebersprungen)"
    last_seq = p["seq"]
    print(f"#{p['seq']:6d}  Richtung {p['heading']:6.1f}°  Roll {p['roll']:6.1f}°  Pitch {p['pitch']:6.1f}°{lost}")
