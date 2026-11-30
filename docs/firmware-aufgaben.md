# Was die Firmware können muss (Sammelliste)

**Stand: 28.11.2026.** Diese Liste fasst zusammen, was das Dashboard voraussetzt und die Firmware liefern oder tun muss. **Quelle der Wahrheit ist `docs/schnittstelle.md`** (Vertrag); hier steht nur die Arbeitsliste mit Verweisen. Die Firmware wurde **nie gebaut** (PlatformIO ist auf dem Entwicklungsrechner nicht installiert), alles unten ist ungetestet.

Legende: ☐ fehlt, ◐ vorhanden aber ungebaut oder ungetestet, ✓ vorhanden und geprüft (heute nichts).

## 1. Plattform und Verbindung

| | Aufgabe | Verweis |
|---|---|---|
| ☐ | Erster Build prüfen (`pio run -d firmware -e MFOS_Main` und `MFOS_test`), Arduino-Core 2.x **und** 3.x | `CLAUDE.md` |
| ☐ | **UART-Konflikt:** USB, GPS, SBUS und LTE-Modem brauchen vier UARTs, der ESP32 hat drei | `CLAUDE.md` «Offene Entscheidungen» 2 |
| ☐ | Uhrzeit vor dem Verbinden (GPS, NTP oder Modem), sonst scheitert die Zertifikatsprüfung | schnittstelle 2 |
| ☐ | MQTT 3.1.1 über TLS **mit Zertifikatsprüfung** (kein «unsicher»-Modus, auch nicht zum Testen), Benutzer = Kennung, starkes Passwort | schnittstelle 2, 9 |
| ☐ | Weg A (TCP-Stream mit TLS im Proxy, Port 8883) oder Weg B (`wss://…/mqtt`) festlegen; B braucht einen MQTT-Client mit WebSocket | schnittstelle 13 Punkt 11 |
| ☐ | TLS auf dem A7670E (AT-Befehle) oder im ESP32 über die Modemverbindung: nicht entschieden, nicht geprüft | schnittstelle 13 Punkt 10 |
| ☐ | Last Will «offline» und retained Status | schnittstelle 3 |
| ☐ | Umschalten LTE ↔ WLAN, `setNetMode`, `setWifi`, `forgetWifi`; WLAN-Passwörter nie anzeigen, protokollieren oder zurücksenden | schnittstelle 10, `CLAUDE.md` Regel 6 |
| ☐ | I2C Bus 2 (BMP280, INA226, PCA9685, ADS1115) nur mit Mutex | `CLAUDE.md` |

## 2. Senden (Boot → Server)

Genaue Schlüssel und Takte: schnittstelle 3 bis 5.

- ☐ **Telemetrie** schnell (Standard 1 s, bis 100 ms): Position, Kurs, Lage, Akku (V, A, W, mAh, Wh), Temperaturen, Sollwerte.
- ☐ **Zustand** sofort bei Änderung: `mode`, `armed`, `test`, `wp_active`, Mission, Pumpe, Licht, `leak`, `fix`, `link` und **neu `fence`** (Anzahl Punkte, 0 = keins).
- ☐ **Langsam** (≥ alle 10 s): Druck, Satelliten, HDOP, LTE-/WLAN-Werte, Datenzähler, `uptime_s`, `fw`, `boot_id`.
- ☐ **Ereignisse**: `boot` (mit vollem Parametersatz und **`fence: {points}`**), `armed`, `disarmed`, `estop`, `mission_*`, `home_reached`, `stopped` (mit Grund), `failsafe`, `geofence_exit`, Testmodus, Netzwechsel, WLAN-Ergebnis, Zählerrücksetzung.
- ☐ **Quittung** `{id, ok}` oder `{id, ok:false, error}` innerhalb 2 s zu **jedem** Befehl.
- Das Dashboard rechnet Akku-Prozent, Restlaufzeit, Distanzen, ETA, Alarme und Kennzahlen selbst (schnittstelle 11), die Firmware liefert das nicht.

