"""Liest das letzte Fusionspaket per HTTP (ohne zusaetzliche Pakete).

Aufruf:  python fusion_http.py [URL]
         Standard-URL: http://127.0.0.1:8765/api/latest
"""
import json
import sys
import time
import urllib.request

url = sys.argv[1] if len(sys.argv) > 1 else "http://127.0.0.1:8765/api/latest"

while True:
    try:
        with urllib.request.urlopen(url, timeout=3) as r:
            p = json.loads(r.read())
        print(f"Richtung {p['heading']:6.1f}°  Roll {p['roll']:6.1f}°  Pitch {p['pitch']:6.1f}°  "
              f"(Alter {p['age_s'] * 1000:.0f} ms, Norden gesetzt: {p['north_set']})")
    except Exception as e:  # Server aus, noch keine Daten (503) usw.
        print("Fehler:", e)
    time.sleep(0.5)
