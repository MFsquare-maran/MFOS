# Kalibrierung des LSM9DS1 (9DOF) im Boot

Stand 29.11.2026. Der Sensor wurde im Boot gegen einen Referenzsensor (WitMotion WT9011) kalibriert und die Kalibrierung in die Hauptfirmware eingebaut. **Die Firmware ist nicht gebaut und nicht am Boot geprüft.** Die Rechnung des Treibers wurde auf dem PC (g++ mit Attrappen für Arduino und die SparkFun-Bibliothek) gegen die Python-Auswertung verglichen: Kurs aus dem Magnetometer weicht im Mittel 0,4° ab (Std), die Neigung um höchstens 2°.

## Ergebnis

| Grösse | Wert | Quelle |
|---|---|---|
| Einbau | Chip-X zeigt nach vorne, Z nach oben, auf 1,7° genau | Schritt 3 |
| Neigung (Roll, Pitch) | Streuung 0,9° und 1,4° gegen die Referenz | Schritt 5 |
| Kurs | etwa 3 bis 4° (Test auf einer zweiten Aufnahme: 3,75°); an der Aufnahme selbst 1,8° | Schritt 4 |
| Kurs-Versatz | +19,4° (Einbau, Missweisung etwa 3°, geschätzte Strassenrichtung 15° ± 2°) | Schritt 4 |
| Feldfehler des Magnetometers | 2,8 % | Schritt 3 |

Die Zahlen gelten für diesen Raum und den Zustand des Boots bei der Messung (ohne Motorstrom). Der Kurs mit laufendem Motor unter Wasser ist **nicht geprüft**.

## Was dabei gefunden wurde (nicht vergessen)

1. **SparkFun `begin()` setzt alle Einstellungen zurück.** Skala und Rate müssen nach `begin()` mit `setGyroScale()` usw. gesetzt werden, sonst läuft der Chip mit ±2 g und 245 °/s. Das gilt auch für jeden anderen Code, der `settings.*` vor `begin()` schreibt.
2. **Empfindlichkeit:** Gyro und Magnetometer mit den Datenblattwerten rechnen (17,5 mdps und 0,14 mgauss je Zähler bei ±500 °/s und ±4 gauss). `Bereich / 32768` ist hier um 13 % falsch. Die Beschleunigung stimmt mit 0,122 mg je Zähler bei ±4 g.
3. **Die Beschleunigungsachsen sind gegenüber Gyro und Magnetometer gespiegelt** (Determinante −1). Boot-rechts = +Chip-Y bei der Beschleunigung. Ohne diese Beachtung läuft der Kurs im falschen Drehsinn und Backbord und Steuerbord sind vertauscht.
4. **Der Referenzsensor taugt nur beschränkt als Wahrheit.** Im 9-Achsen-Modus nutzt sein Yaw dasselbe gestörte Magnetfeld. Auch im Gyro-Modus (Befehl `FF AA 24 01 00`) zeigte er bei derselben Drehung zwischen 322° und 360°. Als Massstab für den Kurs dient darum der Gyro des Chips, auf den gesetzten Anfangskurs gebunden, mit Bias aus den ruhigen Stellen und auf 360° pro volle Runde skaliert. Die Referenz bleibt gut für Roll und Pitch.
5. **Der Kurs-Fehler ist fest am Boot** (wiederholt sich von Lauf zu Lauf in Form und Grösse) und lässt sich mit einer Deviationstabelle (Ordnung 2) abziehen: 6,5° → etwa 3,7°.

## Ablauf (wiederholbar)

1. Test-Firmware `firmware/TESTS/test_imu` auf das ESP32 im Boot, `firmware/TESTS/test_kompass/esp32_bridge` auf das Bridge-ESP (beide mit VS Code).
2. `python server.py` im Ordner `firmware/TESTS/test_kompass/cube_server`, Seite `http://127.0.0.1:8765/assistent`, Bridge verbinden.
3. Schritte 2 bis 5 durchgehen (Ruhig liegen, Drehen und Kippen in 7 Lagen, Richtungstest, Neigungstest). Die Berichte und Rohdaten landen in `cube_server/reports/`.
4. Schritt 7 speichert `tools/cal_lsm9ds1.json`. Daraus erzeugt `python firmware/TESTS/test_imu/tools/export_header.py` die Kopfdatei `firmware/firmware/lib/LSM9DS1Sensor/LSM9DS1Calibration.h` (nicht von Hand ändern).
5. Die Lage live: `http://127.0.0.1:8765/boot`.

## Firmware (Treiber `lib/LSM9DS1Sensor/`)

- Alle Werte der Klasse gelten im Bootrahmen (X rechts, Y vorne, Z oben). Roll: Steuerbord unten = +. Pitch: Bug hoch = +. Kurs: Bug-Richtung, 0 = Norden, im Uhrzeigersinn.
- `update()` ist nicht blockierend und liest nur, wenn der Chip neue Werte hat. Bus 1 (GPIO19/23) wird nur von dieser Klasse benutzt.
- Gyro-Bias wird beim Start gemessen (Boot etwa 1 s ruhig halten, sonst gilt der Ersatzwert aus der Kalibrierung) und im Stillstand langsam nachgeführt.
- Kurs: Der Gyro führt, das Magnetometer zieht mit etwa 4 s Zeitkonstante nach. Bei Feldstärke ausserhalb ±25 % der erwarteten (Störung) wird nicht nachgeführt (`isMagDisturbed()`).
- **Das Boot muss vor einem Start nicht nach Norden gestellt werden.** Der Kurs ist absolut (Magnetometer mit Versatz und Deviationstabelle). Er braucht beim Einschalten nur einen ruhigen Moment für den Gyro-Bias.

