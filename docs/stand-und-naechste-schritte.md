# Stand und nächste Schritte (Übergabe)

**Stand: 30.11.2026 (Abend), siehe Abschnitt 0. Abschnitte 1 bis 7 stammen vom 28.11.2026.** Diese Datei fasst zusammen, wo das Projekt steht, was entschieden ist, was noch offen ist und wie man morgen weitermacht. Sie ersetzt keine anderen Dokumente, sie verweist darauf.

## 0. Stand 30.11.2026 (Abend): Boot, Server und Dashboard sind verbunden

Das ist der **neueste** Stand. Die Abschnitte 1 bis 7 darunter stammen vom 28.11. und sind teils überholt (dort stand «Firmware kann die Schnittstelle nicht», «nur Simulation», «kein WLAN/MQTT»). Details zur Firmware: `docs/firmware-aufgaben.md`, zur Verbindung: `docs/verbindung-plan.md`, zu den Sensoren: `docs/sensor-kalibrierung.md`.

### Am Boot und im Browser bestätigt (vom Besitzer geprüft)

- **WLAN, NTP-Uhrzeit, MQTT über `wss://mfos.mfsquare.ch:443/mqtt`** (Weg B, kein Loch im Router, Zertifikat gegen ISRG Root X1 geprüft, Hostname-Prüfung an). Dashboard-Seite «Echte Daten» über einen eigenen Dashboard-Benutzer (`MQTT_DASH_USER`/`MQTT_DASH_PASSWORD`), Passwort wird im Dashboard eingetippt.
- **Einstellungen speichern:** Dashboard → `setParams` → Boot prüft, übernimmt, schreibt auf die SD-Karte (`/mfos.ini`) und liest sie nach dem Neustart wieder. Dashboard liest sie beim Verbinden zurück (`getParams`). WLAN, MQTT-Zugang, Boots-Kennung und Netzart lassen sich auch in der Konsole am Boot setzen.
- **Fahrgebiet und Kurs** gehen vom Dashboard aufs Boot, liegen auf der SD-Karte (`/fence.txt`, `/kurse/<id>.txt`, `/aktiv.txt`) und kommen nach `reset` zurück.
- **`arm` klappt mit Fahrgebiet**, Stopp, NOT-AUS, Manuell (Werkstattmodus), Licht, Pumpe (Regler 0 bis 100: 0 = aus, darüber 70 bis 100 % PWM; mit neuer Firmware und Dashboard Version 109 am 30.11. getestet), Leck-Sensor (Wasser auf den Sensor getan: Alarm im Boot und im Dashboard), Sender-Anzeige («Sender» im Kopf und als Karte, Warnung nur in Manuell und Manuell Soft), Tempo im Stand (Filter, geht auf 0).
- Konsole am Boot (115200): Ausgabe ist im Ruhezustand still, `help` zeigt `sensors`, `watch <s>`, `rc <s>`, `params`, `set`, `save`, `wifi`, `mqtt`, `boat`, `net`, `reset`, `status`, `arm` usw.

### Gebaut, aber NICHT am Boot oder auf dem Wasser erprobt

