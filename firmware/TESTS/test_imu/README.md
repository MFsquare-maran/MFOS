# test_imu: LSM9DS1 (9DOF) im Boot prüfen und kalibrieren

**Ziel:** Der 9DOF im Boot (LSM9DS1) soll Roll, Pitch und vor allem die **Richtung (Heading)** richtig liefern. Als
Gegenprobe dient der Referenz-Kompass in `../test_kompass` (WitMotion WT9011, ESP32-Bridge, PC-Server), der neben dem
9DOF im Boot sitzt. Die Hauptfirmware (`../../firmware`) wird dafür **nicht** angefasst. Erst wenn hier alles stimmt,
kommen die Ergebnisse (Konstanten und Formeln) in die Hauptfirmware.

```
 Boot:   LSM9DS1 ──I2C── ESP32 (test_imu) ──USB──┐
                                                 ├──► PC: tools/imu_tool.py  (prüfen, aufnehmen, kalibrieren)
 Boot:   WT9011 ──BLE── ESP32 (Bridge) ──USB──► cube_server (http://127.0.0.1:8765) ──┘
```

Der ESP32 im Boot rechnet bewusst **nichts**: keine Offsets, keine Achsentausche, kein Heading. Er schickt die Rohwerte
des Chips. Die ganze Auswertung läuft am PC. So lässt sich jede Annahme (Achsenlage, Vorzeichen, Einbauwinkel) mit
Daten prüfen statt zu raten, und alles ist wiederholbar.

## Läuft auf dem ESP32 im Boot, mit allem verbunden: sicherer Zustand

Die Test-Firmware gehört auf das ESP32 **im Boot** (nicht auf das ESP32 der Referenz-Bridge). Sie steuert nichts, setzt aber
am Anfang von `setup()` die gefährlichen Pins fest: **GPIO5 (`PCA_OE`) auf HIGH** (Licht und Pumpe über den PCA9685 aus),
**GPIO25 (ESC) und GPIO18 (Servo) auf LOW** (kein Signal). Das LTE-Modem (PWRKEY), GPS, SBUS und Bus2 werden nicht angefasst.
Der Sender steuert in dieser Firmware **nichts** (SBUS wird nicht gelesen). Bei Tests mit laufendem Motor die Schraube ab lassen.
Vor dem Start von `setup()` (Bootloader, rund eine halbe Sekunde) sind die Pins noch hochohmig; das lässt sich in der Firmware
nicht ändern.

## Einbau (so ist er angenommen)

| Gerät | Lage |
|---|---|
| Referenz (WT9011) | USB-C-Stecker zeigt **nach vorne** (Fahrtrichtung), Z oben. Daraus: Boot-Y = −Y der Referenz, Boot-X = −X der Referenz |
| LSM9DS1 im Boot | Chip-**X** zeigt nach vorne, Z oben. Daraus (Z oben): Boot-Y = X des Chips, Boot-X = −Y des Chips |

**Bootrahmen:** X rechts (Steuerbord), Y vorne (Bug), Z oben. Heading = Richtung der Y-Achse (Bug), 0 = Norden, 90 = Osten,
im Uhrzeigersinn. Die Auswertung berechnet die Einbaulage aus den Daten und zeigt, wie weit sie von dieser Erwartung abweicht.
Stimmt die Annahme nicht (zum Beispiel Chip-Z nach unten), steht das im Bericht.

## Neu: kabellos und geführt (Bluetooth + Test-Assistent)

Das Boot muss sich beim Kalibrieren frei drehen lassen, darum geht der Datenstrom zusätzlich per **Bluetooth** raus:

- Das ESP32 im Boot (diese Firmware) ist ein BLE-Peripheral «MFOS-IMU» und schickt rohe 20-Byte-Pakete (Zähler des LSM9DS1). USB bleibt zusätzlich möglich.
- Das **Bridge-ESP** am PC (`../test_kompass/esp32_bridge`) ist BLE-Central und hält **zwei Verbindungen gleichzeitig**: Referenzsensor (WT9011) und Boot-ESP. Beide laufen über denselben USB-Port zum PC, mit derselben Uhr (Zeit der Bridge).
- Der Server (`../test_kompass/cube_server`) hat die Seite **/assistent**: sie führt Schritt für Schritt (ruhig liegen, drehen und kippen, Richtungstest, Neigungstest, optional mit Motor), nimmt auf, wertet mit `tools/imu_tool.py` aus und speichert `tools/cal_lsm9ds1.json`.