## Kurs aus dem GPS dazunehmen (Entwurf, nicht gebaut, nicht getestet)

Der M8N liefert einen Kurs über Grund (`gps.getCourse()`) und das Tempo. Beim Fahren lässt sich das mit dem Kompass verrechnen. Der Kurs über Grund ist aber **nicht dasselbe wie die Richtung des Bugs**: Wind, Strömung und Abdrift (Seitenversatz) trennen die beiden. Er ersetzt den Kompass darum nicht.

**Wann der GPS-Kurs brauchbar ist** (alle Bedingungen zusammen):
- Gültiger Fix, HDOP klein (Schwelle noch festlegen).
- Tempo über etwa 1 bis 1,5 m/s. Darunter springt der Kurs, im Stand ist er wertlos. Das Rauschen sinkt mit dem Tempo: je schneller, desto besser. (Die Zahlen des M8N sind **nicht geprüft**, die Schwellen stammen aus allgemeiner Erfahrung und sind zu messen.)
- Das Boot fährt geradeaus (Drehrate klein, Ruder nahe Mitte). In Kurven zeigt der Kurs über Grund etwas anderes als der Bug.

**Drei Verwendungen, von sicher zu riskant**
1. **Prüfen (am sichersten):** Weichen Kompass-Kurs und GPS-Kurs bei Geradeausfahrt dauernd um viel ab (etwa > 20°), meldet die Firmware «Kompass unplausibel» (Ereignis oder Warnung). Das fängt Störungen durch Motorstrom und eine falsch eingebaute Kalibrierung.
2. **Navigation:** Für das Fahren zum Wegpunkt zählt, wohin das Boot sich wirklich bewegt. Bei Tempo steuert der Regler auf den Peilwinkel zum Wegpunkt mit dem Kurs über Grund als Rückmeldung (Bahnfehler). Der Kompass-Kurs bleibt der schnelle Wert für das Ruder, der GPS-Kurs korrigiert die langsame Abdrift. Bei Langsamfahrt nur der Kompass.
3. **Kompass nachführen (heikel):** Aus der Differenz «GPS-Kurs − Kompass-Kurs» bei Geradeausfahrt kann man einen kleinen Versatz lernen. **Gefahr:** Konstanter Wind oder Strömung (Abdrift) sähe dann wie ein Kompassfehler aus, und das Boot würde sich eine falsche Korrektur beibringen. Sicherer ist: nur lernen, wenn Fahrten in entgegengesetzte Richtungen vorliegen (die Abdrift hebt sich im Mittel auf), den Versatz auf wenige Grad begrenzen (etwa ±8°) und sehr langsam nachführen (Minuten). Sonst nur Variante 1 verwenden.

**So würde ich es rechnen:** Der bestehende Kurs-Filter bleibt die Grundlage (Gyro führt, Magnetometer zieht langsam nach, siehe oben). Der GPS-Kurs kommt als zweite, **gewichtete** Messung dazu:
- Jede Messung bekommt eine Unsicherheit: Magnetometer etwa 4° bei ungestörtem Feld, sonst gross oder aus; GPS-Kurs etwa umgekehrt proportional zum Tempo, bei Kurve, Stand oder schlechtem HDOP aus.
- Gewicht je Messung = 1 / Unsicherheit². Der Fehler zum gefilterten Kurs wird mit diesem Gewicht (und der Zeitkonstante) eingerechnet. Das ist der Aufbau eines einfachen Kalman-Filters mit Gyro-Bias als zweiter Grösse. Ein Komplementärfilter mit zwei Quellen reicht für den Anfang.
- Der GPS-Kurs hat eine Verzögerung (etwa 0,1 bis 0,3 s plus Rechenzeit des Empfängers). Darum den Kompass-Kurs aus einem kleinen Ringpuffer zum Zeitpunkt der GPS-Meldung vergleichen, nicht den aktuellen.
- GPS-Kurs und Kompass-Kurs getrennt halten (zwei Werte: `heading` und `course_over_ground`). Das Dashboard kann beide zeigen, und der Abstand zwischen beiden ist die Abdrift.

**Vorher zu messen:** Wie gross die Abweichung bei ruhigem Wasser tatsächlich ist, die Einstellrate des M8N (5 bis 10 Hz, siehe `docs/regler.md` 5a) und der Kompass bei laufendem Motor. Ohne diese Zahlen sind die Schwellen oben Platzhalter.

## Offen

- Kurs bei laufendem Motor unter Wasser prüfen und, falls nötig, die Deviationstabelle dort neu bestimmen.
- Der Kurs-Versatz hängt an der geschätzten Strassenrichtung (15°). Mit genauer Richtung (Karte) neu rechnen: `heading_offset_deg` ändert sich um denselben Betrag.
- Firmware bauen und am Boot prüfen (Kurs, Roll, Pitch gegen die Referenz über `/boot`).
- Missweisung ändert sich mit Ort und Zeit (Bern etwa 3° Ost, ändert sich langsam).
