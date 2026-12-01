# CLAUDE.md – MFOS

Modellboot mit ESP32-Firmware (`firmware/`) und Web-Dashboard (`dashboard/`). Das Boot soll autonom Koordinaten abfahren, die man über das Netz schickt. Der Besitzer spricht Deutsch, **alle Texte in der Oberfläche, in Kommentaren und in Dokumenten sind deutsch** (Schweizer Schreibweise ohne «ß», also «gross», «Strasse»).

## Karte des Projekts

```
firmware/firmware/        PlatformIO, ESP32 (Arduino). include/pins.h = zentrale Pin-Belegung
  lib/<Gerät>/            Treiber, eine Klasse pro Ordner
  src/MAIN/main.cpp       Hauptfirmware      src/TEST/main.cpp  Hardware-Selbsttest
firmware/TESTS/           Testwerkzeuge für die Sensoren (nicht die Hauptfirmware)
  test_imu/               Test-Firmware LSM9DS1 (Rohdaten per USB und Bluetooth) + tools/ (Auswertung, Kalibrierung)
  test_kompass/           Referenzsensor WT9011, ESP32-Bridge (BLE), cube_server (Python): Test-Assistent /assistent, Lage /boot
  vehicle_test/           Test der Sicherheitsschicht (firmware/firmware/lib/Vehicle) am PC mit g++, kein ESP nötig
  nav_test/               Test der Navigation (firmware/firmware/lib/Nav: Fahrgebiet, Mission, Return Home, Führung) am PC mit g++
  settings_test/          Test von INI, Parametern und Pumpenregel (firmware/firmware/lib/Settings) am PC mit g++
  rc_test/                Test der Fernsteuerung (SBUS) mit der Hauptfirmware: python rc_test.py --port COMxx, schreibt einen Bericht
  hw_test/                Hardware-Test mit der Test-Firmware MFOS_hwtest (firmware/firmware/src/HWTEST): Servo, Motor, Strom, Temperaturen, LEDs, Pumpe, GPS in einem Skript, python hw_test.py --port COMxx
dashboard/                HTML/CSS/JS ohne Build, Mockup mit Simulation (js/state.js)
deploy/                   Server als Docker-Compose-Stack für Portainer (siehe unten)
  docker-compose.yml      mosquitto (MQTT, Klartext), auth (Login-Dienst), web (Caddy, Dashboard hinter dem Login), hinter einem Reverse Proxy
  auth/                   Login-Dienst (Python, nur Standardbibliothek): server.py, static/ (Anmeldeseite, Logo, Hintergrundbild)
  .env.example            Vorlage der Einstellungen; echte Werte nur in Portainer oder in .env (nie in Git)
docs/schnittstelle.md     VERTRAG Boot ↔ Dashboard (einzige Quelle der Wahrheit)
docs/firmware-aufgaben.md  Sammelliste: was die Firmware können muss (mit Status)
docs/dashboard-3d-und-planer.md  Technik der 3D-Szene, der Karte und des Missionsplaners
.claude/launch.json       startet das Dashboard in der Vorschau (Name: dashboard, Port 8765)
```

Stand: Treiber vorhanden, Dashboard als Mockup fertig (Live mit 3D-Szene auf swisstopo-Karte mit Gelände, Fahrgebiet als Pflicht, Rückweg und Umweg im Gebiet), **Firmware (Stand 30.11. abends): WLAN, NTP, MQTT über wss, Einstellungen/Fahrgebiet/Kurse auf der SD-Karte, scharf/NOT-AUS, Licht, Pumpe sind am Boot bestätigt; Start, Mission, Return Home, Soft sind gebaut, aber nur am PC geprüft, am Boot und auf dem Wasser nicht erprobt; LTE, Testmodus und Tuning fehlen.** Das Dashboard hat die Datenquelle «Echte Daten» (MQTT/WebSocket). Der Server-Stack in `deploy/` läuft in Portainer (mit `MQTT_WEBSOCKETS` und Dashboard-Benutzer), ein Backend dahinter gibt es noch nicht. **Plan SD-Karte, WLAN, MQTT, Dashboard-Anbindung: `docs/verbindung-plan.md`.** **Aktueller Stand, Entscheidungen, offene Punkte und die Reihenfolge fürs Weitermachen: `docs/stand-und-naechste-schritte.md` (Abschnitt 0 ist der neueste). Zuerst lesen, wenn eine Sitzung beginnt. Was die Firmware können muss: `docs/firmware-aufgaben.md`. Wie 3D-Szene und Planer gebaut sind: `docs/dashboard-3d-und-planer.md`.**

