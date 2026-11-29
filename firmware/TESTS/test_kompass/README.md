# Sensor-Kompass: WT9011DCL → ESP32 → PC → Browser / eigene Programme

Dieses Projekt liest die Lage eines **WitMotion WT9011DCL-BT50** (9-Achsen-Sensor, Bluetooth 5.0) aus,
fusioniert die Richtung (Norden per Knopfdruck, Magnetometer nur als langsame Drift-Korrektur) und zeigt
alles live als 3D-Modell im Browser. Die fusionierten Daten kann jedes andere Programm über eine
Schnittstelle abgreifen (HTTP, WebSocket, UDP).

```
┌──────────────┐  BLE 5.0   ┌───────────┐  USB-Serial  ┌──────────────────────┐   Browser   ┌────────────┐
│ WT9011DCL    │ ─────────► │  ESP32    │ ───────────► │  cube_server         │ ──────────► │ 3D-Seite   │
│ (WT901BLE67) │ ◄───────── │  (Bridge) │ ◄─────────── │  server.py (Python)  │ ◄────────── │ index.html │
└──────────────┘  Befehle   └───────────┘  921600 Baud └───────────┬──────────┘  WebSocket  └────────────┘
                                                                    │
                                                                    ├─► GET  /api/latest        (JSON)
                                                                    ├─► WS   /ws/fusion         (Datenstrom)
                                                                    └─► UDP  --udp HOST:PORT    (Datagramme)
```

Warum eine Bridge? Der PC hat keinen Bluetooth-Adapter, und der Sensor hat keinen USB-Datenanschluss
(USB-C nur zum Laden). Der ESP32 verbindet sich per BLE mit dem Sensor und reicht die Daten über USB weiter.

## Inhalt