## 3. Empfangen und ausführen (Server → Boot)

Befehlsform `{"id","cmd","args","ts","ttl_ms"}`; **verfallene Befehle werden nicht nachgeholt** (Regel 4).

| | Gruppe | Befehle |
|---|---|---|
| ☐ | Fahren | `arm`, `disarm`, `start`, `manual`, `soft` + `setSoftSpeed`, `stop`, `rth`, `estop`, `release` |
| ☐ | Konfiguration | `setMission` (auch `{home:true}`), `setHome`, `setParams` |
| ☐ | **Fahrgebiet (neu)** | **`setFence`** mit Sperrflächen (siehe Abschnitt 4) |
| ☐ | Aktoren | `setLight` 0–5, `setPumpMode`, `setPumpSpeed` 10–100 |
| ☐ | **Ablauf (neu)** | `setActive`, `skip`, `setMission` in Stücken (`part`/`parts`, bis 500 Punkte) |
| ☐ | Zähler | `resetConsumption`, `resetLteData` |
| ☐ | Verbindung | `setNetMode`, `setWifi`, `forgetWifi` |
| ☐ | Test | `testStart`, `testEnd`, `testSet` (Motor mit Totmann ≤ 10 s, Pumpe ≤ 30 s) |
| ☐ | Regler | `setTune`, `tuneDefaults`, `tuneRestore`, `tuneMarkGood`, `tuneMode`, `tuneStep`, `tuneStop`, `tuneFetch` (schnittstelle 6a, Liste der Werte in `dashboard/js/tune-defs.js`) |

## 4. Fahrgebiet (Pflicht), neu

Vertrag: schnittstelle **6b**. Das Dashboard zeichnet das Polygon im Missionsplaner und sendet `setFence {poly:[{lat,lon}, …]}`.

- ☐ Speichern im Flash (rund 800 Byte), Meldung im Ereignis `boot` und im Zustand.
- ☐ Prüfen und sonst `{ok:false, error:"invalid_arg"}`: 3 bis 100 Punkte, keine Selbstüberschneidung, Fläche ≥ 100 m², Home liegt drin und in keiner Sperrfläche; höchstens 5 **Sperrflächen** (je 3 bis 24 Punkte, ganz im Gebiet).
- ☐ **Ohne Fahrgebiet lehnen `arm`, `start` und `rth` ab** (`error:"no_fence"`).
- ☐ Laufend prüfen: Punkt im Polygon (lokale Meter um den ersten Punkt, Strahlverfahren), nur mit gültigem GPS-Fix, Hysterese 3 m. Verlassen: Ereignis `geofence_exit` mit `dist_m` und eine **Aktion (noch zu entscheiden, schnittstelle 13 Punkt 3)**.
- ☐ `setMission` lehnt Wegpunkte ausserhalb ab (`error:"outside_fence"`).
- ☐ **Return Home** fährt den **kürzesten Weg im Fahrgebiet**: Sichtbarkeitsgraph über die um 6 m versetzten Ecken des Randes und der Sperrflächen, Dijkstra (Beispiel: `dashboard/js/fence.js`, Funktion `route`). Kein Weg: `rth` ablehnen (`error:"no_route"`).
- ☐ **Umweg auf der Mission:** Führt die Gerade zum nächsten Wegpunkt aus dem Gebiet, plant das Boot selbständig den kürzesten Weg im Gebiet zu diesem Punkt, fährt über die Zwischenpunkte und fährt direkt weiter, sobald die Gerade frei ist. Kein Weg: Mission stoppen (Ereignis `stopped`, Grund «Kein Weg im Fahrgebiet»). Das Dashboard simuliert genau das (`js/state.js`, `detour`).
- ◐ Hilfsklasse `firmware/lib/Geofence/` (Punkt im Polygon, Abstand zum Rand, Gerade verlässt das Gebiet). **Ungebaut, ungetestet, ohne Wegplanung.** Die Wegplanung muss auf dem ESP32 gerechnet werden (bis etwa 250 Knoten mit Sperrflächen, einmalig beim Start von Return Home und je Strecke; im Browser dauert sie unter 100 ms).

