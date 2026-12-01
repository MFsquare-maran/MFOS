# Plan: Einstellungen, SD-Karte, WLAN, Dashboard-Anbindung (Stand 30.11.)

Ziel des Besitzers: erst alles fertig einbauen, **die Regler-Tests auf dem Wasser ganz am Schluss**, vorher **Trockentests** (Verbindung, Einstellungen vom Dashboard speichern). LTE (kostet Geld) nur, wenn das Dashboard es ausdrücklich befiehlt.

## Gebaut (nicht auf dem ESP gebaut, nicht am Boot geprüft)

| Teil | Wo | Prüfung |
|---|---|---|
| INI lesen/schreiben (reine Logik) | `firmware/firmware/lib/Settings/IniFile.*` | PC-Test `firmware/TESTS/settings_test` |
| Parameter mit Standard und Grenzen, Pumpen-Hysterese | `lib/Settings/Params.*` | PC-Test (27 Prüfungen bestanden) |
| SD-Karte (Pins MISO 2, MOSI 15, SCLK 14, CS 13), atomares Speichern | `lib/Settings/SdStore.*`, `include/pins.h` | nicht gebaut |
| Einbau in die Hauptfirmware: laden beim Start, Sensor-Abgleich aus der INI, Pumpe nach Temperatur, Konsole `params`, `set <name> <wert>`, `save` | `src/MAIN/main.cpp` | nicht gebaut |
| Vorlage der Datei | `firmware/firmware/config.example.ini` (nur Platzhalter) | – |

**Pumpe:** Modus `auto` schaltet mit Hysterese nach der NTC-Temperatur (Standard ein ab 40 °C, aus unter 33 °C, beide im Dashboard änderbar, Abstand mindestens 2 °C). Die Temperaturen sind **Annahmen**, nicht gemessen. Ist der Fühler ungültig, läuft die Pumpe wie bisher mit dem Motor plus 15 s Nachlauf (sicherer Ersatz). Beim Start im Wasser ohne Last bleibt sie nun aus, bis es warm wird.

**SD-Karte:** brauchbar. GPIO 2, 13, 14, 15 sind in `pins.h` frei. GPIO 2 und 15 sind Strapping-Pins (nichts anderes daran anschliessen, Karte beim Flashen eingesteckt lassen ist üblich, bei Startproblemen herausnehmen). Karte FAT32, höchstens 32 GB. **Das WLAN-Passwort liegt im Klartext auf der Karte** (wer die Karte hat, hat das Passwort); es wird nie angezeigt, protokolliert oder zurückgesendet.

## Stand 30.11. abends

- **WLAN und NTP: am Boot bestätigt** (verbunden, Uhrzeit stimmt).
- **MQTT: entschieden Weg B** (`wss://mfos.mfsquare.ch:443/mqtt`, kein neues Loch im Router; im Stack `MQTT_WEBSOCKETS=true`). Firmware: `lib/MqttLink` (ESP-IDF-MQTT-Client, Wurzelzertifikat ISRG Root X1 fest eingebaut, Hostname-Prüfung an), Status/Last Will, Telemetrie, Ereignisse, Quittungen. Befehle über das Netz heute: `ping`, `setParams`, `setNetMode` (auto/wifi), `setWifi` (erst nach erfolgreicher Verbindung auf die Karte), `forgetWifi`, `stop`, `estop`, `disarm`. Alles andere antwortet `unsupported`. **Nicht gebaut, nicht am Boot geprüft.** Die Verbindung wird der Sicherheitsschicht noch nicht gemeldet (`linkUp` bleibt false), damit die Fernsteuerung im Werkstattmodus weiter geht.

- **Dashboard «Echte Daten»** (`dashboard/js/live.js`, nur mit einer Attrappe des MQTT-Clients im Browser geprüft, nicht gegen den echten Server): Telemetrie in den Zustand, Quittungen, `getParams` beim Verbinden, `setParams` aus Einstellungen. Server: optionaler Dashboard-Benutzer (`MQTT_DASH_USER`/`MQTT_DASH_PASSWORD`, ACL: lesen `mfos/+/telemetry|status|event|ack|tune`, schreiben `mfos/+/cmd`), CSP erlaubt `wss://mfos.mfsquare.ch`. **Stack in Portainer neu starten, nachdem die Variablen gesetzt sind.**

- **Echtbetrieb zeigt Unbekanntes als «–»** (Licht, LTE-Daten, Mission, Home-Entfernung, Verbrauch/Restlaufzeit solange das Boot `bat_mah` nicht sendet, Gas/Ruder solange `cmd_*` fehlt). Akku-Prozent aus `battEmpty`/`battFull`, im Dashboard mit Voreinstellung 3S bis 6S LiPo setzbar und im Boot gespeichert.