## Befehle

```bash
# Dashboard: Server starten, dann http://localhost:8765
python -m http.server 8765 --directory dashboard      # in Claude Code: preview_start mit "dashboard"

# Firmware (PlatformIO, auf dem Entwicklungsrechner nicht installiert, Build nie geprüft)
pio run -d firmware -e MFOS_Main
pio run -d firmware -e MFOS_test
```

Es gibt **keine automatischen Tests**. Dashboard-Änderungen im Browser prüfen (Konsole auf Fehler, betroffene Ansicht durchklicken). Nach Änderungen an JS oder CSS den Browser-Cache umgehen (hartes Neuladen oder `?v=N` an die URL, Dateien mit `fetch(url, {cache: 'reload'})` neu holen), sonst testet man alten Code. Das Browser-Fenster der Vorschau zeigt `file://` nur als Schnappschuss, darum immer über den Server.

## Server (`deploy/`): Konventionen

- **Entschieden:** MQTT auf eigenem **Mosquitto**, kein ThingsBoard. Der Stack läuft **hinter einem Reverse Proxy** unter `mfos.mfsquare.ch`, **TLS macht der Proxy**. Der Stack enthält darum keine Zertifikate, kein Let's Encrypt, keine eigene CA. Das Dashboard ist von aussen erreichbar, darum zählt Sicherheit mehr als Bequemlichkeit.
- **Klartext-MQTT (Port 1883) nie ins Internet.** Der Reverse Proxy läuft auf einem **anderen Server**, der Port ist darum nur an der **LAN-Adresse** dieses Servers erreichbar (`MQTT_BIND`, Pflichtvariable), nie auf `0.0.0.0`, in der Firewall nur für den Proxy offen, nie am Router weitergeleitet. Das Boot muss über TLS des Proxys kommen (Weg A: Stream mit TLS auf 8883, Weg B: `wss://…/mqtt`, siehe `deploy/README.md`).
- **Nie Geheimnisse ins Repository:** keine Passwörter, Schlüssel, `.env`, Zertifikate (`.gitignore` und `.dockerignore` schützen, nicht darauf verlassen). In Dateien nur Platzhalter wie `CHANGE_ME_…`. Passwörter erzeugen `deploy/tools/gen-secrets.*`.
- **Dauerhafte Daten nur im Datenordner `DATA_DIR`** (Standard `/serverdata/server/mfos-dashboard`, je Dienst ein Unterordner, als Bind-Mount), **keine benannten Docker-Volumes**. Die Unterordner legt der Betreiber **einmal von Hand** an (`chown` auf den Benutzer des Dienstes, Befehl in `deploy/README.md`), es gibt keinen Init-Container. Neuer Dienst mit Daten: Befehl in der Anleitung ergänzen und im Startskript des Dienstes prüfen, dass der Ordner beschreibbar ist (Beispiel `deploy/mosquitto/entrypoint.sh`).
- Alles Einstellbare kommt aus Umgebungsvariablen (`deploy/.env.example` führt jede auf). Neue Variable: in `.env.example`, `docker-compose.yml` (mit `:?` bei Pflicht) und `deploy/README.md` nachziehen.
- Die Startskripte (`entrypoint.sh`) **verweigern den Start** bei fehlenden, kurzen (< 20 Zeichen) oder Platzhalter-Passwörtern. Das nicht aufweichen.
- Haltung der Container: kein Root wo möglich, `cap_drop: ALL`, `no-new-privileges`, schreibgeschütztes Dateisystem, Speicher- und Prozessgrenzen, kein `docker.sock`, Ports nur an der LAN-Adresse veröffentlichen (`WEB_BIND`, `MQTT_BIND`), nie ins Internet. Neue Dienste bekommen dieselbe Haltung (`x-hardening` in der Compose-Datei).
- Shell-Skripte und Container-Dateien **mit LF-Zeilenenden** (`.gitattributes` erzwingt es), POSIX-`sh` (Alpine/BusyBox), kein Bash-Spezifisches.
- Mosquitto-Konfiguration: Kommentare nur in eigenen Zeilen (keine am Zeilenende). Listener-Optionen wie `max_connections` **hinter** den jeweiligen `listener` schreiben, sonst legt Mosquitto einen zusätzlichen Standard-Listener auf Port 1883 an («Address in use»). `per_listener_settings` nicht verwenden (veraltet).
- Auf dem Entwicklungsrechner läuft **kein Docker**, Änderungen am Stack sind dort nicht startbar. Skripte mit `bash -n` prüfen, `docker-compose.yml` mit einem YAML-Parser, erzeugte Konfiguration mit einem Attrappen-Test, und **ehrlich sagen, dass der echte Start erst in Portainer geprüft wird**. Die Rückmeldung kommt dann über die Container-Logs des Besitzers.
- Das Dashboard läuft unter strenger CSP (siehe `deploy/web/Caddyfile`): keine Inline-Skripte, keine neuen Fremd-Domains ohne Eintrag dort. Dasselbe gilt für die Anmeldeseite (`deploy/auth/static/`, keine Inline-Skripte).
- **Anmeldung:** Caddy fragt per `forward_auth` bei `auth:9091/auth/verify`. `/login`, `/auth/*` und `/mqtt` sind ohne Sitzung erreichbar, alles andere nicht. Benutzer und Passwort sind `DASHBOARD_USER`/`DASHBOARD_PASSWORD` (gleiche Regeln wie vorher: mindestens 20 Zeichen, kein Platzhalter). Der Dienst bekommt keinen Port nach aussen.

