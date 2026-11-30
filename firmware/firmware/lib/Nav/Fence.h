// Fence – Fahrgebiet mit Sperrflaechen (reine Rechnung, am PC pruefbar).
//  Port von dashboard/js/fence.js (gleiche Regeln, Vertrag: docs/schnittstelle.md 6b).
//  Rechnung in Metern um den ersten Punkt. Das Boot setzt die Grenze durch, das Dashboard zeigt sie nur.
#pragma once
#include "Geo.h"
#include <vector>

namespace nav {

class Fence {
public:
    static constexpr int MAX_POLY = 100;
    static constexpr int MAX_ZONES = 5;
    static constexpr int MAX_ZONE_PTS = 24;
    static constexpr double MARGIN = 6.0;          // Abstand der Wegplanung zum Rand (m)
    static constexpr double HYST_M = 3.0;          // Rueckkehr erst 3 m innerhalb (inside mit Hysterese)

    enum class Err { OK = 0, FEW, MANY, SELF, SMALL, ZONES, ZONE_PTS, ZONE_SELF, ZONE_OUT, HOME_OUT, HOME_ZONE };
    struct Zone { std::vector<LL> pts; };

    // Setzt Gebiet und Sperrflaechen. Bei Fehler bleibt das alte Gebiet. home darf nullptr sein (dann keine Home-Pruefung).
    Err set(const std::vector<LL>& poly, const std::vector<Zone>& zones, const LL* home);
    void clear() { poly_.clear(); zones_.clear(); }
    bool isSet() const { return poly_.size() >= 3; }
    const std::vector<LL>& poly() const { return poly_; }
    const std::vector<Zone>& zones() const { return zones_; }

    // Im Gebiet und ausserhalb der Sperrflaechen?
    bool inside(const LL& p) const;
    // Mit Hysterese: wer draussen war, gilt erst HYST_M innerhalb wieder als drin (state wird vom Aufrufer gehalten)
    bool insideHyst(const LL& p, bool& wasOutside) const;
    double distToEdge(const LL& p) const;
    // Fuehrt die Gerade a-b aus dem Gebiet (oder durch eine Sperrflaeche)?
    bool legOutside(const LL& a, const LL& b) const;
    // Kuerzester Weg im Gebiet (Sichtbarkeitsgraph, Dijkstra). out enthaelt from ... to. false, wenn es keinen gibt.
    bool route(const LL& from, const LL& to, std::vector<LL>& out, double* lenM = nullptr) const;

    static const char* errText(Err e);

private:
    std::vector<LL> poly_;
    std::vector<Zone> zones_;
    // lokale Kopie in Metern (wird bei set() gebaut)
    LL origin_;
    double kx_ = 1, ky_ = 111320.0;
    std::vector<XY> P_;
    std::vector<std::vector<XY>> Z_;
    XY toXY(const LL& p) const;
    LL toLL(const XY& q) const;
    bool allowedXY(double x, double y) const;
    double ringDist(double x, double y) const;
    bool segFree(const XY& A, const XY& B, bool ends) const;
};

}  // namespace nav