Start: beide ESP einschalten, im `cube_server` ordner `python server.py`, im Browser `http://127.0.0.1:8765/assistent`, Bridge-Port wählen, «Mit Bridge verbinden».
Ohne Hardware ausprobieren: `python server.py --sim-assistant`.

**Stand:** Der Ablauf wurde nur mit der Simulation getestet. Die BLE-Firmware (beide ESP) ist weder gebaut noch an Hardware geprüft. Der Rest dieser Datei (USB, `imu_tool.py` von Hand) gilt weiter.

## Einrichten

1. **Referenz-Server starten** (`../test_kompass/cube_server/start_server.bat`), in der Webseite mit dem Referenz-ESP verbinden
   (COM7). Dort **Blickachse −Y** wählen (= USB-C-Richtung = Bug) und, wenn die Referenz gerade wie das Boot nach Norden
   zeigt (oder bekannt ausgerichtet ist), **«Blick jetzt nach Norden»** drücken. Das Magnet-Kalibrieren der Referenz
   ist weiter nötig (README test_kompass).
2. **Test-Firmware auf den Boot-ESP laden:** in VS Code den Ordner `test_imu` öffnen (nicht den Hauptordner), PlatformIO →
   *Upload*. Danach im Serial Monitor (921600 Baud) erscheint eine `H,…`-Zeile und viele `I,…`-Zeilen. Zeigt sie
   `imu=FEHLT`, stimmt die Verdrahtung nicht (I2C Bus1: GPIO19 SDA, GPIO23 SCL, Adressen 0x6B und 0x1E).
   **Den Serial Monitor wieder schliessen**, sonst ist der Port belegt.
3. **Python:** `numpy`, `scipy`, `pyserial` sind installiert. Alles im Ordner `tools/`:

```
python imu_tool.py check   --port COM5                      # 10 s ruhig liegen: Zustand der Rohdaten
python imu_tool.py record  --port COM5 --seconds 90         # drehen und kippen: Aufnahme (mit Referenz)
python imu_tool.py analyze rec_<Zeit>.csv                   # auswerten, Kalibrierung speichern
python imu_tool.py live    --port COM5 --cal cal_lsm9ds1.json   # laufender Vergleich mit der Referenz
```

`COM5` ist ein Beispiel: den Port des Boot-ESP im Geräte-Manager nachsehen. Ohne Referenz: `--no-ref` (die Auswertung
kalibriert dann nur das Magnetometer und nimmt die erwartete Einbaulage an).

## Ablauf der Kalibrierung

1. **`check`** (Aufbau flach und ruhig): prüft Rate (soll ca. 50/s), Beschleunigung (|a| ≈ 1 g), Gyro-Bias, Magnetfeld und
   Rauschen. Hier zeigt sich zuerst, ob der Chip überhaupt gesund ist.
2. **`record`** (90 s, **das Wichtigste**): Aufbau (Boot oder das Modul mit beiden Sensoren) **langsam** in alle Richtungen
   drehen: eine volle Drehung flach, dann jede Seite nach unten, auf den Kopf, über alle Kanten. Zwischendurch ein
   paar Sekunden ruhig halten (die Schwerkraft-Auswertung braucht ruhige Lagen). Weg von Metall, Lautsprechern, Netzteilen
   und Kabeln mit Strom. Die Anzeige «Mag-Spanne» zeigt, wie viel abgedeckt ist.
3. **`analyze`** gibt einen Bericht und schreibt `cal_lsm9ds1.json` und die C++-Konstanten (`MAG_OFFSET`, `MAG_TO_BOAT`,
   `ACC_GYRO_TO_BOAT`, `GYRO_BIAS_DPS`, `HEADING_OFFSET_DEG`) für die Firmware.
