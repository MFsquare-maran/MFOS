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