## Stand 30.11. nachts: Fahrgebiet, Kurse, Navigation, Aktoren (alles ungebaut/ungetestet am Boot)

Firmware (`lib/Nav`, `lib/Vehicle`, `src/MAIN/main.cpp`) und Dashboard (`js/live.js`) können jetzt: Fahrgebiet setzen/lesen, Home, Kurse (Stücke zu 50 Punkten, auf der SD-Karte), Start, Return Home, Manuell Soft, Wegpunkt springen, Licht, Pumpe (auto/ein/aus, Drehzahl 70 bis 100 %), Verbrauchszähler (mAh/Wh, alle 5 Minuten gesichert). Geprüft: PC-Tests der Logik, Dashboard mit Attrappe. **Offen/Annahmen:** siehe `docs/firmware-aufgaben.md` (Navigation). Reihenfolge der Tests am Boot: Fahrgebiet senden und nach Neustart zurücklesen, Kurs senden, Home setzen, Licht und Pumpe, `arm` (muss mit Fahrgebiet klappen), Start im Trockenen (Motor ohne Last: Sollwerte in der Konsole beobachten), erst dann Wasser.

## Stand 01.12.2026: LTE (PPP) und Konsole im Dashboard (gebaut, nicht am Boot geprüft)

- **Entschieden:** LTE über **PPP** mit **Arduino-Core 3.x** (neue PlatformIO-Umgebung `MFOS_Main_core3`, die Umgebung `MFOS_Main` mit Core 2.x bleibt). **Die Firmware wurde auf Core 3.x noch nie gebaut.** Ablauf: zuerst `MFOS_Main_core3` bauen und die Grundfunktionen prüfen (Start, Servo, Motor ohne Last, WLAN, MQTT), erst dann LTE.
- **Gebaut:** `firmware/firmware/lib/Lte/LteLink` (Modem einschalten, PPP in eigenem Task, UART0 fürs Modem), Umschalten per `setNetMode lte`, `setLte` (APN, PIN), LTE-Datenzähler (Schätzung, 25 % Zuschlag, auf der SD-Karte), Telemetrie `link`, `lte_dbm`, `lte_operator`, `data_lte_mb_*`, Ereignis `net_switch`. Konsole am Boot: `lte`, `lte apn`, `lte pin`, `lte on`, `lte off`.
- **Konsole im Dashboard** (Status → «Konsole des Boots»): das Boot schneidet die Ausgabe auf Anforderung mit und sendet sie auf `mfos/<id>/console`. Funktioniert über WLAN und LTE. Nur Anzeigen und harmlose Einstellungen, nie Zugangsdaten oder Fahrbefehle. **Server:** Der Broker braucht dafür die neuen Rechte (Boot schreibt `console`, Dashboard liest es): **Stack neu bauen und `mfos-mosquitto` neu starten.**
- **USB-Flashen geht weiter**: Der Bootloader des ESP32 nutzt feste Pins, die Umlegung von UART0 gilt nur zur Laufzeit.
- **Hardware-Risiken (aus den LilyGO-Unterlagen, am Boot NICHT geprüft):** Auf dem LilyGO-Board teilen sich **GPIO5** (bei uns PCA_OE, am Modem RESET), **GPIO25** (bei uns ESC-PWM, am Modem DTR) und **GPIO33** (bei uns SCL von I2C Bus 2, am Modem RING) ihre Leitung mit dem Modem. Das Modem bleibt nur in Betrieb, solange GPIO5 LOW ist (Ausgaben frei). Der Ruhemodus des Modems ist standardmässig aus. Pulst die RING-Leitung bei Meldungen, kann Bus 2 (Lichter, Pumpe, Strommessung) gestört werden. Beim ersten LTE-Test darauf achten: Fehler am I2C-Bus, flackernde Lichter, Modem-Neustarts.
- **Was ich von dir für den Test brauche:** APN deiner SIM-Karte und ob sie eine PIN hat.

## Noch zu bauen, in dieser Reihenfolge

