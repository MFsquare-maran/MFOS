# Modelle für das Dashboard vorbereiten (Boot und Boje)

Das Dashboard zeigt in **Live → Details** ein 3D-Modell (`dashboard/assets/boat.glb`). Das Original (Inventor-Export, rund 10 MB und 197 000 Dreiecke) ist für ein Tablet zu schwer und liegt **nicht** im Repository. `optimize.mjs` macht daraus eine kleinere Datei (etwa 2,7 MB, 89 000 Dreiecke) **nach Teilegrösse und Rolle**. Die Boje (`dashboard/assets/buoy.glb`) kommt aus einer STEP-Datei und wird mit `step-to-glb.mjs` umgewandelt.

## Aufruf

```powershell
cd tools/optimize-model
npm install
node optimize.mjs C:\Pfad\Assembly1.glb ..\..\dashboard\assets\boat.glb 0.08 0.02
```

`optimize.mjs` behandelt jedes Teil nach seiner Grösse (Diagonale) und seiner Rolle (Tabelle `TIERS`, Listen `FULL` und `INNER` oben im Skript):

| Stufe | Wer | Dreiecke behalten |
|---|---|---|
| **gross** | Rumpfsegmente, Deck, Silikonfuge, Batteriedeckel, Mastrohr, Ruder, Kiel, Akku, Carbonstäbe, Lampen, alles ab 80 mm | 90 % |
| **Innenleben** | Mainboard, Servo, XT90, Pumpe, ESC, Thruster (nur mit «Innen sichtbar» zu sehen) | 15 bis 60 % |
| **mittel** | Teile von 25 bis 80 mm | 35 % |
| **klein** | Teile von 6 bis 25 mm (SMA-Stecker, Kleinteile) | 12 % |
| **entfernt** | Teile unter 6 mm (Schrauben und Bauteile auf der Platine) | 0 % |

Eine Korrektur ist fest im Skript: beim Rumpfsegment `MFOS_1.1_d` bekommt der obere Rand (oberste 2,4 mm) überall das schwarze Material, im Inventor-Export war eine Seite nur teilweise schwarz.

Dazu entfernt das Skript die Normalmaps (sparen 2 MB, sieht man hier nicht), verkleinert Texturen auf 256 px, fasst identische Teile zusammen und löscht leere Knoten. **Die Namen der Teile bleiben erhalten.** Am Ende druckt es je Teil die Dreiecke vorher und nachher.

`step-to-glb.mjs` liest STEP mit `occt-import-js` (Farben und Teilenamen bleiben, Einheit Meter), fasst Flächen gleicher Farbe zusammen und vereinfacht.

## Was das Dashboard vom Modell erwartet

`dashboard/js/view-boat.js` sucht Teile nach dem **Namen aus Inventor** (Konstante `PARTS`). Wird ein Teil umbenannt oder fehlt es, fehlt nur die zugehörige Bewegung oder Beschriftung, es gibt keinen Fehler.

| Teil | Name im Modell | Wird |
|---|---|---|
| Ruder | `Rudder:1` | dreht um die senkrechte Achse bei x = 0, z = 0 (120° insgesamt für 0 bis 100 %, positiv = Heck nach Steuerbord) |
| Antrieb | `Thruster Motor_Rotor_2` | dreht um die Längsachse (Richtung `PROP_DIR` in `view-boat.js`), Drehzahl nach dem Gas (nur Anzeige) |
| Lampen | `LED:5` rot, `LED:4` grün, `LED:1` und `LED:2` weiss | leuchten nach dem Lichtmodus (fest, Doppelblitz, Blinken) |
| Werte-Karten (Anker) | `Flycolor 50A ESC:1`, `370AWaterPump:1`, `Akku_6s_10Ah:1`, `MainBoard_MFOS:1`, `XT90H-M SBORKA PART:1`, GPS-Modul, `433MHz_Antenne:1` (LTE) | Linie vom Bauteil zur Karte mit dem Wert vom Boot |
| Boje | `buoy.glb`, 4,2 m hoch im STEP, wird auf 1,3 m skaliert | Wegpunkte und Home im Wasser |

Koordinaten: Meter, +Y oben, +Z Bug, +X Backbord (links), Heck bei z = 0. Der Leck-Sensor hat keinen Körper im Modell, seine Lage steht in `LEAK_POS` (aus Inventor x 0, y −373,3 mm, z 10 mm, als x, z, −y übernommen: **annehmen, nicht geprüft**).

## Bibliothek

three.js r147 liegt lokal in `dashboard/vendor/three/` (MIT-Lizenz dort). Sie wird erst beim ersten Öffnen des Tabs geladen. Neuere Versionen haben die klassischen Skripte (`examples/js`) nicht mehr; ein Wechsel braucht daher Module (Import-Map) und angepasste Ladereihenfolge.

## Bekannte CAD-Farbfehler (im Dashboard ausgeglichen)

- Teil `MFOS_1.1_d`: Die eine Bordwand (`Solid1_78`/`Solid1_79`) ist im CAD schwarz statt blau und flimmerte durch. `dashboard/js/view-boat.js` färbt sie nach dem Laden blau (`0x03103a`). Schwarze Flächen ohne Dicke auf Deckteilen werden in der Tiefe nach hinten geschoben. Besser wäre, die Farbe im Inventor-Modell zu korrigieren.