## 5. Sicherheit (nie abschwächen, `CLAUDE.md`)

- ☐ Nach jedem Start und nach NOT-AUS ist das Boot **nicht scharf**; `start` und `rth` nur wenn scharf; NOT-AUS wirkt sofort, Freigeben lässt das Boot entschärft.
- ☐ Alles, was Gas, Ruder oder Pumpe bewegt, läuft durch **eine** Stelle, die scharf, NOT-AUS, Testmodus und Grenzen prüft. Direktes Schreiben an ESC oder Servo ausserhalb davon ist ein Fehler.
- ☐ Testmodus nur bei entschärftem, gestopptem Boot; Motor nur mit Totmann.
- ☐ Tuning nur im Modus `TUNE` (Sprungtests nur scharf in `TUNE`).
- ☐ Failsafe bei Verbindungsverlust (`failsafe`, `linkTimeout`): Stopp oder Return Home (im Fahrgebiet).
- ☐ Aktion bei kritischem Akku (`battCrit`) und kritischer ESC-Temperatur (`escCrit`): noch zu entscheiden (schnittstelle 13 Punkt 4).
- ☐ Alle Schranken gelten im Boot; das Dashboard zeigt sie nur an.
- ☐ Kein Zugangsdaten-, Schlüssel- oder `.env`-Eintrag im Repository.

## 5a. Planer: Abschnitte und Ablauf (neu)

Vertrag: schnittstelle **6c**.

- ☐ Wegpunkte mit **Abschnittseinstellungen** lesen und anwenden: `speed` (statt `cruiseSpeed`, `maxThrottle` gilt weiter), `radius` (statt `arriveRadius`), `hold` (anhalten und N Sekunden warten, Modus bleibt `AUTO`), `light` (Lichtmodus ab dem Abschnitt, am Ende den vorherigen wiederherstellen).
- ☐ Parameter `loopCount` (Runden, 0 = endlos) bei `loop`; Zustand `wp_active` und die Runde melden.
- ☐ `setActive`, `skip`; `stop` pausiert, `start` macht am aktiven Punkt weiter.
- ☐ Mission in Stücken empfangen (`part`/`parts`, bis 500 Punkte, erst mit dem letzten Stück gültig); Speicher im Flash pro Punkt rund 20 Byte.
- Das Boot berechnet **keine** Muster: Suchgebiete, Vorlagen und Schätzungen macht das Dashboard (Wegpunktliste ist die Schnittstelle).

## 6. Fahren und Regelung