1. **Firmware: WLAN** (Station) aus `[wifi]` der INI, Standard `net.mode = wifi`. Kein LTE-Code, solange nicht befohlen.
2. **Firmware: Uhrzeit** (NTP über WLAN), damit die TLS-Prüfung und der Befehlsverfall gehen.
3. **Firmware: MQTT über TLS** mit festgelegtem Wurzelzertifikat (Grundregel 7, nie ohne Prüfung), Topics und Quittungen nach `docs/schnittstelle.md`, Last Will. Befehle `setParams`, `setWifi`, `setNetMode`, `arm` usw. gehen durch `Vehicle` (`linkUp`, `utcMs` setzen, `MFOS_WORKSHOP_MANUAL` auf 0).
4. **Dashboard: Echte Daten** über einen MQTT-Browser-Client (WebSocket `wss://…/mqtt`, Bibliothek lokal in `dashboard/vendor/`, CSP in `deploy/web/Caddyfile` nachziehen, Broker-Zugang für das Dashboard mit eigenem Benutzer und nur Lesen von Telemetrie/Status und Schreiben von `cmd`). Das Dashboard bekommt nie die Zugangsdaten des Boots. Offen: ob das als Übergang reicht oder gleich das Backend (Anmeldung mit Zweitfaktor) gebaut wird.
5. **Dashboard: Einstellungen → Allgemein** mit allen Parametern (Tabelle `PARAM_DEFS`), Speichern ans Boot (`setParams`), Anzeige von Quittung und «auf SD gespeichert». Verbindung: WLAN-Zugang eintragen (Passwort nur schreibend), Netzart wählen, **LTE nur mit Rückfrage**.
6. **LTE** (A7670E): zuletzt. **Entschieden (30.11.):** Der ESP32 hat nur 3 UARTs (USB, GPS, SBUS), umstecken geht nicht mehr. Solange LTE läuft, wird UART0 (USB-Ausgabe) auf die Modem-Pins 26/27 gelegt (`Serial.end()`, dann `Serial.begin(baud, SERIAL_8N1, LTE_RX_PIN, LTE_TX_PIN)`). Dann gibt es **keine USB-Ausgabe und keine Konsole**, solange LTE aktiv ist; beim Wechsel zurück auf WLAN kommt sie wieder. Das Flashen bleibt möglich (Bootloader). Ungeprüft: ob das Umlegen am echten Board sauber geht. Ohne SIM nicht prüfbar.

## Kurse und Protokoll auf der SD-Karte (Wunsch des Besitzers, 30.11., noch nicht gebaut)

- **Kurse:** Jeder vom Dashboard gesendete Kurs (`setMission`, Wegpunkte mit Abschnittswerten) wird als eigene Datei `/kurse/<name>.json` abgelegt, über eine Zwischendatei (kein halbes Schreiben). Das Boot behält so seine Kurse auch ohne Dashboard. Neue Befehle (noch in `docs/schnittstelle.md` zu beschreiben): `listMissions` (Namen, Punktzahl, Datum), `loadMission <name>`, `deleteMission <name>`. Das Fahrgebiet wird mit dem Kurs gespeichert und beim Laden neu geprüft. Ohne gültiges Fahrgebiet kein Scharfschalten, auch nicht mit einem geladenen Kurs.
- **Protokoll:** Pro Fahrt eine Datei `/log/<Datum-Zeit>.csv` (Zeit, Lage, Tempo, Kurs, Akku, Temperaturen, Modus, Gas, Ruder), Takt 1 Hz, nur anhängen, alle paar Sekunden schreiben. Braucht eine gültige Uhrzeit (NTP oder GPS), sonst Zähler im Namen. Auslesen: Dashboard holt Liste und Stücke über MQTT (`listLogs`, `fetchLog` in Stücken, ähnlich wie `tuneFetch`), oder die Karte am PC. Das Dashboard hat für das Replay schon ein Format (Fahrten); Spalten daran angleichen.
- **Grenzen:** FAT32, Dateinamen nur gewaschene Zeichen (keine Pfade, nie `..`), Zahl der Dateien und Gesamtgrösse begrenzen (älteste Protokolle löschen, wenn die Karte voll ist). Kein WLAN-Passwort in Kurs- oder Protokolldateien.

## Trockentests (mit dem Besitzer, ohne Wasser)

- SD-Karte erkannt, `/mfos.ini` wird angelegt, `set pumpOn 45`, `save`, Neustart: Wert bleibt.
- WLAN verbindet, Uhrzeit stimmt, MQTT meldet `online`.
- Dashboard zeigt echte Telemetrie, Einstellung ändern → Quittung → nach Neustart noch da.
- Befehle verfallen, NOT-AUS wirkt, Verbindungsverlust entschärft.

## Am Schluss (Wasser)

Regler (Tempo, Kurs, Gierrate, Bahn), Geschwindigkeit bei Vollgas, Kurs mit laufendem Motor, Temperaturschwellen der Pumpe prüfen.