- **Start, Mission fahren, Return Home, Manuell Soft, Umweg im Gebiet, Stopp beim Verlassen des Gebiets** (`firmware/firmware/lib/Nav/`, PC-Tests: `firmware/TESTS/nav_test` 53, `vehicle_test` 80). Der Start im Trockenen (Motor ohne Last) steht als **nächster Test** an.
- **Annahmen, nicht gemessen:** 14 km/h bei 100 % Gas, Reglerwerte (Kurs/40°, halbes Gas ab 60° Fehler), **Drehrichtung des Ruders** (Ruder über 50 % = Steuerbord), Temperaturschwellen der Kühlpumpe (ein 40 °C, aus 33 °C), Schwellen des Tempo-Filters (3 °/s, 0,03 g, 1,5 km/h).
- **Kurs (Heading)** war nur drinnen ungültig (Magnetfeld 1,4 G statt 0,45 G); draussen und mit laufendem Motor ungemessen. Ohne gültigen Kurs und ohne Fahrt stoppt das Boot in AUTO/RTH nach 3 s.
- **Verbindungs-Failsafe:** das Dashboard sendet alle 2 s `ping`, fehlt er länger als `linkTimeout` (10 s), stoppt das Boot und entschärft (nicht im Werkstattmodus). Verdeckte Browser-Tabs bremsen den Herzschlag: während einer Fahrt das Dashboard sichtbar lassen oder `linkTimeout` erhöhen.
- **Verbindungsabbrüche des Dashboards** (Mosquitto: `exceeded timeout`, etwa nach 1 Minute): Ursache vermutlich gebremster Zeitgeber im Browser. Behoben mit Keepalive 90 s, schnellerem Neuaufbau (1 s) und 8 s Gnadenfrist. **Bestätigt (30.11.): die Verbindung bleibt stabil.**
- **Spitzen in der 3D-Karte:** vermutlich Canvas-Verfälschung von Brave (Rotkanal ±1 = 256 m). Höhenkacheln werden jetzt gesäubert (Version 108). **Bestätigt (30.11.): die Spitzen sind weg**, Ursache war sehr wahrscheinlich das Verfälschen der Höhenwerte durch den Browser (Brave).
- **Tempo-Filter, WLAN-Sparmodus aus, Seriennummer `seq` in der Telemetrie:** eingebaut, am Boot teils bestätigt (Stand 0).

### Entscheidungen von heute

- MQTT über `wss` auf dem HTTPS-Port (Weg B). Kein Weg A, kein Stream auf 8883.
- **LTE nur auf Dashboard-Befehl** (kostet Geld), Standard WLAN. **Nicht gebaut.** Weil der ESP32 nur 3 UARTs hat (USB, GPS, SBUS) und das Modem eine vierte bräuchte, wird bei aktivem LTE UART0 (USB) auf die Modem-Pins gelegt: dann keine USB-Ausgabe (`docs/verbindung-plan.md`). Ungeprüft.
- Einstellungen, WLAN/MQTT-Zugang, Fahrgebiet, Kurse, Home, Zähler liegen auf der **SD-Karte** (Klartext, wer die Karte hat, hat die Passwörter).
- Werkstattmodus (Flag `MFOS_WORKSHOP_MANUAL`, Standard 1): Boot startet im Funkmodus ohne scharf. Endet nur durch ein gelungenes `arm`; `stop`, `estop`, `disarm`, `manual`, `release` und ein gescheitertes `arm` beenden ihn nicht. Auf 0 setzen, wenn es nur noch den Normalbetrieb geben soll.
- Akku: Prozent aus `battEmpty`/`battFull`, Voreinstellung 3S bis 6S LiPo im Dashboard. Die Zellenzahl des Boots ist nicht festgehalten (Spannung ca. 12 V, vermutlich 3S).

### Server (Portainer): was zusätzlich zu Abschnitt 2 gesetzt sein muss

**Seit 01.12.:** zusätzlicher Dienst `mfos-auth` (Login). Keine neuen Pflichtvariablen (`DASHBOARD_USER`/`DASHBOARD_PASSWORD` gelten jetzt für die Anmeldeseite), optional `AUTH_SESSION_HOURS`, `AUTH_COOKIE_SECURE`. Beim Proxy bleibt alles wie es ist. Stack neu bauen («Pull and redeploy»), danach ist die Basic-Auth-Abfrage weg und `https://mfos.mfsquare.ch` zeigt die Anmeldeseite.

`MQTT_WEBSOCKETS=true`, `MQTT_DASH_USER`, `MQTT_DASH_PASSWORD` (mindestens 20 Zeichen, nur Buchstaben und Ziffern). Beim Proxy Host «Websockets Support» an. Die CSP (`deploy/web/Caddyfile`) erlaubt `wss://mfos.mfsquare.ch`. Nach Änderungen am Dashboard die Dateien auf den Server bringen und Strg+F5.