- ☐ Modi `MANUAL`, `SOFT`, `AUTO`, `RTH`, `STOP`, `ESTOP`, `TUNE` (schnittstelle 8).
- ☐ Wegpunkte abfahren: Ankunftsradius (`arriveRadius`), Schleife (`loop`), `{home:true}` als Home-Punkt.
- ☐ Tempo auf Gas abbilden. Das Dashboard nimmt **14 km/h bei 100 % Gas an, das ist nicht gemessen**; messen und als Parameter `topSpeed` einführen (schnittstelle 13 Punkt 2).
- ☐ Die stärkere Begrenzung von `cruiseSpeed` und `maxThrottle` gilt.
- ☐ Regler (Tempo, Kurs, Gierrate, Bahn, Ruder, Gas, Annäherung, Filter, Strombegrenzung): Entwurf in `docs/regler.md`; Standardwerte und Platzhalter-Boot im Dashboard sind **nicht gemessen**. Das Boot zeichnet Sprungtests auf und lädt den Verlauf danach auf `mfos/<id>/tune`.
- ☐ **Fernsteuerung: Gas und Ruder in `MANUAL`, nur das Ruder in `SOFT`, sonst nichts; Dashboard hat Vorrang (Entscheidung 30.11.):** Vertrag: `docs/schnittstelle.md` Grundregel 6 und Abschnitt 9 Punkt 8. **Benutzte Kanäle: nur Kanal 1 (Ruder) und Kanal 2 (Gas)**, wie in `pins.h` (`RudderChannel` 0, `ThrottleChannel` 1); ob dein Sender den Steuerstick Ruder auf Kanal 1 und Gas auf Kanal 2 legt, ist am Sender zu prüfen. Alle anderen Kanäle werden nicht gelesen. Umzusetzen: (1) Pumpe und Lichter nicht mehr über die SBUS-Kanäle 8 und 9 (Index, also Kanal 9 und 10) schalten (heute in `main.cpp`, `loop()`); (2) Gas und Ruder des Senders nur durchreichen, wenn der Modus `MANUAL` ist (in `SOFT` nur das Ruder, das Tempo kommt vom Dashboard); in allen anderen Modi Sender ignorieren; (3) kein NOT-AUS und kein Scharfschalten per Sender; (4) Befehle vom Dashboard gelten sofort und lassen sich vom Sender nicht aufheben. **Funkqualität (RSSI):** Das SBUS-Protokoll hat dafür kein Feld, nur die Flags «Frame verloren» und «Failsafe» (die `RcReceiver` schon liest). Der Empfänger ist ein **Radiolink R10DS** (10 Kanäle, laut Handbuch SBUS und PWM gleichzeitig bei roter LED; **nicht am Gerät geprüft**, der gefundene Handbuchtext nennt an Stellen auch das Schwestermodell R12DS). Laut Handbuch (`r10ds_manual_780296.pdf`, 4 Seiten) hat der Empfänger einen **eingebauten Telemetrie-Sensor für Signalstärke und Spannung**, der zum **Sender** (AT9, AT9S, AT10, AT10II) meldet. Der Telemetrie-Anschluss am Empfänger (SCL/SDA/GND) ist für die Module **PRM-01** (Akkuspannung) und **PRM-02** (zwischen Empfänger und Flugcontroller APM oder Pixhawk, bringt GPS, Tempo und Spannung auf das Display des Senders). Die Daten fliessen also **vom Modul zum Empfänger und zum Sender**. Das Handbuch nennt **keinen RSSI-Ausgang** und keinen RSSI-Kanal im SBUS, und keine Pinbelegung oder I2C-Beschreibung für eigene Geräte. Der Anschluss taugt für den ESP32 nach dem Handbuch nicht zum Auslesen. Antennen: mindestens 12 mm weg von Metall und Kohlefaser, weit weg von Motor und ESC (Handbuch). **Funkqualität aus den Paketen (30.11., in `RcReceiver` eingebaut, nicht gebaut, nicht mit dem Sender geprüft):** `getLinkQuality()` (0 bis 100 %, Anteil der Frames der letzten Sekunde ohne «Frame verloren» und ohne Failsafe), `getFrameRate()` (Frames pro Sekunde), `getMaxGapMs()` (längste Pause), `getFramesTotal()`. Auf dem PC mit künstlichen Frames geprüft (20 % verlorene Frames ergeben 82 %, Stille ergibt 0 %). Das ist kein dBm-Wert, sondern ein Mass für den Paketverlust. Die normale Frame-Rate des R10DS (SBUS meist 71 oder 142 Hz) ist **noch nicht gemessen**. Als Telemetrie-Wert (z. B. `rc_lq`) noch nicht im Vertrag. **Gemessen am Boot (30.11., Testskript):** Ruder = Kanal 1, Gas = Kanal 2 (wie vorgesehen), SBUS-Rate 71 Frames/s, Funkqualität 100 %, Signalverlust wird erkannt und sperrt den Motor, Freigabe 0,94 s nach Funk zurück bei Gas unten. Endpunkte: Ruder 168 bis 1832, Mitte 1009; Gas 168 bis 1817 (`RcReceiver` rechnet mit 172 bis 1811, das ergibt Ruder-Mitte 51 % und Gas höchstens 99,x %; nicht korrigiert, am Sender oder per Konstanten abgleichen). **Zweiter Lauf (30.11. 16:06): alle 20 Prüfungen OK** (Gas in fünf Teilen gleichmässig 168 bis 1815, alle Kanäle 3 bis 10 bewegt, Motor bleibt bei «Sender mit Gas oben einschalten» gesperrt, Freigabe 1,01 s nach Gas unten). **Funkverlust:** Der Empfänger hält bei Funkverlust die letzten Werte und meldet Failsafe erst nach **etwa 1,4 s**. Die Frames werden dabei nur zu rund 89 % als «verloren» markiert (nicht lückenlos), darum reichte meine erste Regel «200 ms ununterbrochen verloren» nicht. `hasSignal()` rechnet jetzt mit dem **Anteil verlorener Frames** (gleitender Mittelwert, ab 60 % Funkverlust, unter 30 % wieder da). Am PC mit künstlichen Frames: Signal weg nach 98 ms. **Am Boot gemessen (30.11. 16:14, `rc_test.py --kurz`): Signal weg 0 bis 101 ms nach dem ersten verlorenen Frame** (zwei Ausschaltungen), Failsafe des Empfängers erst 1,4 s später; Motor gesperrt, Freigabe 1,01 s nach Gas unten, mit Gas oben eingeschaltet bleibt er gesperrt. **Fernsteuerung (SBUS) damit fertig geprüft.** **Testskript:** `firmware/TESTS/rc_test/rc_test.py` führt durch Kanalzuordnung, Endpunkte, Funkqualität, Funkverlust und Motorfreigabe und schreibt einen Bericht (`ergebnisse/`). Die Firmware gibt dafür alle 100 ms eine Zeile `RC,…` aus. Prüfen: Handbuch ansehen, dann die rohen Kanalwerte 11 bis 16 (und 5 bis 10) beim Entfernen des Senders beobachten (`RcReceiver::getRaw()`). Ohne RSSI lässt sich die **Funkqualität aus dem Anteil verlorener Frames** und der Frame-Rate der letzten Sekunden schätzen. Das wäre ein neuer Telemetrie-Wert (noch nicht im Vertrag).
- ◐ **Hauptfirmware an die Hardware-Ergebnisse angepasst (30.11., Rechnung am PC mit Attrappen geprüft, nicht auf dem ESP gebaut, nicht am Boot geprüft):** (1) **Abgleich** aus `include/sensor_offsets.h` (NTC- und BMP280-Offset, Faktoren für Spannung und Strom, Wasserschwelle) wird auf die Messwerte angewendet. (2) **GPS:** `GpsModule::configure()` stellt den M8N beim Start ein (5 Hz, 38400 Baud, nur GGA + RMC, Modell «See»), mit Rückfall auf 9600 Baud, wenn das Umschalten nicht greift; die Einstellung ist im Modul nicht gespeichert. Die Wirkung von «nur GGA + RMC» und «See» am M8N ist noch nicht gemessen. (3) **I2C Bus 2 nur mit Mutex** (`wire1Mutex`): Licht-Task, Pumpe, ADS1115 (nur 4 mal pro Sekunde, die Wandlung blockiert etwa 16 ms) und die Lesezugriffe auf INA226 und BMP280 in `loop()`. (4) **Pumpe** läuft nicht mehr über den Sender, sondern folgt dem Motor (100 %, solange Gas über 5 % anliegt, danach 15 s weiter); gemessen fördert sie erst ab etwa 70 %. Ersatzregel, bis es eine Temperaturregel gibt. (5) **Lichter** sind aus, bis das Dashboard sie schaltet. (6) **Modus:** `controlMode` (nur `MODE_MANUAL` und `MODE_STOP`), Gas und Ruder des Senders gehen nur in `MANUAL` durch, `MANUAL` ist der Startmodus bis zur Dashboard-Anbindung. **Offen:** `SOFT`, `AUTO`, `RTH`, `TUNE`, `ESTOP`, scharf und der Vorrang der Dashboard-Befehle (Sicherheitsschicht), Lichtsteuerung, Temperaturregel der Pumpe, Kurs aus dem GPS dazunehmen.
- ◐ **Hardware-Test: restliche Sensoren und Ausgänge in einem Skript (30.11., Firmware und Skript nicht am Boot geprüft, im Simulator und mit Attrappen auf dem PC):** `firmware/TESTS/hw_test/hw_test.py` mit Abschnitten `ruder`, `motor`, `strom`, `temperatur`, `led`, `pumpe`, `gps` (einzeln wählbar mit `--nur` und `--ohne`, Standard: strom, temperatur, led, pumpe, gps). Die Test-Firmware `MFOS_hwtest` kann dazu zusätzlich: Spannung und Strom (INA226), NTC (ADS1115) und BMP280, Wasser-Sensor, PCA9685 freigeben, die vier LEDs einzeln mit PWM und die Lichtmodi 0 bis 5, die Pumpe mit PWM (Totmann 1 s, höchstens 30 s am Stück), GPS-Strom (Fix, Satelliten, HDOP, Positionen pro Sekunde, Prüfsummenfehler) und UBX-Befehle für Messrate und Baudrate des M8N (nicht gespeichert, `gps reset` stellt 9600 Baud und 1 Hz). **Abgleich:** Offsets für die Temperaturen und Faktoren für Spannung und Strom werden gegen Referenzgeräte berechnet und als `firmware/firmware/include/sensor_offsets.h` geschrieben (die Hauptfirmware wendet sie noch nicht an). Koordinaten des GPS werden nicht gespeichert. **Am Boot gemessen (30.11. 17:31, ohne GPS):** Strom stimmt (INA 319 mA, Messgerät 313 mA, Faktor 0,983). Temperaturen: NTC 24,91 °C (Offset −0,50 °C), BMP280 24,18 °C (Offset +0,23 °C), Referenz 24,41 °C; NTC hat 100,4 kΩ bei 24,9 °C (passt zu R25 = 100 kΩ). Wasser-Sensor: trocken 0,0005 V, nass 1,39 V, Schwellenvorschlag 0,70 V (Firmware hat 1,0 V). LEDs: Rot = Bug links, Grün = Bug rechts, Weiss 1 = Mast links, Weiss 2 = Mast rechts, alle dimmbar (Strom bei 100 %: +142, +221, +173, +182 mA), Lichtmodi 0 bis 5 stimmen. **Spannung unklar:** INA226 zeigt 10,59 V gegen 12,03 V am Multimeter und fällt unter Last stark (9,3 V bei 860 mA, 10,56 V bei 260 mA, also etwa 2 Ω plus Festabfall); das ist kein reiner Faktor (nicht übernommen, `VBUS_SCALE` = 1,0). **Geklärt (30.11. 17:50): Mit einem normalen Akku zeigt der INA226 11,137 V gegen 11,100 V am Multimeter, Faktor 0,9967 (0,3 %).** Der Abfall kam also von der vorher benutzten Stromquelle, nicht vom Boot; der INA226 ist in Ordnung, `VBUS_SCALE` = 0,9967, Offset und Widerstand 0. Hinweis: Die Stromquelle mit dem grossen Abfall (etwa 2 Ω) war nicht der normale Akku. Der Test misst darum jetzt zusätzlich unter Last. **Pumpe:** erste Messung ungültig (die Firmware begrenzt einen Lauf auf 30 s, die Stufen 80 und 100 % kamen nicht mehr durch); jetzt jede Stufe als eigener Lauf. **Pumpe (Wiederholung 30.11. 17:53):** jede Stufe als eigener Lauf, Strom steigt von +8 mA (10 %) auf etwa +75 bis +90 mA (90 bis 100 %), **fördert ab 70 %** (nach Gehör und Sicht), PWM wirkt (Drehzahl ändert sich). Die Pumpe braucht also mindestens 70 % Duty, darunter dreht sie, fördert aber nicht. **GPS (draussen, 30.11. 17:55):** Fix sofort (Modul warm), 9,7 Satelliten (min 8), HDOP 1,15 (max 1,6), Höhe etwa 556 m, 0 Prüfsummenfehler bei 9600 Baud 1 Hz, bei 38400 Baud 5 Hz und 10 Hz. Messfehler im Skript: Positionen wurden doppelt gezählt (GGA und RMC), die wahren Raten sind 1, 4,8 und 9,2 Hz (jetzt in der Test-Firmware über die Änderung der Fixzeit gezählt). Bei 10 Hz und 38400 Baud ist die Leitung voll (3828 von 3840 Zeichen/s): die Hauptfirmware sollte mit `gps nmea min` nur GGA und RMC senden lassen oder 115200 Baud nehmen. Im Stand zeigt das GPS im Mittel 1 km/h, höchstens 2,3 km/h (bei 10 Hz 0,6 und 1,4 km/h): unter etwa 3 bis 5 km/h den GPS-Kurs nicht benutzen; Fahrzeugmodell «See» (UBX-CFG-NAV5) dagegen noch zu messen. Bei 5 und 10 Hz sank die Zahl der benutzten Satelliten von 9,7 auf etwa 7 und der HDOP stieg auf 1,9 (Ursache nicht geklärt). Die Hauptfirmware muss Rate, Baudrate, Sätze und Modell beim Start selbst einstellen (nicht gespeichert im Modul).
- ◐ **Hardware-Test Ruder-Servo und Motor (30.11., nicht gebaut, nicht am Boot geprüft):** Umgebung `MFOS_hwtest` (`firmware/firmware/src/HWTEST/main.cpp`) und Skript `firmware/TESTS/hw_test/hw_test.py` (Bericht in `ergebnisse/`). Die Firmware setzt die Grenzen selbst durch: ESC und Servo ohne Signal bis `attach`, Motor nur nach `unlock motor`, Gas höchstens 15 %, Totmann 600 ms, höchstens 10 s am Stück, 3 s Funkstille vom PC = Motor aus. Das Skript fragt nach Mitte, Richtung, Anschlag, Sauberkeit und Motordrehung und misst Spannung und Strom (INA226). **Schraube ab.** Der Test auf dem Rechner (Attrappen) hat die Grenzen und den Totmann geprüft. **Am Boot gemessen (30.11. 16:40):** Ruder Mitte ✔, 0 % = links ✔, 100 % = rechts ✔, kein Anschlag, im zweiten Lauf sauber (im ersten Lauf «nicht sauber», Grund offen). Servo zieht beim Verfahren kurz 0,7 bis 0,8 A, danach etwa 20 mA über dem Ruhestrom von etwa 280 mA bei 12 V. **Motor dreht bei 5 % Gas vorwärts** (ESC arbeitet mit dem Ruhewert 1000 µs, keine Kalibrierung nötig bisher); Strom ohne Schraube kaum höher. Die Zeitfenster des Skripts liefen zuerst in PC-Zeit und waren wegen gebündelter serieller Daten falsch; jetzt in Firmware-Zeit mit Bestätigung des Zustands. Aus dem Test folgt noch nichts für Gas-Kennlinie und Tempo.
- ◐ **Startzustand: alles aus** (29.11., in `firmware/firmware/src/MAIN/main.cpp`, nicht gebaut, nicht am Boot geprüft): Gleich am Anfang von `setup()` sind PCA9685-Ausgänge gesperrt, ESC und Servo ohne Signal. Der Motor wird erst freigegeben, wenn Funk da ist und der Gashebel 1 s unten steht. Ohne Funksignal gehen Motor auf Ruhewert, Ruder in die Mitte, Pumpe und Lichter aus, und die Freigabe ist wieder gesperrt. **Noch offen:** die Sicherheitslogik der Schnittstelle (scharf, NOT-AUS, Verbindungsverlust über LTE) fehlt weiterhin.
- ◐ Kompass: M8N (u-blox) und LSM9DS1; Lage (Roll/Pitch) aus dem LSM9DS1. **LSM9DS1: kalibriert und in der Hauptfirmware eingebaut (29.11.), Firmware nicht gebaut, nicht am Boot geprüft.** Kurs aus Gyro und Magnetometer mit Deviationstabelle, Genauigkeit im Test etwa 3 bis 4°, Roll/Pitch rund 1°. Wie es kalibriert wurde und was dabei gefunden wurde: `docs/sensor-kalibrierung.md`. **Offen:** Kurs bei Motorstrom unter Wasser prüfen, M8N. **Idee:** GPS-Kurs (Kurs über Grund) bei Tempo und Geradeausfahrt zusätzlich einrechnen, als Plausibilitätsprüfung, für die Bahnregelung und evtl. zum langsamen Nachführen des Kompass-Versatzes. Entwurf und Gefahren (Abdrift, Verzögerung): `docs/sensor-kalibrierung.md`, Abschnitt «Kurs aus dem GPS dazunehmen». Nicht gebaut.

