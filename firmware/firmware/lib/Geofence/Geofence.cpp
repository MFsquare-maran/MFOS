#include "Geofence.h"
#include <math.h>

static const float EARTH_M = 111320.0f;   // Meter je Breitengrad
static const float PI_F = 3.14159265f;

Geofence::XY Geofence::toXY(Point p) const {
    return { (p.lon - _origin.lon) * EARTH_M * _cosLat, (p.lat - _origin.lat) * EARTH_M };
}

bool Geofence::pip(const XY* poly, uint8_t n, float x, float y) {
    bool in = false;
    for (uint8_t i = 0, j = n - 1; i < n; j = i++) {
        if ((poly[i].y > y) != (poly[j].y > y) &&
            x < (poly[j].x - poly[i].x) * (y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x)
            in = !in;
    }
    return in;
}

static bool ccw(float ax, float ay, float bx, float by, float cx, float cy) {
    return (cy - ay) * (bx - ax) > (by - ay) * (cx - ax);
}

bool Geofence::selfIntersects(const XY* p, uint8_t n) {
    for (uint8_t i = 0; i < n; i++) {
        for (uint8_t j = i + 2; j < n; j++) {
            if (i == 0 && j == n - 1) continue;           // Nachbarn ueber den Schluss
            XY a = p[i], b = p[(i + 1) % n], c = p[j], d = p[(j + 1) % n];
            if (ccw(a.x, a.y, c.x, c.y, d.x, d.y) != ccw(b.x, b.y, c.x, c.y, d.x, d.y) &&
                ccw(a.x, a.y, b.x, b.y, c.x, c.y) != ccw(a.x, a.y, b.x, b.y, d.x, d.y))
                return true;
        }
    }
    return false;
}

float Geofence::segDist(float px, float py, XY a, XY b) {
    float dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
    float t = l > 0 ? ((px - a.x) * dx + (py - a.y) * dy) / l : 0;
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    float qx = a.x + t * dx - px, qy = a.y + t * dy - py;
    return sqrtf(qx * qx + qy * qy);
}

bool Geofence::setPolygon(const Point* poly, uint8_t n, Point home) {
    if (n < 3 || n > MAX_POLY) return false;
    Geofence t;                                           // in Reserve rechnen, erst bei Erfolg uebernehmen
    t._origin = poly[0]; t._cosLat = cosf(poly[0].lat * PI_F / 180.0f);
    for (uint8_t i = 0; i < n; i++) t._poly[i] = t.toXY(poly[i]);
    t._n = n;
    if (selfIntersects(t._poly, n)) return false;
    float a = 0; for (uint8_t i = 0, j = n - 1; i < n; j = i++) a += t._poly[j].x * t._poly[i].y - t._poly[i].x * t._poly[j].y;
    if (fabsf(a) / 2 < MIN_AREA_M2) return false;
    XY h = t.toXY(home);
    if (!pip(t._poly, n, h.x, h.y)) return false;
    *this = t;
    return true;
}

bool Geofence::inside(Point p) {
    if (_n < 3) return false;                             // ohne Fahrgebiet nie «im Gebiet»
    XY q = toXY(p);
    bool in = pip(_poly, _n, q.x, q.y);
    if (in && _wasOutside && distanceToEdge(p) < HYSTERESE_M) in = false;
    _wasOutside = !in;
    return in;
}

float Geofence::distanceToEdge(Point p) const {
    if (_n < 3) return 0;
    XY q = toXY(p); float best = 1e9f;
    for (uint8_t i = 0; i < _n; i++) { float d = segDist(q.x, q.y, _poly[i], _poly[(i + 1) % _n]); if (d < best) best = d; }
    return best;
}

bool Geofence::segmentLeaves(Point a, Point b) const {
    if (_n < 3) return true;
    XY pa = toXY(a), pb = toXY(b);
    float len = sqrtf((pb.x - pa.x) * (pb.x - pa.x) + (pb.y - pa.y) * (pb.y - pa.y));
    int steps = (int)(len / 3.0f) + 2;                    // alle ~3 m pruefen
    for (int k = 0; k <= steps; k++) {
        float f = (float)k / steps;
        if (!pip(_poly, _n, pa.x + (pb.x - pa.x) * f, pa.y + (pb.y - pa.y) * f)) return true;
    }
    return false;
}