- [Schnellstart](#schnellstart)
- [Bedienung der Webseite](#bedienung-der-webseite)
- [Schnittstelle für andere Programme](#schnittstelle-für-andere-programme)
- [Koordinatensystem und Winkel](#koordinatensystem-und-winkel)
- [Kalibrierung](#kalibrierung)
- [Fusion (Norden setzen)](#fusion-norden-setzen)
- [Bekannte Probleme und offene Punkte](#bekannte-probleme-und-offene-punkte)
- [Fehlersuche](#fehlersuche)
- [Dateien](#dateien)
- Vertiefung: [docs/HARDWARE_UND_PROTOKOLL.md](docs/HARDWARE_UND_PROTOKOLL.md), [docs/FUSION.md](docs/FUSION.md)

## Schnellstart

**Voraussetzungen:** Windows-PC, ESP32-DevKit (WROOM-32) mit USB-Kabel, Python 3.12, VS Code mit der
PlatformIO-Erweiterung, WT9011DCL-BT50 (geladen, in Reichweite).

### 1. ESP32 flashen (einmalig, oder nach Änderungen an `esp32_bridge/src/main.cpp`)

1. COM-Port des ESP32 im Geräte-Manager nachsehen (bei diesem Aufbau: **COM7**, Chip CH340).
2. In `esp32_bridge/platformio.ini` steht `upload_port = COM7` und `monitor_port = COM7`. Bei einem anderen Port dort anpassen.
3. Alle Programme schließen, die den Port benutzen (Serial Monitor, laufender Server), und flashen:

```bash
cd esp32_bridge
pio run -t upload
```

Beim ersten Mal lädt PlatformIO Compiler und Bibliotheken herunter (einige Minuten). Falls der Build mit
`stdint.h: No such file or directory` abbricht, ist die Toolchain unvollständig installiert: den Ordner
`%USERPROFILE%\.platformio\packages\toolchain-xtensa-esp32` löschen und neu bauen lassen.

Zur Kontrolle (Serial Monitor, 921600 Baud): Es erscheinen `# suche Sensor ...`, `# gefunden: WT901BLE…`,
`# verbunden, Daten laufen`, dann Zeilen, die mit `D,` beginnen.

### 2. Server starten

```bash
cd cube_server
pip install -r requirements.txt      # einmalig: aiohttp, pyserial
python server.py
```

Oder per Doppelklick auf `cube_server/start_server.bat`. Danach im Browser **http://127.0.0.1:8765** öffnen.
Das Konsolenfenster muss offen bleiben, solange der Server laufen soll.

Optionen (alle optional):

| Option | Bedeutung |
|---|---|
| `--port COM7` | sofort mit diesem Port verbinden (sonst im Browser auswählen) |
| `--demo` | simulierte Daten, kein Sensor nötig |
| `--http 8765` | Port der Webseite (Standard 8765) |
| `--host 127.0.0.1` | Adresse, auf der der Server lauscht. `0.0.0.0` macht ihn im Netzwerk erreichbar |
| `--udp HOST:PORT` / `--udp-hz 50` | Fusionspakete zusätzlich als UDP senden |
| `--allow-origin URL` | Webseite darf die Lese-Schnittstelle aus dem Browser nutzen (mehrfach möglich, `*` = alle) |
| `--allow-remote-control` | Steuerbefehle auch von anderen Rechnern erlauben (unsicher, nur in vertrauten Netzen) |
| `--settings DATEI` | Datei für gemerkte Einstellungen (Standard `settings.json` neben `server.py`) |

### 3. Erste Schritte in der Webseite

1. Port wählen (COM7), **Verbinden**. Status: „COM7: Daten laufen“.
2. Einmal **kalibrieren** ([siehe unten](#kalibrierung)).
3. Sensor so halten, wie die Blickrichtung sein soll, und **„Blick jetzt nach Norden“** drücken.

## Bedienung der Webseite

| Bereich | Funktion |
|---|---|
| **Verbindung** | Port, Baudrate (921600), Demo-Modus, Verbinden/Trennen. Die Auswahl wird in `settings.json` gemerkt. |
| **Richtung (Fusion)** | Kompassrose, Heading, Knopf „Blick jetzt nach Norden“, Blickachse, Stärke der Magnet-Korrektur, Missweisung. |
| **Messwerte** | Beschleunigung, Gyro, Roll/Pitch/Yaw, Magnetfeld (mG), Quaternion, Temperatur, Akku, Datenrate. |
| **Kompass kalibrieren** | Aufnahme/Auswertung der Magnetometer-Kalibrierung (im Browser, Ergebnis geht an den Server). |
| **Sensor** | Abtastrate des Sensors (5–200 Hz, optional dauerhaft speichern), sensorinterne Magnet-Kalibrierung (selten nötig). |
| **Darstellung** | Glättung, Achsen umkehren, Maße des Gehäuses, Sensor-Yaw nullen. |

Das 3D-Modell zeigt das Gehäuse mit den Achsen X (rot), Y (grün), Z (blau). Der **Boden-Kompass** steht still
(Norden = hinten, roter Pfeil); das Gehäuse dreht sich darüber.

## Schnittstelle für andere Programme

Alle drei Wege liefern **dasselbe Datenpaket** (JSON, Version 1). Es entsteht bei jedem Sensor-Datensatz
(bei dieser Konfiguration ca. 50 Mal pro Sekunde).

| Weg | Adresse | Eigenschaften |
|---|---|---|
| HTTP | `GET http://127.0.0.1:8765/api/latest` | letztes Paket, zusätzlich `age_s` (Alter in Sekunden); Fehler 503, solange keine Daten da sind |
| WebSocket | `ws://127.0.0.1:8765/ws/fusion` | jedes Paket als Text-Nachricht. `?hz=10` begrenzt auf 10 Pakete/s |
| UDP | Server mit `--udp HOST:PORT` starten | ein JSON-Paket pro Datagramm, begrenzt durch `--udp-hz` (Standard 50, `0` = jedes) |

### Das Paket

```json
{
  "v": 1,
  "t": 1794950000.1234,
  "seq": 4711,
  "source": "serial",
  "facing": "+Y",
  "north_set": true,
  "heading": 92.4,
  "heading_rel": 92.1,
  "heading_mag": 95.0,
  "roll": -1.2,
  "pitch": 3.4,
  "yaw": -92.1,
  "yaw_fused": -92.4,
  "quat": [0.69, 0.02, 0.03, -0.72],
  "acc": [0.0, 0.0, 0.0],
  "gyro": [0.0, 0.0, 0.0],
  "mag_mg": [-120.5, 310.0, -420.2],
  "temp_c": 29.1,
  "batt_raw": 410
}
```

| Feld | Einheit | Bedeutung |
|---|---|---|
| `v` | – | Version des Pakets (derzeit 1) |
| `t` | s | Zeit des Servers (Unix-Zeit), wann das Paket entstand |
| `seq` | – | laufende Nummer, hilft beim Erkennen von Verlusten (UDP) |
| `source` | – | `serial` (echter Sensor) oder `demo` |
| `facing` | – | Sensorachse, die als Blickrichtung gilt: `+Y`, `-Y`, `+X`, `-X` |
| `north_set` | bool | `true`, wenn Norden per Knopf gesetzt wurde. Sonst kommt die Richtung vorläufig aus dem Magnetometer |
| **`heading`** | ° | **Fusionierte Richtung der Blickachse, 0 = Norden, 90 = Osten, im Uhrzeigersinn, 0–360** |
| `heading_rel` | ° | Richtung nur aus der relativen Drehung des Sensors (ohne Magnet, ohne Norden-Bezug) |
| `heading_mag` | ° | Richtung nur aus dem Magnetometer (absolut, aber ungenau), `null` bis zur ersten Messung |
| `roll`, `pitch` | ° | Lage des Sensors laut Sensor (siehe [Koordinatensystem](#koordinatensystem-und-winkel)) |
| `yaw` | ° | Yaw des Sensors (relativ, −180…180, gegen den Uhrzeigersinn positiv) |
| `yaw_fused` | ° | Yaw im selben Sinn, aber aus dem fusionierten `heading` berechnet |
| `quat` | – | **Fusionierte Lage** als Quaternion `[w, x, y, z]` aus `roll`, `pitch`, `yaw_fused` (Reihenfolge Z-Y-X) |
| `acc`, `gyro` | g, °/s | Beschleunigung und Drehrate des Sensors. **Bei diesem Sensor eingefroren, nicht verwenden** ([Bekannte Probleme](#bekannte-probleme-und-offene-punkte)) |
| `mag_mg` | mG | Magnetfeld nach Kalibrierung, `null` bis zur ersten Messung |
| `temp_c` | °C | Temperatur des Sensors, `null` bis zur ersten Abfrage (kommt 1 Mal pro Sekunde) |
| `batt_raw` | – | Akku-Rohwert (Umrechnung in Prozent siehe `docs/HARDWARE_UND_PROTOKOLL.md`) |

Die Winkel gelten im Sensorrahmen **X rechts, Y vorne, Z oben** (rechtshändig). Für 3D-Engines mit anderen
Achsen muss das Quaternion umgerechnet werden (z. B. Unity: Y oben, links­händig).

### Beispiele

Fertige Skripte liegen in `examples/`. Kurzfassung:

```bash
curl http://127.0.0.1:8765/api/latest
```

```python
# Python: WebSocket (pip install aiohttp)
import asyncio, json, aiohttp

async def main():
    async with aiohttp.ClientSession() as s:
        async with s.ws_connect("http://127.0.0.1:8765/ws/fusion?hz=20") as ws:
            async for msg in ws:
                p = json.loads(msg.data)
                print(f"Richtung {p['heading']:6.1f}°  Roll {p['roll']:6.1f}°  Pitch {p['pitch']:6.1f}°")

asyncio.run(main())
```

```js
// Browser oder Node.js (ab Version 22)
const ws = new WebSocket("ws://127.0.0.1:8765/ws/fusion?hz=30");
ws.onmessage = (e) => { const p = JSON.parse(e.data); console.log(p.heading, p.quat); };
```

```bash
# UDP: Server mit --udp starten, dann z. B. in einem anderen Programm auf Port 9000 lauschen
python server.py --port COM7 --udp 127.0.0.1:9000 --udp-hz 50
python examples/fusion_udp.py 9000
```

### Zugriff aus dem Browser oder dem Netzwerk

Der Server lauscht standardmäßig nur auf `127.0.0.1` (dieser Rechner), und Webseiten fremder Herkunft werden
abgewiesen. Das schützt davor, dass eine beliebige Webseite im Browser Sensorports öffnet oder Daten liest.

- **Eine eigene Webseite/App von einem anderen Port oder Host** (z. B. `http://localhost:3000`) soll `/api/latest`
  oder `/ws/fusion` lesen dürfen: Server mit `--allow-origin http://localhost:3000` starten. Das gilt nur für die
  Lese-Wege, nicht für Steuerbefehle.
- **Anderer Rechner im Netzwerk:** Server mit `--host 0.0.0.0` starten, Firewall-Freigabe für Port 8765 erlauben und
  vom anderen Rechner `http://<IP-dieses-PCs>:8765/api/latest` verwenden. Steuerbefehle (POST: Verbinden, Norden
  setzen, Abtastrate …) bleiben dabei auf `localhost` beschränkt, außer man gibt `--allow-remote-control` an.
  Es gibt **keine Anmeldung**: nur in vertrauenswürdigen Netzen verwenden.

## Koordinatensystem und Winkel

Nach Herstellerangabe (Achsenbild im Handbuch, Abschnitt „Axial diagram“) und gemäß Protokoll:

- **X** zeigt nach **Osten** (kurze Seite), **Y** nach **Norden** (lange Seite, vom USB-C-Anschluss weg),
  **Z** nach oben. Rechtshändig.
- Das **USB-C** sitzt am **−Y-Ende**. Maße etwa 23,5 (X) × 32,5 (Y) × 11,6 (Z) mm (aus Händlerangaben, nicht
  nachgemessen).
- Roll = Drehung um X, Pitch = Drehung um Y, Yaw = Drehung um Z. Reihenfolge der Euler-Winkel **Z → Y → X**.
  Roll: ±180°, Pitch: ±90°. Nahe Pitch = ±90° sind die Winkel gekoppelt (Gimbal-Lock, Eigenschaft von
  Euler-Winkeln).
- **Heading** = Kompassrichtung der gewählten Blickachse (Standard `+Y`). Heading und Yaw hängen so zusammen:
  `heading = −yaw + Versatz der Achse` (`+Y`: 0°, `−Y`: 180°, `+X`: 90°, `−X`: 270°).

## Kalibrierung

Das Magnetometer braucht eine Kalibrierung (Versatz durch Eisen/Elektronik in der Nähe, Skalierung,
Achsenzuordnung). Sie wird **in der Webseite** gemacht und beim Server gespeichert (`settings.json`).

1. Weg von Metall, Lautsprechern, Monitor, Handy und Kabeln. Am besten dort, wo der Sensor später sitzt.
2. **Aufnahme starten** drücken.
3. Etwa 30 s lang den Sensor langsam in alle Richtungen drehen: jede Achse mehrfach, auch kopfüber und
   schräg gekippt. Die Anzeige „Lagen x/8“ muss mindestens **6** erreichen.
4. **Auswerten**. Die Abweichung sollte unter etwa 6° liegen („gut“). Bei „unsicher“ oder „zu wenig Kippen“
   wiederholen.

Der Algorithmus nutzt, dass der Winkel zwischen Magnetfeld und Schwerkraft (Inklination) konstant bleiben
muss. Er sucht dazu die passende Achsenzuordnung und den Versatz. Die Kalibrierung gilt nur für den
Magnetometer-Anteil der Fusion (und das Feld in `mag_mg`).

Die „sensorinterne“ Kalibrierung (Knöpfe unter *Sensor*) schreibt Werte in den Sensor selbst und ist normalerweise
nicht nötig. Der Sensor hat bereits eigene Magnet-Offsets gespeichert.

## Fusion (Norden setzen)

Der Sensor ist **relativ** sehr genau (er dreht sich so, wie man ihn dreht), aber sein absoluter Norden ist
ungenau (Magnetfeld im Raum, Eisen in der Nähe). Deshalb:

1. **Beim Start** kommt die Richtung aus dem Magnetometer (absolut, ungenau).
2. **„Blick jetzt nach Norden“** setzt die aktuelle Blickrichtung als 0°. Ab da gilt die relative Drehung des Sensors.
3. Das **Magnetometer** korrigiert nur langsam die Drift, und zwar relativ zur Lage beim Knopfdruck
   (ein dauerhaft verzerrtes Raumfeld stört also nicht). Kurze Störungen (Feldstärke weicht um mehr als 10 %
   ab) und schnelle Drehungen (über 20°/s) werden ignoriert.
4. Stufe der Korrektur: *aus* / *schwach* (2 min) / *mittel* (45 s) / *stark* (15 s).

Nach einem **neuen Verbinden** oder nach dem **Ändern der Blickachse** ist Norden nicht mehr gesetzt, bis der Knopf
neu gedrückt wird. Beschreibung des Algorithmus und Testergebnisse: [docs/FUSION.md](docs/FUSION.md).

## Bekannte Probleme und offene Punkte

- **Beschleunigung und Gyro sind bei diesem Sensor eingefroren.** Das Paket und die Register 0x34–0x39 liefern
  konstante Werte (Beschleunigung ca. 0 g, Gyro 0), unabhängig von Bewegung. Die Winkel (Roll/Pitch/Yaw), das
  Quaternion und das Magnetfeld funktionieren. Die Ursache ist unbekannt (Details in
  [docs/HARDWARE_UND_PROTOKOLL.md](docs/HARDWARE_UND_PROTOKOLL.md)). `acc` und `gyro` im Paket daher nicht verwenden.
- **Unklar, ob Roll/Pitch auf der Schwerkraft beruhen.** Ein einfacher Test steht aus: Sensor flach und still
  hinlegen, einen Magneten nahe halten. Springen Roll und Pitch, hängen sie vom Magnetfeld ab. Bleiben sie
  nahe 0, sind sie echt.
- **Magnet-Einheit (mG)** setzt einen Messbereich von ±2 Gauss bei 16 Bit voraus (Händlerangabe, nicht geprüft). Der
  Betrag von ca. 510 mG im Raum passt zum Erdfeld.
- **Drift des Sensor-Yaw** wurde nicht gemessen. Wenn sie größer ist als gedacht, die Magnet-Korrektur erhöhen.
- **Heading bei steil nach oben/unten zeigender Blickachse** wird ungenau (Gimbal-Lock der Euler-Winkel).
- BLE-Sensoren nehmen meist **nur eine Verbindung** an (bei diesem nicht geprüft). Ist er mit einer Handy-App verbunden, findet der ESP32 ihn vermutlich nicht.
- Der Status „COM7: Daten laufen“ erscheint nach dem ersten Messwert. Davor steht „warte auf Daten“.

## Fehlersuche

| Problem | Ursache / Lösung |
|---|---|
| „Zugriff verweigert“ beim Verbinden | Ein anderes Programm hält den Port (Serial Monitor, zweiter Server). Schließen. |
| „Port nicht gefunden“ | ESP32 nicht angesteckt oder Treiber (CH340) fehlt. Geräte-Manager prüfen, ↻ in der Webseite. |
| Dauerhaft „suche Sensor …“ | Sensor aus/leer, außer Reichweite oder mit einem Handy verbunden. Er muss `WT901BLE…` heißen (`NAME_PREFIX` in `main.cpp`). |
| Keine Magnet-Daten, Kompass leer | ESP32 hat noch die alte Firmware. Neu flashen. |
| Heading stimmt nicht | Kalibrieren (mind. 6 Lagen), dann Norden setzen. Referenz außerhalb von Metall prüfen (Handy-Kompass, Google Maps). |
| Server startet nicht, Port belegt | Anderer Prozess auf 8765. Mit `--http 8766` einen anderen Port wählen. |
| Browser: „Website nicht erreichbar“ | Server läuft nicht (Konsolenfenster geschlossen). Neu starten. |
| Build-Fehler `stdint.h` | Toolchain-Ordner löschen und neu bauen (siehe Schnellstart). |

## Dateien

```
test_kompass/
├─ README.md                      diese Datei
├─ docs/
│  ├─ HARDWARE_UND_PROTOKOLL.md   Sensor, BLE, Serial-Format, Befehle, Register, Befunde
│  └─ FUSION.md                   Algorithmus der Richtungs-Fusion und Tests
├─ esp32_bridge/                  Firmware (PlatformIO, Arduino, NimBLE)
│  ├─ platformio.ini              Board, Port, Bibliothek
│  ├─ src/main.cpp                BLE → Serial-Bridge, Befehle zum Sensor
│  └─ read_bridge.py              einfacher Test: Serial lesen
├─ cube_server/
│  ├─ server.py                   Server: Serial lesen, Fusion, Webseite, Schnittstelle
│  ├─ index.html                  Webseite (Three.js, 3D-Modell, Bedienung)
│  ├─ requirements.txt            Python-Pakete
│  ├─ start_server.bat            Start per Doppelklick
│  └─ settings.json               wird automatisch angelegt (Port, Fusion, Kalibrierung)
├─ examples/
│  ├─ fusion_http.py              Beispiel: GET /api/latest
│  ├─ fusion_ws.py                Beispiel: WebSocket
│  └─ fusion_udp.py               Beispiel: UDP
└─ tests/
   ├─ test_fusion.py              Simulationstest der Fusion (ohne Sensor)
   └─ test_external.py            Test der Schnittstelle gegen einen Demo-Server
```

## Tests

```bash
python tests/test_fusion.py                 # Fusion, Simulation, ohne Sensor
```

Schnittstelle (zwei Terminals; `--settings` verhindert, dass der Testserver die echten Einstellungen überschreibt):

```bash
python cube_server/server.py --http 8766 --demo --udp 127.0.0.1:9999 --udp-hz 20 --allow-origin http://localhost:3000 --settings %TEMP%\test_settings.json
python tests/test_external.py
```

Hinweis: `--settings` gibt die Datei für gemerkte Einstellungen an (Standard: `cube_server/settings.json`).

Die Webseite lädt Three.js (r128) von `cdnjs.cloudflare.com`, braucht also beim Öffnen Internet.


## Zweites Gerät und Test-Assistent

Die Bridge (`esp32_bridge`) verbindet sich per BLE mit **zwei** Geräten: dem WT9011 (wie bisher) und dem Boot-ESP «MFOS-IMU» (Firmware `../test_imu`). Neue Zeilen auf dem USB-Port: `L,ms,seq,flags,ax,ay,az,gx,gy,gz,mx,my,mz` (rohe Zähler des LSM9DS1), `S,wt,boot` (Verbindungsstatus alle 2 s), `# BOATCFG …` (Skalen des Chips). Die Seite `/assistent` des Servers führt durch die Prüfung (Logik in `cube_server/assistant.py`); `python server.py --sim-assistant` simuliert beide Geräte. Nicht an Hardware geprüft.

Berichte und Rohdaten jeder Aufnahme legt der Assistent in `cube_server/reports/` ab (`<Zeit>_<Schritt>.txt` und `.csv`, nicht im Git).