### Nachtrag 01.12.2026: LTE und Konsole im Dashboard

- **LTE per PPP gebaut** (nur Core 3.x, Umgebung `MFOS_Main_core3`), **nicht gebaut und nicht am Boot geprüft**. Reihenfolge: zuerst die Firmware auf Core 3.x bauen und Grundfunktionen prüfen, dann LTE (APN und PIN im Dashboard unter Einstellungen → Verbindung, «Nur LTE»). Details und Hardware-Risiken: `docs/verbindung-plan.md`.
- **Konsole im Dashboard** (Status): ersetzt die USB-Konsole bei LTE. Server: Mosquitto neu bauen/starten (neue Rechte für das Thema `console`). **Bestätigt (01.12.): Stack neu gebaut, die Konsole im Dashboard geht am Boot (Firmware `MFOS_Main`, Core 2.x).**
- **Build:** `MFOS_Main` (Core 2.x) baut mit der ganzen neuen Firmware (36,7 % Flash, 17,3 % RAM). `MFOS_Main_core3` ist **noch nicht gebaut**: die Python-Umgebung von PlatformIO (`penv`) war beschädigt (fehlendes `urllib3`), danach scheitert `pioarduino` beim Installieren der Python-Pakete. Besitzer macht das am 02.12. (Plan: `penv` reparieren oder neu anlegen lassen, dann `MFOS_Main_core3` bauen, Grundfunktionen prüfen, dann APN/PIN und LTE).
- **Login-Seite** (eigener Dienst `mfos-auth`) ist in Portainer bestätigt (Besitzer: «das geht», Sitzung 24 h).
- **Inbetriebnahme-Assistent auf dem Wasser** (geführte Testfahrten, daraus Parameter berechnen): besprochen, nicht gebaut. Das Ruder (Richtung, Mitte, Grenzen) ist laut Besitzer in Ordnung.

### Offener Fehler (01.12.2026, für den 02.12.): Antworten des Boots bei Einstellungsänderungen sind viel langsamer geworden

Der Besitzer meldet, dass das Boot nach der neuen Firmware (Konsole, LTE-Teile, Navigation) **deutlich langsamer auf Einstellungsänderungen aus dem Dashboard antwortet** (Quittung auf `setParams` und ähnliche Befehle). Vorher ging es schnell. **Ursache nicht untersucht.** Nachzusehen morgen, mit dieser Spur:
- Ein `setParams` speichert die ganze INI-Datei auf die SD-Karte (`saveSettings()`, Zwischendatei, Löschen, Umbenennen). Seit den neuen Teilen wächst die Datei (Parameter, Abgleich, `[home]`, `[counters]`, `[lte]`), und der Schreibvorgang läuft im `loop()`.
- Neu im `loop()`: Konsole (Tee mit Warteschlange), Verbrauchszähler, Navigation und ein häufigeres Speichern. Auch `getParams` wird vom Dashboard öfter geholt.
- Der Herzschlag `ping` (alle 2 s) und `console`-Befehle gehen durch dieselbe Schleife. Dazu passt: der SD-Zugriff ist langsam und blockiert die Schleife, bis er fertig ist.
- Messen: Zeit von «Senden» bis zur Quittung, mit und ohne SD-Karte, mit der Konsole offen und geschlossen. In der Firmware die Dauer von `saveSettings()` und der Schleife mit `millis()` protokollieren.
- Mögliche Abhilfe: Speichern nicht im Befehl abwarten, sondern erst quittieren und dann im Hintergrund schreiben, nur geänderte Werte schreiben, die SD-Zugriffe in einen eigenen Task legen.

### So geht es weiter (Reihenfolge)

