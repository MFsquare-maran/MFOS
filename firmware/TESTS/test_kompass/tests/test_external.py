"""Test der Schnittstelle nach aussen gegen einen Demo-Server. Aufruf in zwei Schritten:

1) Server im Demo-Modus mit UDP und einer erlaubten Webseite starten (anderer Port, stoert den echten Server nicht):
     python cube_server/server.py --http 8766 --demo --udp 127.0.0.1:9999 --udp-hz 20 --allow-origin http://localhost:3000
2) Test starten:
     python tests/test_external.py
   Braucht: pip install aiohttp
"""
import asyncio
import json
import socket
import time
import urllib.error
import urllib.request

import aiohttp

B = "http://127.0.0.1:8766"
KEYS = ["v", "t", "seq", "source", "facing", "north_set", "heading", "heading_rel", "heading_mag", "roll", "pitch", "yaw",
        "yaw_fused", "quat", "acc", "gyro", "mag_mg", "temp_c", "batt_raw"]


def get(path, origin=None):
    req = urllib.request.Request(B + path, headers={"Origin": origin} if origin else {})
    try:
        with urllib.request.urlopen(req, timeout=3) as r:
            return r.status, dict(r.headers), json.loads(r.read())
    except urllib.error.HTTPError as e:
        return e.code, dict(e.headers), e.read().decode()[:80]


def check(name, ok, detail=""):
    print(("OK     " if ok else "FEHLER ") + name + (": " + detail if detail else ""))
    return ok


async def main():
    res = []
    st, h, pkt = get("/api/latest")
    res.append(check("GET /api/latest", st == 200 and all(k in pkt for k in KEYS),
                     f"Status {st}, fehlende Felder: {[k for k in KEYS if k not in pkt]}"))

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("127.0.0.1", 9999))
    sock.settimeout(2)
    n, t0 = 0, time.time()
    while time.time() - t0 < 2:
        try:
            json.loads(sock.recv(65535))
            n += 1
        except socket.timeout:
            break
    res.append(check("UDP-Pakete kommen an", n > 5, f"{n} Pakete in 2 s"))

    async with aiohttp.ClientSession() as s:
        counts = {}
        for q in ("", "?hz=10"):
            async with s.ws_connect(B + "/ws/fusion" + q) as ws:
                n, t0 = 0, time.time()
                while time.time() - t0 < 2:
                    try:
                        m = await asyncio.wait_for(ws.receive(), 1)
                    except asyncio.TimeoutError:
                        break
                    if m.type == aiohttp.WSMsgType.TEXT:
                        json.loads(m.data)
                        n += 1
                counts[q] = n
        res.append(check("WebSocket liefert Pakete", counts[""] > 5, f"{counts['']} in 2 s"))
        res.append(check("WebSocket ?hz=10 begrenzt", 12 <= counts["?hz=10"] <= 22 and counts["?hz=10"] < counts[""],
                         f"{counts['?hz=10']} in 2 s (ungebremst {counts['']})"))
        r = await s.post(B + "/api/north", json={})
        res.append(check("POST /api/north von localhost", r.status == 200, f"Status {r.status}"))

    res.append(check("fremder Origin wird abgewiesen", get("/api/latest", "http://evil.example")[0] == 403))
    st, h, _ = get("/api/latest", "http://localhost:3000")
    res.append(check("erlaubter Origin bekommt CORS-Header", st == 200 and h.get("Access-Control-Allow-Origin") == "http://localhost:3000"))
    req = urllib.request.Request(B + "/api/north", data=b"{}", method="POST",
                                 headers={"Origin": "http://localhost:3000", "Content-Type": "application/json"})
    try:
        urllib.request.urlopen(req, timeout=3)
        res.append(check("Steuerung (POST) von fremdem Origin gesperrt", False, "Status 200"))
    except urllib.error.HTTPError as e:
        res.append(check("Steuerung (POST) von fremdem Origin gesperrt", e.code == 403, f"Status {e.code}"))

    print("\nAlle Tests bestanden." if all(res) else "\nMindestens ein Test ist fehlgeschlagen.")
    raise SystemExit(0 if all(res) else 1)


asyncio.run(main())