## Dashboard: Konventionen

- **Kein Framework, kein Bundler.** Skripte als IIFE, gemeinsamer Namensraum `window.MFOS` (`M`). Ladereihenfolge steht am Ende von `index.html`: `tune-defs.js`, `state.js`, `fence.js`, `ui.js`, `courses.js`, `recorder.js`, `map.js`, `view-live.js`, `view-details.js`, `view-boat.js`, `plan.js`, `view-mission.js`, `view-plan.js`, `view-fence.js`, `tune-sim.js`, `view-*.js`, `app.js`. **Jedes Skript hat `?v=N`: nach einer Änderung an JS oder CSS alle `?v=` erhöhen**, sonst testet man (und der Besitzer) alten Code. Abhängigkeiten nur nach unten, nie auf später geladene Dateien beim Laden (erst zur Laufzeit).
- **Datenquelle umschaltbar:** Einstellungen → «Datenquelle»: **Simulation** oder **Echte Daten** (`M.source`, `M.actions.setSource`, gespeichert in `localStorage`). Bei «Echte Daten» verbindet `js/live.js` über MQTT/WebSocket (`wss://…/mqtt`, Bibliothek lokal in `vendor/mqtt/`) mit eigenem Dashboard-Benutzer (Passwort wird im Dashboard eingetippt, nie ausgeliefert); die Simulation steht dann still. Seit 30.11. kann die Firmware auch Fahrgebiet, Home, Kurse, `start`, `rth`, `soft`, Licht, Pumpe, Verbrauchszähler (siehe `docs/firmware-aufgaben.md`, Navigation); nur Test (`testStart` …), Tuning und LTE fehlen noch und werden im Dashboard abgewiesen. Das Dashboard sendet alle 2 s `ping` (Herzschlag für den Verbindungs-Failsafe des Boots). Fernsteuer-Qualität (`rc_signal`, `rc_quality`) steht im Kopf («Sender») und warnt nur in Manuell und Manuell Soft. Nur mit einer Attrappe getestet, nicht gegen den echten Server. In der Simulation lässt sich der **Standort des Boots setzen** (Breite, Länge, optional Kurs, «Auf Home», «30 m vor den Wegpunkt», `M.actions.simSetPos`); das Boot springt dorthin (nur zum Testen). Ein Pill «Simulation» oben zeigt, dass die Werte simuliert sind.
- **Eine Datenquelle:** `js/state.js` (`MFOS.state`, `MFOS.actions`, `MFOS.on('tick'|…)`). Ansichten lesen den Zustand und senden Befehle über `MFOS.actions`, sie erfinden keine Werte. Für den echten Betrieb wird nur `state.js` ersetzt.
- **Parameter** definiert allein `MFOS.PARAM_DEFS` (Schlüssel, Einheit, Bereich, Standard). Neues Feld dort ergänzen, die Ansicht Einstellungen zeichnet es selbst. Eingaben immer über `M.readParam` lesen, Felder über `M.paramField` zeichnen (km/h ↔ m/s).
- **Einheiten intern:** Geschwindigkeit km/h. Anzeige über `M.spd`, `M.fmtSpd`, `M.spdUnit`. Nie km/h fest in Text schreiben.
- **Sicherheitsabfragen** über `M.confirm({title, text, check, type, danger})`, nicht `window.confirm`.
- **Aktionen mit Quittung:** Befehle gehen durch `send()` in `state.js` (Verzögerung, Toast, Log). Schnelle Regler (Test) nutzen `testSet` ohne Quittung.
- Zeichnen bei jedem `tick` (1 Hz) nur, was sich ändert. Eingabefelder mit Fokus nicht überschreiben, Knöpfe nicht neu erzeugen, solange der Nutzer sie drückt.
- Karten: In der 3D-Szene swisstopo-Kacheln mit Gelände (Einzelheiten: `docs/dashboard-3d-und-planer.md`), in den Leaflet-Karten (Missionsplaner, Replay) Esri-Kacheln (OpenStreetMap-Kacheln sind für diese App gesperrt, 403). Das Boot-Symbol passt sich der Karte an (`.map-dark`, `.map-light`, `.map-sat`).
- **Missionsplaner:** Rechnung in `js/plan.js` und `js/fence.js` (kein DOM, in Node prüfbar), Oberfläche in `view-mission.js`, `view-plan.js`, `view-fence.js`. Wegpunkte tragen optional `speed`, `radius`, `hold`, `light` (Abschnitt zu diesem Punkt); `M.resolveWps` muss sie behalten. Auf der Karte gibt es **einen** Klick-Modus gleichzeitig (`M.setPick`). Technik und Formeln: `docs/dashboard-3d-und-planer.md`.
- Hell und Dunkel über CSS-Variablen in `css/style.css`. Neue Farben als Variable anlegen.
- Das Dashboard soll auf Desktop, Tablet **und** Handy funktionieren (Navigation unten ab 760 px). **Die Seite Live füllt das Fenster ohne Scrollen** (Querformat: Karte links, Seitenspalte mit Tabs Übersicht/Details/Einstellungen rechts; Hochformat: Karte oben, Spalte unten; Karte folgt per `ResizeObserver`). Die Top-Leiste zeigt nur die wichtigen Werte (Verbindung, Scharf, Modus, LTE, GPS, Akku, ESC, Leck); Strom, Verbraucht, Rest, Innen, Pumpe, Licht und LTE-Daten stehen als Karten in Live → Details (Zeigerskalen sind Annahmen). Neue Elemente auf Live gehören in einen Tab oder müssen ohne Scrollen passen. Die Mitte von Live ist **eine** Ansicht (es gibt keinen Reiter «Karte» mehr, die Karte steckt als Untergrund darin): das **Boot im Wasser in 3D** in einer **festen Welt 1:1** (Meter, Ursprung Home; das Boot fährt und dreht sich darin, weich nachgeführt): Szene nach **Tageszeit** (Himmel, Wasser, Licht und Kartenhelligkeit folgen dem echten Sonnenstand am Home-Punkt, `M.sunPos`) mit Wellen, Bug- und Spurwelle, **alle Wegpunkte als Bojen** an ihrem echten Platz (rot blinkend, die zuletzt erreichte bleibt grau stehen), Pfad, **Ankunftsradius**, dazu ein **Kompassring** 5 cm über dem Wasser und **15 grosse Werte-Karten mit analogen Anzeigen links und rechts** in fester Reihenfolge (`js/view-boat.js`, Daten in `js/view-details.js`). Ferne Marken wachsen mit der Entfernung. **Karte und 3D sind verschmolzen:** Beim Herauszoomen blenden Himmel und Wasser aus und die Leaflet-Karte (liegt unter der Szene, nur Kacheln, gedreht mit der Kamera) blendet ein (`syncMap`, ab etwa 25 m Höhe bis 110 m, als Satellitenbild; Leaflet bleibt auf ganzen Zoomstufen, Feinzoom, Verschiebung und Drehung macht eine CSS-Transformation, darum läuft es flüssig; Kamera bis 150 km weg); Boot, Bojen und Pfad bleiben darüber. Beim Hineinzoomen umgekehrt. Die Karte ist Teil der 3D-Szene: swisstopo-Kacheln (`wmts.geo.admin.ch`, CORS erlaubt; Typ wählbar: Luftbild swissimage, Karte farbig, Karte grau, gemerkt in `mfos-mapkind`) als Gitter mit **Gelände** aus den AWS-Höhenkacheln (Terrarium, `s3.amazonaws.com`, höchstens Stufe 15; Null = Höhe am Home-Punkt, Land unter 0,4 m über dem Seespiegel bleibt flach; die Schweizer Höhendaten swissALTI3D gibt es nur als Mesh/GeoTIFF, nicht als Kacheln, darum nicht eingebaut). Ausserhalb der Schweiz sind die swisstopo-Kacheln leer. Das Wasser wird über 600 m Höhe ausgeblendet liegen als texturierte Vierecke 8 cm **über** dem Wasser, drei Zoomstufen um den Blickpunkt (`updateTiles` in `view-boat.js`, fehlgeschlagene Kacheln werden nach 2,5 s neu geladen). Sie ist immer voll deckend. Die Kacheln sind undurchsichtig und werden vor dem Boot gezeichnet, ohne Tiefe zu schreiben (`renderOrder` z − 30), damit eine grobe Stufe mit anderer Höhe das Boot nie überdeckt. Der Wasserspiegel liegt auf Höhe der Karte (y folgt der Karte unter dem Boot), das Boot steht auf dieser Höhe (Rumpf halb im Boden). Von oben gibt es keine Wassersimulation (der Shader verwirft sie, die Karte ist der Boden); geht die Kamera unter den Spiegel, blendet die Karte aus und man sieht Wasser-Unterseite und Seegrund. Boots-Spur und Bugwelle sind Bänder auf der Karte. Der Himmel ist nicht durchsichtig und wird als Erstes gezeichnet (`renderOrder` −100). Die Karte zeigt dann keine eigenen Linien und Marken, die zeichnet die 3D-Szene. **Darstellung:** Der Knopf oben rechts wechselt Auto (nach Tageszeit, Standard), Hell und Dunkel; das gilt für die ganze Oberfläche und die 3D-Szene (`M.themePref`, `M.setThemePref`). Auf Tablets werden die Karten und die Werte der Seitenspalte kleiner; das Mausrad zoomt kräftig (`zoomSpeed`). Lampen von Boot und Bojen beleuchten Boot **und Wasser**. Die Kamera darf unter Wasser. In der Kartenansicht (herausgezoomt) sieht Live aus wie der Missionsplaner: keine Bojen und Lichter, sondern nummerierte Pins (`.wp-pin.map3d`), gestrichelte Linie und Ankunftskreise mit echtem Radius. Das Boot schaukelt bewusst nur schwach (`SWAY`). Modelle `assets/boat.glb` und `assets/buoy.glb`, three.js lokal in `vendor/three/` (nur beim ersten Öffnen geladen), Teile werden nach ihrem Inventor-Namen gefunden, siehe `tools/optimize-model/README.md`. Nach Layout-Änderungen mehrere Fenstergrössen prüfen (1920×1080, 1366×768, 1024×768, 768×1024, 375×812, 812×375).

