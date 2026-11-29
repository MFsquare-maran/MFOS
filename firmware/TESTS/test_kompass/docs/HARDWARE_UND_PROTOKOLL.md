# Hardware und Protokolle

Technische Details für spätere Arbeiten an Firmware, Server oder Sensor. Die Quellen sind das
Herstellerprotokoll (WitMotion SDK, „Bluetooth 5.0 communication protocol“,
<https://wit-motion.gitbook.io/witmotion-sdk/ble-5.0-protocol/bluetooth-5.0-communication-protocol>) und eigene
Messungen an diesem einen Sensor. Was nicht geprüft ist, steht ausdrücklich dabei.

## Komponenten

| Teil | Angabe |
|---|---|
| Sensor | WitMotion **WT9011DCL-BT50**, Bluetooth 5.0, 9 Achsen. BLE-Name: `WT901BLE…` (hier `WT901BLE67`) |
| Bridge | ESP32-DevKit (WROOM-32) mit USB-UART-Chip CH340, hier **COM7**, 921600 Baud |
| PC | Windows 11, Python 3.12, PlatformIO (VS Code) |
| Messbereiche (laut Händlerangaben) | Beschleunigung ±16 g, Gyro ±2000 °/s, Magnet ±2 Gauss |

Der Sensor hat keinen USB-Datenanschluss (USB-C nur zum Laden). Der PC hat keinen Bluetooth-Adapter, daher die Bridge.

## BLE (Sensor ↔ ESP32)

| Funktion | UUID |
|---|---|
| Service | `0000ffe5-0000-1000-8000-00805f9a34fb` |
| Notify (Daten vom Sensor) | `0000ffe4-0000-1000-8000-00805f9a34fb` |
| Write (Befehle an den Sensor) | `0000ffe9-0000-1000-8000-00805f9a34fb` |

Die ESP32-Firmware setzt kurze Verbindungsintervalle (7,5–15 ms), damit hohe Datenraten durchkommen. Der Sensor
nimmt vermutlich nur **eine** BLE-Verbindung gleichzeitig an (bei BLE-Sensoren üblich, hier nicht geprüft).

### Datenpakete vom Sensor (je 20 Byte, Little Endian, int16 mit Vorzeichen)

**Standardpaket `0x55 0x61`:** Beschleunigung, Gyro, Winkel.

| Bytes | Inhalt | Umrechnung |
|---|---|---|
| 0–1 | `55 61` | Kopf |
| 2–7 | ax, ay, az | `raw / 32768 · 16` → g |
| 8–13 | gx, gy, gz | `raw / 32768 · 2000` → °/s |
| 14–19 | Roll, Pitch, Yaw | `raw / 32768 · 180` → ° |

**Registerantwort `0x55 0x71`:** Bytes 2–3 = Startregister, danach 8 aufeinanderfolgende Register (je int16).

| Register | Inhalt | Umrechnung |
|---|---|---|
| `0x3A`–`0x3C` | Magnetfeld hx, hy, hz | Rohwert (nach Händlerangabe `· 2000 / 32768` → mG) |
| `0x40` | Temperatur | `raw / 100` → °C |
| `0x51`–`0x54` | Quaternion q0..q3 | `raw / 32768` |
| `0x64` | Akku | Rohwert, siehe unten |

### Befehle an den Sensor (an `…ffe9` schreiben, 5 Byte `FF AA <reg> <wert> 00`)

| Wirkung | Bytes |
|---|---|
| Register lesen | `FF AA 27 <reg> 00` (Antwort als `0x55 0x71`-Paket) |
| Konfiguration speichern | `FF AA 00 00 00` |
| Auf Werkseinstellungen zurücksetzen und speichern | `FF AA 00 01 00` (**ändert den Sensor dauerhaft, hier nicht benutzt**) |
| Ausgaberate setzen | `FF AA 03 <rate> 00` |
| Magnetfeld-Kalibrierung starten / beenden | `FF AA 01 07 00` / `FF AA 01 00 00` |
| Beschleunigungs-Kalibrierung (hier nicht benutzt) | `FF AA 01 01 00` |

Raten-Codes: `01`=0,1 Hz, `02`=0,5, `03`=1, `04`=2, `05`=5, `06`=10 (laut Doku Standard), `07`=20, `08`=50, `09`=100, `0A`=200 Hz.
**Dieser Sensor steht auf 50 Hz** (`0x08`), weil das in der Webseite so gesetzt wurde.
200 Hz ist dokumentiert, aber hier nicht getestet.

Akku: Das Register liefert einen Rohwert (hier ca. 410). Laut Doku gilt für Werte unter 500 die Spannung `raw / 100` V
(410 → 4,10 V) mit der Tabelle ≥396 → 100 %, 393 → 90 %, 387 → 75 %, 382 → 60 %, 379 → 50 %, 377 → 40 %, 373 → 30 %,
370 → 20 %, 368 → 15 %, 350 → 10 %, 340 → 5 %. Die Doku enthält zusätzlich eine ältere Skala (>830 = 100 %); die beiden
passen nicht zusammen.

## Serielle Schnittstelle ESP32 ↔ PC (921600 Baud, Textzeilen mit `\n`)

Vom ESP32 zum PC (`esp32_bridge/src/main.cpp`):

| Zeile | Inhalt | Rate |
|---|---|---|
| `D,ms,ax,ay,az,gx,gy,gz,roll,pitch,yaw` | Standardpaket (g, °/s, °); `ms` = ESP-Uptime | Sensorrate (50 Hz) |
| `M,mx,my,mz` | Magnetfeld, Rohwerte | ca. 17 Hz |
| `Q,q0,q1,q2,q3` | Quaternion | 1 Hz |
| `T,temp` | Temperatur °C | 1 Hz |
| `B,raw` | Akku-Rohwert | 1 Hz |
| `R,reg,v0..v7` | Antwort auf eine Registerabfrage (8 Werte) | auf Abfrage |
| `W,<40 Hex-Zeichen>` | rohes `0x61`-Paket (Diagnose) | alle 100 Pakete |
| `# text` | Statusmeldung | bei Ereignissen |

Vom PC zum ESP32: `CMD FF AA 03 0A 00` (Hex-Bytes, durch Leerzeichen getrennt). Der ESP32 schreibt sie an den
Sensor und antwortet `# Befehl gesendet (5 Byte)` oder `# Befehl fehlgeschlagen (nicht verbunden?)`.

Der ESP32 fragt Magnetfeld, Quaternion, Temperatur und Akku selbst im 50-ms-Takt ab (Zyklus von 20 Ticks):
Tick 4 Quaternion, Tick 9 Temperatur, Tick 14 Akku, sonst Magnetfeld.

Beim Öffnen des Ports kann der ESP32 durch die DTR/RTS-Leitungen neu starten. Die ersten Bytes sind dann
Boot-Meldungen bei anderer Baudrate (Müllzeichen). Der Server ignoriert Zeilen, die er nicht lesen kann.

## Server-interne Nachrichten (`/ws`, nur für die mitgelieferte Webseite)

Der Hauptkanal der Webseite (`ws://…/ws`) ist **kein stabiles Interface**. Für eigene Programme `/ws/fusion` und
`/api/latest` benutzen. Nachrichtentypen von `/ws`: `status`, `fusion` (Einstellungen), `data` (Messwerte plus
`hdg`, `hdg_rel`, `hdg_mag`, `yaw_f`, `north_set`), `mag`, `quat`, `temp`, `batt`, `reg`, `raw61`.

Steuer-Endpunkte (POST, nur von `localhost`, Antwort JSON):

| Endpunkt | Inhalt |
|---|---|
| `/api/connect` | `{"mode":"serial"\|"demo"\|"off","port":"COM7","baud":921600}` |
| `/api/north` | setzt Norden (keine Daten nötig) |
| `/api/fusion` | `{"facing":"+Y","mag":"weak","decl":0}` (alle Felder optional) |
| `/api/calibration` | Kalibrierung `{"off":[..],"scale":[..],"perm":[..],"sign":[..],"std":..}` oder `{"reset":true}` |
| `/api/cmd` | `{"action":"rate","code":10,"save":false}`, `{"action":"magcal","phase":"start"\|"stop"}`, `{"action":"readreg","reg":52}` |

`GET /api/ports` liefert Ports, Verbindungszustand, Fusion-Einstellungen und Kalibrierung.

## Befunde an diesem Sensor (Messungen)

### Eingefrorene Beschleunigung und Gyro

- In `0x61`-Paketen und in den Registern `0x34`–`0x39` bleiben Beschleunigung (−13, −22, −10 Rohwerte) und Gyro (0, 0, 0)
  über viele Minuten konstant, auch wenn der Sensor gedreht wird. Das rohe Paket bestätigt: Der Parser liest richtig.
- Die Beschleunigungswerte sind genau `−Offset / 5` der gespeicherten Beschleunigungs-Offsets (Register `0x05`–`0x07` = 65, 109, 50).
  Das spricht dafür, dass der Rohwert des Beschleunigungssensors immer 0 ist. Bei einer früheren Messung waren die Konstanten
  andere (14, −29, −6), die Offsets haben sich also zwischendurch geändert (Ursache unbekannt).
- Roll, Pitch, Yaw, Quaternion, Magnetfeld und Temperatur bewegen sich normal.
- Offen: ob Roll/Pitch auf der Schwerkraft beruhen (Magnet-Test, siehe README). Mögliche Maßnahme: Werkseinstellungen
  zurücksetzen (`FF AA 00 01 00`); löscht auch Kalibrierwerte. Wenn das nichts bringt: beim Verkäufer reklamieren
  und die obigen Registerwerte mitschicken.

### Register-Auszug (Stand der Messung)

| Register | Wert | Bedeutung |
|---|---|---|
| `0x00` SAVE | 0 | |
| `0x01` CALSW | 0 | kein Kalibriermodus aktiv |
| `0x02` | 0 | |
| `0x03` RATE | 8 | 50 Hz |
| `0x04` BAUD | 9 | |
| `0x05`–`0x07` | 65, 109, 50 | Offsets Beschleunigung |
| `0x08`–`0x0A` | 0, 0, 0 | Offsets Gyro |
| `0x0B`–`0x0D` | −1222, −1372, −4194 | Offsets Magnetfeld (sensorintern) |
| `0x24` | 0 | AXIS6 = 0: **9-Achsen-Algorithmus** (Yaw nutzt das Magnetometer) |
| `0x34`–`0x39` | −13, −22, −10, 0, 0, 0 | Beschleunigung, Gyro (eingefroren) |
| `0x3D`–`0x3F` | Roll, Pitch, Yaw | `raw/32768·180` → ° |
| `0x40` | z. B. 2913 | Temperatur 29,13 °C |

Weitere Register (z. B. `0x1F`–`0x2D`) haben Werte, deren Bedeutung hier nicht bekannt ist.

### Magnetfeld

- Betrag nach Kalibrierung ca. 510 mG (bei ±2 Gauss/16 Bit), das passt zum Erdfeld.
- Mit Messungen über alle Lagen (140 s Aufnahme) passte die **unveränderte Achsenzuordnung** (X, Y, Z) am besten
  (Streuung der Inklination 4,6° gegenüber 12,9° für die nächstbeste). Der Versatz lag bei ca. (810, −796, 1035) Rohwerten.
- Heading aus dem Magnetometer und aus dem Sensor-Yaw stimmten innerhalb weniger Grad überein.
  Dabei ist zu beachten: Der Sensor läuft im 9-Achsen-Modus, sein Yaw nutzt also selbst das Magnetfeld.

### Datenrate

Die Pakete kommen paarweise (zwei im Abstand von ca. 1 ms, dann ca. 43 ms Pause). Mittlere Rate ca. 50 Hz, wie eingestellt.