## 7. Hardware offen oder nicht geprüft

- Der **A7670E** hat vielleicht einen eigenen Datenzähler: nicht geprüft; bis dahin schätzt das Boot den LTE-Verbrauch.
- **Akku:** Das Modell sagt `Akku_6s_10Ah`, die Standardwerte im Dashboard nehmen 4S an. Noch nicht entschieden; nicht ändern.
- **Drehrichtung des Motors:** Für Vorwärtsfahrt muss er in die andere Richtung drehen als im Modell gezeigt (`PROP_DIR` in `view-boat.js` ist nur Anzeige). Das ESC fährt nur vorwärts.
- **Leck-Sensor:** Lage im Modell ist eine Annahme (`LEAK_POS` in `view-boat.js`).
- «Position halten» bei Verbindungsverlust: wahrscheinlich streichen, das ESC fährt nur vorwärts.
- Datenmenge bei 100 ms Sendeintervall: rund 400 MB pro Tag über LTE; Bündeln oder kompaktes Format prüfen.

## 8. Was das Dashboard bei einem Neuladen nicht speichert (Mockup)

Die Simulation merkt sich Home, Position, Kurs, Parameter, Pumpe, Licht, Verbindungsart und Fahrgebiet im Browser (`localStorage`), **nicht** scharf, Modus und Testmodus. Beim echten Boot gehört der Zustand dem Boot (Flash), das Dashboard liest ihn nach dem Verbinden aus dem `boot`-Ereignis und dem Zustand.

## 9. Reihenfolge fürs Weitermachen (Vorschlag)

1. Build prüfen, UART-Plan, Uhrzeit.
2. MQTT über TLS mit Zertifikatsprüfung, Telemetrie, Zustand, Quittungen.
3. Scharf/NOT-AUS, die eine Stelle für alle Aktoren, Testmodus, `setParams`.
4. Fahren: Autopilot, Wegpunkte, `start`, `stop`.
5. **Fahrgebiet:** `setFence`, Prüfung, Pflicht bei `arm`/`start`/`rth`.
6. **Return Home** und **Umweg** im Fahrgebiet, Failsafe.
7. Regler und Tuning-Aufzeichnung.
