# Dashboard: 3D-Szene, Karte und Missionsplaner (Technik)

**Stand: 28.11.2026.** Diese Datei erklärt, **wie** die beiden grossen Teile des Dashboards gebaut sind und worauf man beim Ändern achten muss. Was sie anzeigen sollen, steht in `CLAUDE.md` und `dashboard/README.md`, der Vertrag mit dem Boot in `docs/schnittstelle.md`. Alles hier gilt für die **Simulation**; mit dem echten Boot ändert sich nur die Datenquelle (`js/state.js`).

## 1. Dateien und Ladereihenfolge

Am Ende von `dashboard/index.html`, jedes Skript mit `?v=N`. **Bei jeder Änderung an JS oder CSS alle `?v=` erhöhen**, sonst läuft im Browser alter Code (der Server schickt kein `no-cache`).

`tune-defs.js`, `state.js`, `fence.js`, `ui.js`, `courses.js`, `recorder.js`, `map.js`, `view-live.js`, `view-details.js`, `view-boat.js`, `plan.js`, `view-mission.js`, `view-plan.js`, `view-fence.js`, `tune-sim.js`, `view-tuning.js`, `view-tests.js`, `view-courses.js`, `view-energy.js`, `view-control.js`, `view-replay.js`, `view-status.js`, `app.js`.

Regel: Abhängigkeiten nur nach unten, nie beim Laden auf später geladene Dateien (erst zur Laufzeit).

## 2. 3D-Szene (`js/view-boat.js`)

### Welt
- Feste Welt in **Metern**, Ursprung = Home, **+Z Norden, +X Westen, +Y oben** (`toWorld`). Das Boot (`boatW`) fährt und dreht sich darin, weich nachgeführt.
- **Koppelnavigation:** Die Position kommt nur einmal pro Sekunde. Dazwischen rechnet die Ansicht mit Tempo und Kurs weiter (`sampleLat/sampleT`), sonst ruckelt es im Sekundentakt.
- Modell: `assets/boat.glb`, Teile werden nach ihrem Inventor-Namen gefunden (`PARTS`). Bojen: `assets/buoy.glb`. Wie die Modelle entstehen: `tools/optimize-model/README.md`.

### Karte als Boden
- Kacheln liegen als **Gitter mit 16×16 Feldern** 8 cm über y = 0, drei Zoomstufen um den Blickpunkt (fein, −2, −5), damit es keine Lücken gibt (`updateTiles`, `getTile`).
- Quellen: swisstopo-Kacheln (`wmts.geo.admin.ch`: Luftbild `swissimage`, `pixelkarte-farbe`, `pixelkarte-grau`) und **Höhenkacheln** von AWS (Terrarium, `s3.amazonaws.com`, höchstens Stufe 15). Höhe in m über Meer = `R·256 + G + B/256 − 32768`. Null ist die Höhe am Home-Punkt; was weniger als 0,4 m darüber liegt, bleibt flach (See).
- Gewählter Kartentyp steht in `localStorage` (`mfos-mapkind`). Ausserhalb der Schweiz sind die swisstopo-Kacheln leer; fehlgeschlagene Kacheln werden höchstens 3-mal neu geladen.
- **Darstellungsreihenfolge ist heikel** und war die Quelle vieler Fehler:
  - Himmel: `renderOrder` −100, undurchsichtig, schreibt keine Tiefe.
  - Kacheln: undurchsichtig, `renderOrder = Zoomstufe − 30`, **ohne Tiefe zu schreiben und ohne Tiefenversatz**. So überdeckt eine grobe Stufe mit anderer Höhe das Boot nie.
  - Danach Boot, Bojen, Linien (Bänder `renderOrder` 4 bis 6), Pins als HTML-Elemente.
- Nahebene der Kamera wächst mit der Entfernung (`dd · 0,006`), sonst wird die Tiefe ungenau. Boot und Bojen werden mit der Entfernung minimal angehoben (`dB · 0,0007`, höchstens 60 cm).

### Wasser
- Ein Gitter, das der Kamera folgt (`waterMesh`). **Von oben wird es verworfen** (`if (above) discard`), die Karte ist der Boden. Nur **unter** dem Wasserspiegel (Ansicht «Unten», Kamera tiefer als `waterY`) sieht man Wasser-Unterseite und Seegrund, dann sind die Kacheln aus.
- `waterY` folgt der Höhe der Karte unter dem Boot (`groundH`, feinste geladene Kachel). Das Boot steht 2 cm darüber, mit Kontaktschatten (`boatShadow`).
- Falle: Im Wasser-Shader muss `vWorld.y = w0.y + h` gelten, sonst wirkt `waterMesh.position.y` nicht.