1. **Start im Trockenen** (Propeller ab, GPS-Fix, im Fahrgebiet): Modus AUTO, Sollwerte in der Konsole (`watch 10`), Ruder dreht zum Wegpunkt, Stopp/NOT-AUS wirken.
2. **Draussen:** Kurs (Heading) gültig? Feldstärke, mit Motor. Dann erst Wasser.
3. **Wasser:** Ruderrichtung, Gas gegen Tempo (14 km/h prüfen), Reglerwerte, Verhalten beim Verlassen des Fahrgebiets, Return Home. Danach Temperaturschwellen der Pumpe.
4. **Noch zu bauen:** Fahrtenprotokoll auf der SD-Karte (CSV pro Fahrt, auslesbar über das Dashboard, siehe `docs/verbindung-plan.md`), `getMission` mit Punkten, Failsafe-Aktion «Return Home» statt Stopp, Testmodus und Tuning in der Firmware (Befehle antworten noch `unsupported`), LTE, Backend (Speicherung, Anmeldung mit Zweitfaktor), Login/Logout (Abschnitt 4), mehrere Boote.
5. **Aufräumen:** Firmware nie auf PlatformIO gebaut ausser durch den Besitzer. Bei Build-Fehlern die Meldung an die Sitzung geben.

### PC-Tests (kein ESP nötig)

`firmware/TESTS/vehicle_test` (Sicherheitsschicht), `nav_test` (Navigation), `settings_test` (INI, Parameter, Pumpe, Tempo-Filter). Aufrufe stehen in den READMEs.

## 1. Überblick

| Teil | Stand | Geprüft? |
|---|---|---|
| **Firmware** (`firmware/`) | Treiber für Sensoren, Antrieb, Ruder, Pumpe, Lichter, Fernsteuerung vorhanden. **Die Schnittstelle fehlt komplett** (kein LTE, WLAN, MQTT, scharf/NOT-AUS, Navigation, Failsafe). | Nie gebaut (kein PlatformIO) |
| **Dashboard** (`dashboard/`) | Als Mockup fertig (Live mit 3D-Szene auf swisstopo-Karte und Gelände, Fahrgebiet als Pflicht mit Rückweg und Umweg im Gebiet, Zustand bleibt nach dem Neuladen): Live, Mission, Kurse, Telemetrie, Einstellungen, Tuning, Tests, Replay, Status. Alle Werte sind **simuliert**. | Im Browser durchgeklickt, keine Konsolenfehler |
| **Server-Stack** (`deploy/`) | Mosquitto und passwortgeschützter Web-Server als Docker-Compose-Stack für Portainer, hinter einem Reverse Proxy auf einem anderen Server. In Portainer deployt, Fehler wurden anhand der Logs behoben (siehe 3). | Skripte, YAML, Passwortprüfungen, erzeugte Konfiguration geprüft. **Der Start nach dem letzten Fix ist noch nicht bestätigt.** |
| **Backend** (Speicherung, Aufzeichnung, Kurse, Befehle mit Verfallszeit, Anmeldung) | **Fehlt.** | – |
| **Schnittstelle** (`docs/schnittstelle.md`) | Vertrag als Entwurf 0.1. | – |

Stand des Stacks vor dieser Übergabe: Commit `c480eb2` («Stack: Init-Container entfernt, Datenordner einmal von Hand anlegen»). Mit `git log` sieht man, was seitdem dazukam.

## 2. Server: Aufbau und Entscheidungen

```
Internet ──TLS──▶ Reverse Proxy (Server 1) ──Klartext, nur LAN──▶ Stack (Server 2, Portainer)
                  Nginx Proxy Manager                              mfos-web :WEB_PORT, mfos-mosquitto :MQTT_PORT
                  mfos.mfsquare.ch
```