## Firmware: Konventionen

- Neue Pins nur in `firmware/include/pins.h`. Pro Gerät eine Klasse in `firmware/lib/<Name>/`, `update()` nicht blockierend, im Task aufgerufen.
- Arduino-Core 2.x **und** 3.x müssen gehen (`#if ESP_ARDUINO_VERSION_MAJOR >= 3`, siehe `Actuators`).
- Alles, was Gas, Ruder oder Pumpe bewegt, läuft durch **eine** Stelle, die scharf, NOT-AUS, Testmodus und Grenzen prüft. Direktes Schreiben an ESC oder Servo ausserhalb davon ist ein Fehler.
- I2C Bus 2 (BMP280, INA226, PCA9685, ADS1115) wird von mehreren Tasks genutzt: nur mit Mutex.
- Kommentare auf Deutsch, im Stil des vorhandenen Codes.

## Schnittstelle (Kurzfassung, Details in `docs/schnittstelle.md`)

Transport: **MQTT 3.1.1 über TLS, JSON**, Broker Mosquitto (`deploy/`), TLS beendet der Reverse Proxy (`mfos.mfsquare.ch`, Port 8883 oder `wss` auf 443 unter `/mqtt`). Topics `mfos/<id>/telemetry|status|event|cmd|ack|tune`. Das Boot meldet sich mit Benutzername = Kennung und starkem Passwort an, **prüft das Zertifikat** (Let's Encrypt, festgelegtes Wurzelzertifikat) und braucht dafür die richtige Uhrzeit. Ein Boot darf nur seine eigenen Topics.

**Die Firmware muss senden:**

| Was | Schlüssel / Inhalt |
|---|---|
| Telemetrie (schnell, Standard 1 s, bis 100 ms) | `t`, `lat`, `lon`, `speed`, `course`, `heading`, `roll`, `pitch`, `bat_v`, `bat_a`, `bat_w`, `bat_mah`, `bat_wh`, `temp_hull`, `temp_esc`, `cmd_throttle`, `cmd_rudder` |
| Zustand (sofort bei Änderung) | `mode` (`MANUAL`/`SOFT`/`AUTO`/`RTH`/`STOP`/`ESTOP`), `armed`, `test`, `wp_active`, `mission_id`, `mission_name`, `pump_on`, `pump_mode`, `pump_speed`, `light_mode`, `leak`, `fix`, `link` (`lte`/`wifi`/`none`) |
| Langsam (≥ alle 10 s) | `pressure`, `sats`, `hdop`, `lte_dbm`, `lte_operator`, `lte_tech`, `wifi_ssid`, `wifi_rssi`, `wifi_ip`, `data_lte_mb_today`/`_reset`/`_total`, `uptime_s`, `fw`, `boot_id` |
| Ereignisse | `boot`, `armed`, `disarmed`, `estop`, `estop_released`, `mission_started`, `mission_done`, `home_reached`, `stopped`, `failsafe`, `test_started`, `test_ended`, `net_switch`, `wifi_result`, `counter_reset` |
| Quittung zu jedem Befehl | `{id, ok}` oder `{id, ok:false, error}` innerhalb 2 s |
| Online-Status | retained, «offline» als Last Will |

**Die Firmware muss empfangen und ausführen können:**

| Gruppe | Befehle |
|---|---|
| Fahren | `arm`, `disarm`, `start`, `manual` (Funke steuert), `soft` + `setSoftSpeed` (Tempo vom Dashboard, Ruder von der Funke), `stop`, `rth`, `estop`, `release` |
| Konfiguration | `setMission` (Wegpunkte, auch `{home:true}`, mit Abschnittswerten `speed`/`radius`/`hold`/`light`, bis 500, in Stücken), `setActive`, `skip`, `setFence` (Fahrgebiet mit Sperrflächen), `setHome`, `setParams` (`cruiseSpeed`, `maxThrottle`, `arriveRadius`, `loop`, `loopCount`, `reserve`, `failsafe`, `linkTimeout`, `pumpOn`, `pumpOff`, `telemetry`, …) |
| Aktoren | `setLight` 0–5, `setPumpMode` `auto`/`on`/`off`, `setPumpSpeed` 10–100 |
| Zähler | `resetConsumption`, `resetLteData` |
| Verbindung | `setNetMode` `auto`/`lte`/`wifi`, `setWifi` (ssid, password), `forgetWifi` |
| Test | `testStart`, `testEnd`, `testSet` (`motor` mit Totmann, `servo`, `pump`, `pumpSpeed`, `light`) |
| Regler | `setTune` (Werte `<gruppe>.<name>`, Liste in `dashboard/js/tune-defs.js`), `tuneDefaults`, `tuneRestore`, `tuneMarkGood`, `tuneMode` (Modus `TUNE`, nur von der Seite Tuning aus), `tuneStep`/`tuneStop` (Sprungtest nur scharf in `TUNE`; das Boot zeichnet auf und lädt den Verlauf danach auf `mfos/<id>/tune`, `tuneFetch` holt Fehlendes), siehe `docs/schnittstelle.md` 6a |

Befehlsform: `{"id","cmd","args","ts","ttl_ms"}`. Das Dashboard berechnet Akku-Prozent, Restlaufzeit, Distanzen, ETA, Alarme und Fahrten-Kennzahlen selbst, die Firmware liefert das nicht.

**Wer eine Seite der Schnittstelle ändert, ändert zuerst `docs/schnittstelle.md`, dann `dashboard/js/state.js` (Simulation und Schlüssel) und die Kurzfassungen in `CLAUDE.md` und `dashboard/README.md`.**

## Sicherheitsregeln, nie abschwächen

00. **Ohne Fahrgebiet kein Scharfschalten, kein Start, kein Return Home.** Return Home fährt nur im Fahrgebiet (kürzester Weg, nie die Gerade ans Ufer). Führt auch auf der Mission die Gerade zum nächsten Wegpunkt aus dem Gebiet, fährt das Boot selbständig den kürzesten Weg im Gebiet (Umweg); ohne Weg stoppt es.

0. Vor jedem Scharfschalten im Dashboard erscheint die **Checkliste** (`M.preflight`, `docs/schnittstelle.md` 8a): automatische Prüfungen sperren bei ✕, alle Haken sind Pflicht. Nicht abkürzen. Das Tuning läuft nur im Modus `TUNE`, den es nur auf der Seite Tuning gibt (Verlassen der Seite beendet ihn und entschärft).

1. Nach jedem Start und nach NOT-AUS ist das Boot **nicht scharf**. `start` und `rth` nur wenn scharf.
2. NOT-AUS wirkt sofort ohne Rückfrage. Freigeben verlangt eine Eingabe und lässt das Boot entschärft.
3. Testmodus nur bei entschärftem, gestopptem Boot. Motor nur mit Totmann, höchstens 10 s am Stück. Pumpe höchstens 30 s.
4. Befehle verfallen (`ttl_ms`), nach Verbindungsabbruch wird nichts nachgeholt.
5. Alle Schranken gelten im Boot. Das Dashboard darf sie anzeigen, nie allein darauf verlassen.
6. WLAN-Passwörter nie anzeigen, protokollieren oder zurücksenden.
7. Die Firmware verbindet nie ohne Prüfung des Serverzertifikats (kein «unsicher»-Modus), auch nicht zum Testen.
8. Keine Zugangsdaten, Schlüssel oder `.env` ins Repository.
9. **Die Fernsteuerung steuert nur Gas und Ruder im Modus `MANUAL` und nur das Ruder im Modus `SOFT`.** Keine Pumpe, keine Lichter, kein NOT-AUS, kein Scharfschalten, kein Moduswechsel per Sender. **Das Dashboard hat immer Vorrang** und der Sender kann seine Befehle nie aufheben oder die Kontrolle übernehmen (`docs/schnittstelle.md` Grundregel 6). Stand der Firmware (30.11., nicht gebaut): Pumpe und Lichter werden nicht mehr vom Sender geschaltet, Gas und Ruder gehen nur im Modus `MANUAL` durch (Startmodus, bis es die Dashboard-Anbindung gibt), `SOFT`, scharf, NOT-AUS und der Vorrang des Dashboards fehlen noch.

## Regeln für die Arbeit hier

- **Nichts über die Hardware behaupten, was nicht im Code oder Datenblatt steht.** Unbekanntes als «nicht geprüft» kennzeichnen (zum Beispiel ob der A7670E einen eigenen Datenzähler hat).
- Firmware wurde nie gebaut (kein PlatformIO). Ehrlich sagen, dass Firmware-Änderungen ungetestet sind.
- Beim Umbenennen oder Verschieben Verweise in den Dokumenten mitziehen.
- Keine Zugangsdaten, Schlüssel oder echte Koordinaten des Besitzers in Dateien schreiben (die Karte nutzt Platzhalter am Greifensee).
- Nicht committen oder pushen ohne ausdrückliche Bitte.

## Offene Entscheidungen

0. **Login-Bildschirm und Logout-Knopf** fürs Dashboard: **gebaut am 01.12.** als eigener Login-Dienst `deploy/auth/` (Option E, Passwort ohne Zweitfaktor, ein Benutzer, Sitzung im Speicher, Sperre nach Fehlversuchen, Abmelden-Knopf in der Kopfleiste). Der Dienst ist am PC getestet, das Zusammenspiel mit Caddy und Docker **erst in Portainer**. Zweitfaktor und mehrere Benutzer sind offen (kämen mit dem Backend). Details: `deploy/README.md`, Abschnitt «Anmeldung».
0d. **Missionsplaner erweitert (Dashboard fertig, Boot offen):** Abschnittseinstellungen (Tempo, Radius, Warten, Licht je Wegpunkt), Muster im Suchgebiet (Bahnen, Schnecke, `js/plan.js`), Vorlagen, Werkzeuge mit Rückgängig, Sperrflächen im Fahrgebiet, Vorschau im Zeitraffer, Akku-Reserve, Runden und «Weiter ab», Replay mit Plan-Vergleich. Vertrag: `docs/schnittstelle.md` 5 und 6c. Später (Backend nötig): Zeitplan und mehrere Boote.
0c. **Fahrgebiet (Pflicht):** im **Dashboard gebaut** (`js/fence.js` Rechnung, `js/view-fence.js` Zeichnen im Missionsplaner, Checkliste, Rückweg im Gebiet beim Return Home, 3D-Linie und -Wand). Vertrag: `docs/schnittstelle.md` 6b (`setFence`). **Im Boot** seit 30.11. in `firmware/firmware/lib/Nav/` (PC-geprüft, am Boot nicht gebaut/geprüft): setFence/getFence, Stopp beim Verlassen. **Offen:** Test am Boot und auf dem Wasser. Nicht wieder durch einen Kreis ersetzen: der Besitzer will ein selbst gezeichnetes Netz.
0b. **Seite «Tuning»** (vier Regler: Tempo, Kurs, Gierrate, Bahn, dazu Ruder, Gas, Annäherung, Filter, Strombegrenzung): **als Mockup gebaut** (`js/tune-defs.js` = Werteliste, Grenzen, Standardwerte; `js/tune-sim.js` = Platzhalter-Boot für die Sprungtests; `js/view-tuning.js`). Vertrag: `docs/schnittstelle.md` 6a, Begründung und offene Hardwarefragen: `docs/regler.md`. Die Standardwerte und das Platzhalter-Boot sind **nicht gemessen**. Die Firmware hat bisher keinen Regler.
1. **Backend** hinter Mosquitto: Speicherung, Fahrten, Kurse, Befehle mit Verfall, Anmeldung mit Zweitfaktor. (ThingsBoard ist entschieden **nicht**.) Bis dahin zeigt das Dashboard nur Simulation und sollte nicht mit echten Daten betrieben werden.
2. **UART:** ESP32 hat 3 UARTs (USB, GPS, SBUS), das LTE-Modem wäre die vierte. **Entschieden und seit 01.12. gebaut** (`firmware/firmware/lib/Lte`, nur Arduino-Core 3.x, Umgebung `MFOS_Main_core3`, **nie gebaut, nicht am Boot geprüft**): LTE per PPP, nur auf Dashboard-Befehl und nur bis zum Neustart; dabei liegt UART0 (USB) auf den Modem-Pins, die USB-Konsole ist aus, dafür gibt es die **Konsole im Dashboard** (MQTT-Thema `console`). USB-Flashen geht weiter. Hardware-Risiken (GPIO5, 25, 33 teilen sich Leitungen mit dem Modem): `docs/verbindung-plan.md`. `pins.h` nennt UART1 für das Modem, das stimmt dann nicht mehr (`RcReceiver` nutzt UART1).
3. **Vollgas-Geschwindigkeit** (Dashboard nimmt 14 km/h bei 100 % Gas an) messen und als Parameter einführen.
4. Aktion bei kritischem Akku, kritischer ESC-Temperatur.
5. Option «Position halten» bei Verbindungsverlust (ESC fährt nur vorwärts): wahrscheinlich streichen.
6. Datenmenge bei 100 ms Sendeintervall über LTE (rund 400 MB pro Tag).
7. Anmeldung, mehrere Boote.

## Zustand nach dem Neuladen (Dashboard, Simulation)

`js/state.js` merkt sich alle 2 s in `localStorage` (`mfos-state`): Home, Position, Kurs, Parameter, Pumpe, Licht, Verbindungsart; der Missionsplaner merkt Entwurf und Home (`mfos-planner`). **Nicht** gemerkt werden scharf, Modus und Testmodus: nach dem Laden ist das Boot immer entschärft (Sicherheitsregel 1). Neue Einstellungen, die ein Neuladen überstehen sollen, dort ergänzen. Kurse speichern ihr Home (`course.home`); das Laden eines Kurses im Planer setzt dieses Home.