### Karte, Pins und Linien
- Ab etwa 25 m Höhe (`mapAmt`) schalten Bojen und Lichter ab, dafür kommen nummerierte Pins (`.wp-pin.map3d`), eine gestrichelte Linie und Ankunftskreise mit echtem Radius (`updateMapStyle`). Das sieht aus wie der Missionsplaner.
- Bojen sind immer gleich gross (Massstab 1), egal wie weit weg.
- **Fahrgebiet und Sperrflächen:** rote Linie plus niedrige Wand, orange Linien für Sperrflächen. Umweg und Rückweg im Gebiet als Linie zum nächsten Punkt (`legRoute`, `rthRoute`).

### CAD-Eigenheiten
- `MFOS_1.1_d`: Die eine Bordwand ist im CAD schwarz statt blau. Nach dem Laden wird sie blau eingefärbt, schwarze Flächen ohne Dicke werden in der Tiefe nach hinten geschoben (Suche `CAD-Farbfehler`). Besser im Inventor-Modell korrigieren.

### Prüfen
- `MFOS.boat3d.parts()` gibt Szene, Kamera, Renderer, Kontrollen und Listen für die Konsole. Kamera von Hand setzen: erst `controls.dispatchEvent({type:'start'})`, sonst setzt `placeCamera` sie wieder zurück.
- Pixel prüfen: `renderer.render` und sofort `gl.readPixels`, sonst ist der Zeichenpuffer leer.
- Nach Änderungen mehrere Fenstergrössen ansehen (1920×1080, 1366×768, 1024×768, 768×1024, 375×812, 812×375).

## 3. Missionsplaner

### Datenmodell
Ein Kurs ist eine Liste von Wegpunkten: `{lat, lon}` oder `{home:true}`, dazu optional die **Einstellungen für den Abschnitt zu diesem Punkt**: `speed` (km/h), `radius` (m), `hold` (s warten), `light` (0–5). Ein Kurs speichert zusätzlich sein Home (`course.home`). `M.resolveWps` löst `{home:true}` auf und **behält die Einstellungen**. Höchstens 500 Punkte.

### Module
| Datei | Aufgabe |
|---|---|
| `plan.js` | Rechenkern ohne DOM (`M.plan`): Schätzung, Muster, Vorlagen, Werkzeuge |
| `fence.js` | Fahrgebiet und Sperrflächen: gültig?, im Gebiet?, kürzester Weg (`M.fence`) |
| `view-mission.js` | Liste, Karte, Verlauf (Rückgängig), Senden, Ablauf; Schnittstelle `M.planner` |
| `view-plan.js` | Vorlagen, Suchgebiet mit Muster, Vorschau; `M.setPick`, `M.editRing` |
| `view-fence.js` | Fahrgebiet und Sperrflächen zeichnen und senden |

Gemeinsames auf der Karte: `M.setPick(owner, fn)` erlaubt **einen** Klick-Modus gleichzeitig (Wegpunkt, Fahrgebiet, Suchgebiet); wechselt er, bekommt der alte das Ereignis `pickoff`. `M.editRing` zeichnet ein Polygon mit ziehbaren Punkten, Doppelklick löscht, kleiner Punkt auf der Linie fügt ein. Der Entwurf wird bei jeder Änderung in `localStorage` gespeichert (`mfos-planner`, Fahrgebiet `mfos-fencedraft`, Suchgebiet `mfos-pattern`).

### Schätzung (`M.plan.estimate`)
- Tempo je Abschnitt: `min(speed oder cruiseSpeed, maxThrottle/100 · 14)`. **14 km/h bei 100 % Gas ist nicht gemessen.**
- Strom: `0,9 A + 0,25 A (Licht) + (km/h/14)^1,6 · 14 A`, das gleiche Modell wie die Simulation. Warten kostet 0,9 A.
- Führt eine Gerade aus dem Fahrgebiet, zählt der **Umweg** im Gebiet (`M.fence.route`).
- Akku-Prüfung (`M.plan.battery`): frei ≥ Kurs (alle Runden) + Rückweg + Reserve (`reserve` %) → grün; ≥ ohne Reserve → gelb; sonst rot. Das steht in der Checkliste vor dem Scharfschalten.