**Entschieden:**
- Transport **MQTT**, Broker **Mosquitto**, **kein ThingsBoard** (Gründe in `README.md`, «Offene Entscheidungen»).
- **TLS macht der Reverse Proxy**, der Stack hat keine Zertifikate, kein Let's Encrypt, keine eigene CA. Domain: `mfos.mfsquare.ch`.
- Der Proxy läuft auf einem **anderen Server** als der Stack. Es gibt kein gemeinsames Docker-Netz. Der Stack veröffentlicht `8080` und `1883` an der LAN-Adresse von Server 2 (`WEB_BIND`, `MQTT_BIND`, Pflicht), die Strecke Proxy → Server 2 ist **unverschlüsselt** und nur im LAN gedacht.
- **Host-Ports** sind per Variable einstellbar. In Portainer gesetzt: `WEB_PORT=3333`, `MQTT_PORT=1885`. Die Ports innerhalb der Container (8080, 1883, 9001) bleiben fest.
- **Alle dauerhaften Daten** liegen als Bind-Mount in `DATA_DIR` (Standard `/serverdata/server/mfos-dashboard`), **keine benannten Docker-Volumes**. Den Unterordner `mosquitto` legt man **einmal von Hand** an (Befehl in `deploy/README.md`, Abschnitt «Datenordner»). Es gibt keinen Init-Container.
- Bilder von `mosquitto` und `web` werden bei jedem Start oder Update **neu gebaut** (`pull_policy: build`, `build.pull: true`).
- Passwörter: mindestens 20 Zeichen, die Container starten sonst nicht. Erzeugen mit `deploy/tools/gen-secrets.sh` oder `.ps1`.
- Der MQTT-Benutzername des Boots ist in Portainer `mfos` (Topics `mfos/mfos/…`). Das funktioniert. Hübscher wäre eine Kennung wie `boot-1`.
- Konkrete Werte (LAN-Adresse, Passwörter) stehen bewusst **nicht** im Repository, sondern nur in den Portainer-Variablen.

**Empfohlene Einstellungen im Proxy** (Nginx Proxy Manager):
- Proxy Host `mfos.mfsquare.ch`: Schema `http`, Weiterleiten an die LAN-Adresse von Server 2, Port `WEB_PORT`.
- **Keine Access List** (der Web-Server hat Basic Auth, zwei Schichten blockieren sich).
- Cache Assets **aus**. Gängige Exploits blockieren **an**. Websockets Support **aus, bis nötig** (Weg B oder späteres Backend).
- SSL: neues Zertifikat, Erzwinge SSL, HTTP/2, HSTS (auch Sub-domains) an, DNS Challenge aus. Port 80 muss für Let's Encrypt erreichbar sein.
- Verwaltungsoberfläche des Proxys (Port 81) nicht öffentlich.
- Firewall auf Server 2: `WEB_PORT` und `MQTT_PORT` nur für die Adresse des Proxys. Am Router nie weiterleiten.

## 3. Was beim ersten Deploy passiert ist (und gelernt wurde)

| Problem im Log | Ursache (meine Konfiguration) | Behoben in |
|---|---|---|
| `mfos-mosquitto`: «Address in use», Neustart-Schleife | `max_connections` stand **vor** dem ersten `listener`. Mosquitto legte einen zusätzlichen Standard-Listener auf 1883 an. | `d065dcc` |
| `mfos-web`: `mkdir /config/caddy: permission denied` | Die tmpfs-Verzeichnisse gehörten root, der Container läuft als 10001. | `fb887fb` |
| `mfos-web`: «HTTP/2 skipped» | Nur Warnungen, kein TLS im Container. | `fb887fb` |
| Altes Image blieb nach dem Fix im Einsatz | Portainer baute nicht neu. | `ae28a2a` (`pull_policy: build`) |
| Zusätzlicher gestoppter Container `mfos-init` | Einmal-Job zum Anlegen des Datenordners. | `c480eb2` (entfernt) |

Aus dem Log ersichtlich: Die Passwortprüfung greift, der Datenordner wird beschrieben («Restored 0 …»), und der Web-Server läuft (`serving initial configuration`). Regeln daraus stehen in `CLAUDE.md` (Abschnitt «Server»).

