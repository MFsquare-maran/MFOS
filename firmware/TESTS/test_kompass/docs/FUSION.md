# Richtungs-Fusion

Umsetzung: Klasse `Fusion` in `cube_server/server.py`. Die Fusion läuft im Server (nicht im Browser), damit alle
Abnehmer (Webseite, HTTP, WebSocket, UDP) dieselben Werte sehen.

## Idee

Der Sensor ist **kurzfristig** sehr genau (relative Drehung), aber sein **absoluter** Norden ist ungenau
(Raumfeld, Eisen in der Nähe). Der Benutzer legt deshalb Norden fest, und das Magnetometer wird nur noch benutzt,
um die langsame Drift zu begrenzen.

## Größen

- `h_s` = relatives Heading der Blickachse aus dem Sensor-Yaw: `h_s = (−yaw + δ) mod 360`.
  `δ` hängt von der Blickachse ab: `+Y` → 0°, `+X` → 90°, `−Y` → 180°, `−X` → 270°.
- `b` = Versatz. Fusioniertes Heading `= (h_s + b) mod 360`.
- `mh` = Magnet-Heading der Blickachse (neigungskompensiert, mit Kalibrierung und Missweisung).
- `c` = Anker: Magnet-Heading minus fusioniertes Heading in der Lage, in der Norden gesetzt wurde.

## Ablauf

**Start (nach dem Verbinden):** Über die ersten 30 Magnet-Messungen wird `mh − h_s` als Kreis-Mittel gemittelt.
`b` wird daraus gesetzt, das Heading ist dann absolut aus dem Magnetometer.

**„Blick jetzt nach Norden“:** `b = −h_s` (das Heading wird 0). `c` wird aus dem geglätteten Magnet-Heading in
dieser Lage bestimmt (nicht aus einem einzelnen verrauschten Wert).

**Drift-Korrektur** (bei jeder Magnet-Messung, ca. 17 Hz):

```
err = wrap180( mh − c − fusioniert )
b  += err · min(1, dt / τ)
```

`τ` = 120 s (schwach), 45 s (mittel), 15 s (stark); „aus“ schaltet die Korrektur ab. Die Korrektur wird übersprungen, wenn

- der Betrag des Magnetfelds um mehr als 10 % vom Referenzwert abweicht (Störung). Hält die Abweichung länger als
  2 min an, wird sie als neue Normalität übernommen.
- der Sensor sich schneller als 20°/s dreht (Magnet-Messung hinkt hinterher).

Weil `c` den Bezug zum Setzpunkt herstellt, stört ein **dauerhaft** verzerrtes Raumfeld nicht: Nur die Änderung gegenüber
dem Setzpunkt zählt. An einem anderen Ort mit anderem Feld ist das nicht mehr gültig, dann Norden neu setzen.

**Blickachse ändern** oder **neu verbinden:** Norden ist nicht mehr gesetzt, `b` wird neu aus dem Magnetometer bestimmt.

## Ausgabe

Aus dem fusionierten Heading entsteht `yaw_fused = wrap180(−(heading − δ))` (Yaw im Sensor-Sinn). Damit und mit `roll`,
`pitch` des Sensors wird das **fusionierte Quaternion** `quat` berechnet (Z-Y-X). Roll und Pitch werden unverändert vom
Sensor übernommen.

## Tests (Simulation)

Ausführen: `python tests/test_fusion.py` (ohne Sensor, dauert etwa eine Minute).

Künstliche Daten: Magnetrauschen 5°, Sensor-Yaw-Rauschen 0,05°, 17 Magnet-Messungen/s.

| Fall | Ergebnis |
|---|---|
| Start, ruhig, wahres Heading 137° | 136,7° vor dem Knopfdruck |
| Knopfdruck | Heading 0°, nach Drehung um +50°: 49,9° |
| Sensor-Drift 0,02 °/s über 900 s, Magnet *aus* | Fehler 18° |
| gleiche Drift, *schwach* / *mittel* / *stark* | ca. 1,3° / 0,2° / 0,1° |
| 30 s Störung (Feld +30 %, Richtung 40° falsch), *mittel* | höchstens 0,8° Abweichung |
| dauerhaft um 60° verzerrtes Magnetfeld, *mittel* | Endfehler ca. 1° |

Mit dem echten Sensor ist die Fusion **nicht** quantitativ geprüft. Die Drift des Sensor-Yaw wurde nicht gemessen.

## Grenzen

- Nutzt Roll/Pitch/Yaw des Sensors (seine eigene Fusion). Die Beschleunigung und der Gyro des Sensors sind eingefroren
  und gehen nicht ein (siehe README).
- Euler-Winkel: Bei Pitch nahe ±90° ist der Yaw schlecht bestimmt. Dann wird auch das Heading unscharf.
- Das Magnet-Heading setzt voraus, dass Kalibrierung und Achsenzuordnung stimmen.
