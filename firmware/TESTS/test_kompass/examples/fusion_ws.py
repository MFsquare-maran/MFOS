"""Liest den Fusions-Datenstrom per WebSocket.

Aufruf:  python fusion_ws.py [Rate in Hz]      (0 oder weglassen = jedes Paket)
Braucht: pip install aiohttp
"""
import asyncio
import json
import sys

import aiohttp

hz = sys.argv[1] if len(sys.argv) > 1 else "10"
URL = f"http://127.0.0.1:8765/ws/fusion?hz={hz}"


async def main():
    async with aiohttp.ClientSession() as s:
        async with s.ws_connect(URL) as ws:
            async for msg in ws:
                if msg.type != aiohttp.WSMsgType.TEXT:
                    break
                p = json.loads(msg.data)
                w, x, y, z = p["quat"]
                print(f"#{p['seq']:6d}  Richtung {p['heading']:6.1f}°  Roll {p['roll']:6.1f}°  "
                      f"Pitch {p['pitch']:6.1f}°  Quaternion {w:+.3f} {x:+.3f} {y:+.3f} {z:+.3f}")


asyncio.run(main())