### Fahrgebiet und Sperrflächen (`fence.js`)
- Lokale Meter um den ersten Punkt. Gültig: 3 bis 100 Punkte, keine Selbstüberschneidung, ≥ 100 m², Home drin; Sperrflächen: höchstens 5, je 3 bis 24 Punkte, ganz im Gebiet, Home nicht darin.
- **Kürzester Weg:** Sichtbarkeitsgraph. Knoten sind Start, Ziel und die um 6 m versetzten Ecken des Randes und der Sperrflächen (auf der Seite, die erlaubt ist); eine Kante gilt, wenn alle Stichproben (alle 4 m) im erlaubten Gebiet liegen und mindestens 2,7 m vom Rand entfernt sind. Dijkstra. Dauer im Browser unter 100 ms.
- Das Boot (Simulation) nutzt es für Return Home und für **Umwege** zum nächsten Wegpunkt (`detour` in `state.js`).

### Muster (`M.plan.survey`)
- **Bahnen:** Das Gebiet wird in Bahnrichtung gedreht (`angle`, 0 = Nord, im Uhrzeigersinn; leer = längste Kante). Je Bahn Schnittpunkte mit dem Rand, Randabstand abgezogen, dann am erlaubten Gebiet abgeschnitten (Raster `allowedMask`, O(1) je Abfrage). Bahnen hin und her (Boustrophedon). Ist der Bahnabstand kleiner als der doppelte **Wendekreis**, wird jede n-te Bahn gefahren, sonst reicht der Kreis nicht (das ESC fährt nur vorwärts). **Wendekreis nicht gemessen.**
- **Schnecke:** Abstandsfeld zum Rand (Distanztransformation), Höhenlinien alle `spacing` Meter (Marching Squares), je Stufe die grösste Schleife, alle im Uhrzeigersinn, jede beginnt dort, wo die vorige begann. Die Schleifen werden stetig ineinander überblendet (`t` von 0 bis 1 über eine Runde), dann mit Douglas-Peucker vereinfacht. Bei Einschnürungen wird nur der grösste Teil gefahren.
- Es entsteht nur eine Wegpunktliste. Warnungen: abgeschnittener Anteil (`cut`), mehr als 500 Punkte, Bahnabstand unter dem Ankunftsradius.
- Rechenzeit: Bahnen 3 bis 65 ms, Schnecke 100 bis 500 ms (2,4 × 1,2 km, Fahrgebiet mit 100 Punkten).

### Simulation der Abschnitte (`state.js`, `tick`)
- Tempo, Ankunftsradius und Warten kommen vom Wegpunkt, zu dem das Boot fährt (`act`). Beim Warten ist Gas 0 und das Ruder mittig; `s.hold` merkt die Zeit.
- Licht: wird beim Start des Abschnitts gesetzt, der vorherige Modus (`lightBase`) kommt am Ende zurück.
- Runden: `loop` plus `loopCount` (0 = endlos), `s.mission.round`. Ablauf: `setActive(i)`, `skip()`; Stopp pausiert, Start macht am aktiven Punkt weiter.

### Vorschau und Replay
- Vorschau: `M.plan.timeline` (Punkte mit Zeit, Akku, Strecke, Umwege und Warten), ein Boot-Symbol läuft mit 10×, 60× oder 300×.
- Replay: Beim Start einer Fahrt speichert `recorder.js` den geplanten Weg (`trip.plan`, höchstens 800 Punkte). Das Replay zeichnet ihn weiss gestrichelt und rechnet Abweichung (Ø und max.) der Messwerte zur Linie. Ältere Fahrten haben keinen Plan.

## 4. Zustand nach dem Neuladen

`js/state.js` merkt alle 2 s (`mfos-state`): Home, Position, Kurs, Parameter, Pumpe, Licht, Verbindungsart, Fahrgebiet. Nicht gemerkt: scharf, Modus, Testmodus (Sicherheitsregel 1). Neue Einstellungen, die ein Neuladen überstehen sollen, gehören in `keepSave` und in den Block davor.

## 5. Bekannte Annahmen und offene Punkte

- 14 km/h bei 100 % Gas, Wendekreis (Standard 6 m), Akkukapazität (`battCap` 5000 mAh, 4S oder 6S offen) sind **nicht gemessen**.
- Das Höhenmodell ist grob (rund 3 bis 5 m je Pixel). Am Ufer kann ein schmaler Streifen falsch liegen. Die genaueren Schweizer Höhendaten (swissALTI3D) gibt es nur als Mesh oder GeoTIFF, nicht als Kacheln.
- Zeitplan («jeden Samstag um 10 Uhr») und mehrere Boote brauchen das Backend und fehlen.
- Was die Firmware umsetzen muss: `docs/firmware-aufgaben.md`.