## 4. Login-Bildschirm und Logout-Knopf (gebaut am 01.12.2026, noch nicht in Portainer geprüft)

**Entscheidung (01.12.):** Option **E**, ein **eigener kleiner Login-Dienst** (`deploy/auth/`, nur Python-Standardbibliothek) statt Authelia oder Backend. Ohne Zweitfaktor (Besitzer: «nur Login ohne 2 Faktor»). Eigene Anmeldeseite im Stil des Dashboards mit dem Schiff-Logo und dem Sonnenuntergang als Hintergrund (`deploy/auth/static/background.jpg`, vom Besitzer), Sitzung als Cookie (`HttpOnly`, `Secure`, `SameSite=Strict`, 12 h), echtes Abmelden (Knopf «Abmelden» in der Kopfleiste, nur sichtbar hinter dem Login), Sperre nach 5 Fehlversuchen je Adresse (30 insgesamt) für 15 Minuten, offener Redirect und fremde Logout-Aufrufe gesperrt. **Am PC getestet** (curl und Browser: Anmelden, falsch, Sperre, Abmelden, Weiterleitung, Hell und Dunkel, Handy). **Nicht geprüft:** das Zusammenspiel mit Caddy (`forward_auth`) und Docker, das zeigt erst Portainer. **Offen:** Zweitfaktor, mehrere Benutzer, Sitzungen überleben keinen Neustart des Dienstes.

Der folgende Text ist die **ursprüngliche Abwägung vom 28.11.** (Basic Auth war damals der Stand).

**Frage des Besitzers:** Gibt es keinen echten Login-Bildschirm? Und es braucht einen Logout-Knopf.

**Stand heute:** Das Dashboard ist mit **HTTP Basic Auth** (Caddy) geschützt. Der Browser zeigt dafür ein **eingebautes Passwortfenster**, keine eigene Seite. Das hat Grenzen, die sich mit Basic Auth **nicht** beheben lassen:
- **Kein gestalteter Login-Bildschirm.** Das Fenster gehört dem Browser.
- **Kein echtes Abmelden.** Der Browser merkt sich die Zugangsdaten, bis er geschlossen wird. Der Server kann sie nicht zuverlässig löschen.
- Kein Zweitfaktor, keine Sperre nach Fehlversuchen (schon in `deploy/README.md` unter «Grenzen» genannt).

**Optionen:**

| Option | Login-Seite | Logout | Aufwand und Risiko |
|---|---|---|---|
| **A. Notbehelf:** Seite `/logout`, die 401 liefert | nein | unzuverlässig (Chrome und Firefox verhalten sich verschieden) | klein, aber schlechte Lösung |
| **B. Caddy-Plugin** (z. B. `caddy-security`) | ja, mit Sitzung | ja, auch Zweitfaktor möglich | Caddy muss selbst gebaut werden (nicht mehr das offizielle Bild), mehr Pflege |
| **C. Authelia** (eigener Login-Dienst vor Caddy, `forward_auth`) | ja | ja, mit Zweitfaktor und Sperre | ein weiterer Container, eigene Geheimnisse (Sitzungs-, Verschlüsselungsschlüssel), Datenbank |
| **D. Login im geplanten Backend** | ja, eigene Seite im Stil des Dashboards | ja, Knopf in der Leiste | Das Backend wird ohnehin gebraucht (Aufzeichnung, Kurse, Befehle). Mehr Bauaufwand, dafür alles an einer Stelle. |

**Empfehlung:** **D**, weil das Backend kommt und die Anmeldung dann mit Benutzern, Sitzung, Sperre nach Fehlversuchen und Zweitfaktor an einer Stelle liegt. Bis dahin bleibt Basic Auth (mit langem Zufallspasswort). Wer schnell eine echte Login-Seite will, nimmt **C**. **A** nur, wenn der Knopf sofort sein soll und die Schwäche bekannt ist.