4. **`live`** zeigt zur Kontrolle laufend Heading, Roll und Pitch des LSM9DS1 neben der Referenz.

### Was der Bericht sagt

| Abschnitt | Bedeutung, Zielwert |
|---|---|
| Magnetometer | Hard-Iron-Versatz und Soft-Iron-Matrix; Abweichung der Feldstärke nach der Kalibrierung unter **3 %** = gut; Abdeckung mindestens 7 von 8 Oktanten (sonst nur Versatz und Skala je Achse) |
| Achsenlage | Welche Chip-Achsen das Magnetometer im Beschleunigungsrahmen hat. Der Winkel zwischen Schwerkraft und Feld (Inklination, Bern ≈ 63°) muss in allen Lagen gleich sein; der Abstand zur zweitbesten Zuordnung zeigt, wie sicher sie ist |
| Einbaulage | Drehung Chip → Boot aus Schwerkraft und Magnetfeld im Vergleich mit der Referenz, Abweichung von der Erwartung |
| Heading | konstanter Versatz Referenz − LSM (Einbau, Missweisung, wie die Referenz Norden hat) und **Restfehler**: Std unter etwa **2°** wäre sehr gut; die Fehlerform (1× und 2× Heading) sagt, ob Hard- oder Soft-Iron-Reste bleiben |

Der **Versatz** ist nur so gut wie der Norden, den du in der Referenz gesetzt hast. Für den absoluten Norden die Referenz
einmal sorgfältig auf einen bekannten Kurs (Karte, Handy-Kompass weit weg von Metall, später GPS-Kurs) ausrichten.

## Prüfungen vor dem Einbau in die Hauptfirmware

- Aufnahme **mit laufendem Motor** (Gas ein, Schraube aus dem Wasser/ab!) wiederholen und vergleichen: Der Motorstrom
  verschiebt das Magnetfeld. Ist der Heading-Fehler dann deutlich grösser, muss der Sensor weiter weg vom Motor und
  den Stromkabeln (`docs/regler.md` 5a).
- Auswertung wiederholen an einem anderen Tag/Ort: Der Versatz und die Kalibrierung sollen sich kaum ändern.
- Roll und Pitch gegen die Referenz (`live`): Vorzeichen und Betrag müssen passen. Zu beachten: Die Referenz hat einen
  eingefrorenen Gyro und Beschleunigungssensor (README test_kompass), ihre Roll/Pitch stammen vermutlich aus dem internen
  Algorithmus. Passt der Winkelfehler in `analyze` schlecht, liegt das eher an der Referenz als am LSM9DS1.

## Dateien

```
test_imu/
├─ platformio.ini        Projekt für den Boot-ESP (nur Bibliothek SparkFun LSM9DS1)
├─ src/main.cpp          Rohdaten-Stream: I,µs,ax,ay,az,gx,gy,gz,mx,my,mz,mnew   (g, °/s, gauss)
├─ tools/
│  ├─ imu_tool.py        check, record, analyze, live
│  └─ selftest.py        Selbsttest der Auswertung mit künstlichen Daten (ohne Hardware)
└─ README.md
```

`python tools/selftest.py` prüft, dass die Auswertung bekannte Einbaulage, Versatz und Heading aus künstlichen Daten wiederfindet
(Stand: bestanden). Mit echter Hardware ist noch nichts gemessen.

## Offen, nicht geprüft

- Die Test-Firmware wurde **nicht gebaut** (PlatformIO lädt beim ersten Bauen Bibliotheken, hier noch nicht gemacht).
- Die Roll/Pitch-Konvention der Referenz (Euler Z-Y-X, Roll um X, Pitch um Y) ist aus dem README abgeleitet; `analyze` probiert
  die vier Vorzeichen-Kombinationen und nimmt die beste.
- Gyro: nur Bias aus ruhigen Stellen. Die Temperaturabhängigkeit und eine Fusion mit Gyro folgen später.
