// Geo – Entfernung, Peilung, Verschieben auf der Kugel (reine Rechnung, am PC pruefbar).
//  Gleiche Formeln wie dashboard/js/state.js (M.geo). Erdradius 6371000 m.
#pragma once
#include <cmath>

namespace nav {

struct LL { double lat = 0, lon = 0; };
struct XY { double x = 0, y = 0; };            // lokale Ebene in Metern

constexpr double EARTH_R = 6371000.0;
constexpr double DEG2RAD = 3.14159265358979323846 / 180.0;

inline double wrap180(double a) { return std::fmod(std::fmod(a + 180.0, 360.0) + 360.0, 360.0) - 180.0; }
inline double wrap360(double a) { return std::fmod(std::fmod(a, 360.0) + 360.0, 360.0); }

inline double distM(const LL& a, const LL& b) {
    double dLat = (b.lat - a.lat) * DEG2RAD, dLon = (b.lon - a.lon) * DEG2RAD;
    double h = std::sin(dLat / 2) * std::sin(dLat / 2) + std::cos(a.lat * DEG2RAD) * std::cos(b.lat * DEG2RAD) * std::sin(dLon / 2) * std::sin(dLon / 2);
    return 2 * EARTH_R * std::asin(std::sqrt(h));
}

inline double bearingDeg(const LL& a, const LL& b) {
    double y = std::sin((b.lon - a.lon) * DEG2RAD) * std::cos(b.lat * DEG2RAD);
    double x = std::cos(a.lat * DEG2RAD) * std::sin(b.lat * DEG2RAD) - std::sin(a.lat * DEG2RAD) * std::cos(b.lat * DEG2RAD) * std::cos((b.lon - a.lon) * DEG2RAD);
    return wrap360(std::atan2(y, x) / DEG2RAD);
}

inline LL moveM(const LL& p, double brgDeg, double d) {
    double dr = d / EARTH_R, b = brgDeg * DEG2RAD, la = p.lat * DEG2RAD, lo = p.lon * DEG2RAD;
    double la2 = std::asin(std::sin(la) * std::cos(dr) + std::cos(la) * std::sin(dr) * std::cos(b));
    double lo2 = lo + std::atan2(std::sin(b) * std::sin(dr) * std::cos(la), std::cos(dr) - std::sin(la) * std::sin(la2));
    LL r; r.lat = la2 / DEG2RAD; r.lon = lo2 / DEG2RAD;
    return r;
}

}  // namespace nav