**Anforderungen, egal welche Option** (für morgen):
- Sitzungs-Cookie mit `HttpOnly`, `Secure`, `SameSite=Strict`. «Secure» heisst: Der Proxy muss `X-Forwarded-Proto` durchreichen, und der Web-Server muss dem Proxy vertrauen.
- Abmelden macht die Sitzung **auf dem Server** ungültig, nicht nur im Browser.
- Sperre nach mehreren Fehlversuchen, kein Hinweis, ob Benutzer oder Passwort falsch war.
- Schutz vor Seitenfälschung (CSRF-Token oder `SameSite`).
- WebSocket-Verbindungen (spätere Live-Daten) brauchen dieselbe Anmeldung.
- Die Basic Auth entfällt dann, sonst gibt es zwei Abfragen. Die Access List des Proxys bleibt aus.
- Der Logout-Knopf kommt in die Leiste oben (neben Hell/Dunkel, Einheit). Im Mockup ohne Funktion, er braucht die echte Anmeldung.
- Die Anmeldeseite braucht keine Fremd-Skripte (die Content-Security-Policy in `deploy/web/Caddyfile` gilt weiter).

**Zu entscheiden morgen:** Welche Option (A bis D), und ob das Backend vorgezogen wird.

## 5. Offene Punkte, nach Wichtigkeit

1. **Deploy bestätigen.** In Portainer *Pull and redeploy*, dann prüfen (Liste in Abschnitt 6).
2. **MQTT-Verschlüsselung klären (Weg A oder B).** Weg A: Stream im Proxy mit TLS auf 8883 (geht nur, wenn dein Proxy Streams mit Zertifikat kann). Weg B: MQTT über WebSocket (`MQTT_WEBSOCKETS=true`, `wss://mfos.mfsquare.ch/mqtt`, setzt in der Firmware einen MQTT-Client mit WebSocket voraus). **Ohne eines von beiden darf das Boot nicht übers Internet verbinden**, sonst gehen Passwörter im Klartext.
3. **Login-Bildschirm und Logout** (Abschnitt 4).
4. **Backend:** Zeitreihen und Fahrten speichern, Kurse, Befehle mit Verfallszeit, Benutzer, Anbindung des Dashboards (WebSocket oder REST). Erst dann sollte das Dashboard mit echten Daten betrieben werden.
5. **Firmware:** Vollständige Arbeitsliste mit Status: `docs/firmware-aufgaben.md`.
   - UART-Konflikt lösen (USB, GPS, SBUS, LTE-Modem brauchen vier, der ESP32 hat drei).
   - Zuerst einen Build prüfen (`pio run -d firmware -e MFOS_Main`).
   - Dann MQTT über TLS mit Zertifikatsprüfung, Uhrzeit vor dem Verbinden, Befehle und Quittungen, scharf/NOT-AUS, Failsafe, Navigation.
   - Details und bekannte Auffälligkeiten: `firmware/README.md`.
