#pragma once

#include <Arduino.h>

// Fahrgebiet als Polygon (Pflicht), reine Rechnung ohne Hardware.
// Vertrag: docs/schnittstelle.md 6b.  STAND: NICHT GEBAUT UND NICHT GETESTET.
// Es fehlt noch die Wegplanung fuer Return Home (kuerzester Weg im Gebiet,
// Sichtbarkeitsgraph ueber die um 6 m nach innen versetzten Ecken, Dijkstra).
class Geofence {
public:
    static constexpr uint8_t MAX_POLY = 100;
    static constexpr float   HYSTERESE_M = 3.0f;    // Rueckkehr erst 3 m innerhalb
    static constexpr float   MIN_AREA_M2 = 100.0f;

    struct Point { float lat, lon; };

    // Setzt das Polygon. false (und nichts geaendert) bei: weniger als 3 oder mehr als 100 Punkten,
    // Selbstueberschneidung, Flaeche unter 100 m2 oder Home nicht im Polygon.
    bool setPolygon(const Point* poly, uint8_t n, Point home);

    bool isSet() const { return _n >= 3; }
    uint8_t points() const { return _n; }

    // Im Gebiet? Mit Hysterese: wer schon draussen war, gilt erst HYSTERESE_M innerhalb wieder als drin.
    bool inside(Point p);

    // Kleinster Abstand zum Rand in Metern.
    float distanceToEdge(Point p) const;

    // Verlaesst die Gerade a-b das Gebiet? (zur Pruefung von Wegpunkten und Strecken)
    bool segmentLeaves(Point a, Point b) const;

private:
    struct XY { float x, y; };
    XY toXY(Point p) const;
    static bool pip(const XY* poly, uint8_t n, float x, float y);
    static bool selfIntersects(const XY* poly, uint8_t n);
    static float segDist(float px, float py, XY a, XY b);

    Point   _origin = {0, 0};
    float   _cosLat = 1;
    XY      _poly[MAX_POLY];
    uint8_t _n = 0;
    bool    _wasOutside = false;
};