6. **Dashboard:** Der Missionsplaner ist fertig (Abschnitte, Muster, Vorlagen, Sperrflächen, Vorschau). Offen: Zeitplan und mehrere Boote (brauchen das Backend). `js/state.js` durch die echte Datenquelle ersetzen (Anleitung in `dashboard/README.md`). Aufzeichnung auf den Server verlegen.
7. **Härtung später:** Zweitfaktor oder VPN fürs Dashboard, Bibliotheken selbst ausliefern (statt cdnjs), Zertifikat je Boot (mTLS), mehrere Boote.
8. **Seite «Tuning» für alle Regler (neu, 28.11.).** Zuerst klären, welche Regler das Boot braucht. Entwurf der Reglerliste (vier Regler eingeplant: Tempo, Kurs, Gierrate, Bahn; Kühlpumpe bleibt Ein/Aus) und die offenen Fragen dazu: `docs/regler.md`. **Erledigt:** Schnittstelle (`docs/schnittstelle.md` 6a) und Seite als Mockup (Sprungtests laufen gegen ein Platzhalter-Boot, im Browser geprüft: Senden mit Quittung, Grenzenprüfung, Abbruch bei NOT-AUS/Entschärfen/Seite verlassen, m/s, Handy). Tuning-Modus `TUNE` mit eigenem Scharfschalten nur auf der Seite; Checkliste vor jedem Scharfschalten (`docs/schnittstelle.md` 8a). **Offen:** die Hardwarefragen in `docs/regler.md` Abschnitt 5 und die Prüfungen/Aufgaben in 5a (Kompass bei Motorstrom, GPS-Rate des M8N auf 5 bis 10 Hz, Gyro-Achse), die echte Firmware (Regler, `setTune`, Tuning-Telemetrie) und das Messen der Kennlinie Gas → Tempo.
9. **Weitere Punkte der Schnittstelle:** `docs/schnittstelle.md`, Abschnitt 13 (Vollgas-Geschwindigkeit messen, kritischer Akku, «Position halten» streichen, Datenmenge bei 100 ms).

## 6. So geht es morgen weiter

**Prüfliste nach dem Deploy** (Werte durch deine ersetzen):
- In Portainer stehen `mfos-mosquitto` und `mfos-web` auf **healthy**. Der alte Container `mfos-init` ist gelöscht.
- Datenordner angelegt (einmal): `sudo mkdir -p /serverdata/server/mfos-dashboard/mosquitto && sudo chown 1883:1883 /serverdata/server/mfos-dashboard/mosquitto && sudo chmod 700 /serverdata/server/mfos-dashboard/mosquitto`.
- `curl -s -o /dev/null -w "%{http_code}\n" http://<LAN-ADRESSE>:3333/` liefert **401**, mit `-u admin:PASSWORT` **200**.
- MQTT im Container: `docker exec mfos-mosquitto mosquitto_pub -h 127.0.0.1 -p 1883 -u mfos -P '<BOOT-PASSWORT>' -t mfos/mfos/telemetry -m '{"t":0}'` ohne Fehler.
- `https://mfos.mfsquare.ch` fragt nach Benutzer und Passwort.
- Von aussen darf auf `WEB_PORT` und `MQTT_PORT` nichts antworten.

**Mitbringen, wenn etwas nicht klappt:** das Log des betroffenen Containers (`mfos-mosquitto` oder `mfos-web`).

**Für die Entscheidungen:** ob dein Proxy Streams mit Zertifikat kann (Weg A), und welche MQTT-Bibliothek die Firmware nutzen soll (davon hängt Weg B ab).

**Arbeitsweise:** Es wird nur committet und gepusht, wenn der Besitzer es sagt. Regeln und Konventionen: `CLAUDE.md`.

## 7. Wichtige Dateien

| Datei | Wofür |
|---|---|
| `README.md` | Überblick, Hardware, Stand, offene Entscheidungen |
| `CLAUDE.md` | Arbeitsregeln für Claude Code, Konventionen, Sicherheitsregeln |
| `docs/schnittstelle.md` | Vertrag Boot ↔ Dashboard (einzige Quelle der Wahrheit) |
| `docs/regler.md` | Entwurf: welche Regler das Boot braucht, Grundlage für die Seite «Tuning» |
| `docs/firmware-aufgaben.md` | Sammelliste: was die Firmware können muss, mit Status |
| `docs/dashboard-3d-und-planer.md` | Technik der 3D-Szene, der Karte und des Missionsplaners |
| `deploy/README.md` | Server einrichten, Variablen, Proxy, Sicherheitsmodell, Betrieb |
| `deploy/docker-compose.yml`, `deploy/.env.example` | der Stack und seine Einstellungen |
| `firmware/README.md` | Firmware: Aufbau, was fehlt, Auffälligkeiten |
| `dashboard/README.md` | Dashboard: Ansichten, Weg zum echten Boot |
