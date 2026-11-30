// Navigator – Mission, Return Home, Fuehrung (Kurs und Tempo) und Fahrgebiet-Pruefung (reine Rechnung, am PC pruefbar).
//  Er liefert nur SOLLWERTE (Gas, Ruder in Prozent). Ob und wie sie wirken, entscheidet allein die Sicherheitsschicht (lib/Vehicle).
//  Vertrag: docs/schnittstelle.md 5, 6b, 6c, 8.
//
//  Die Fuehrung ist ein einfacher P-Regler wie in der Simulation des Dashboards (dashboard/js/state.js):
//    Ruder = 50 + clamp(Kursfehler / 40 Grad, -1, 1) * 50,  Gas = Tempo / 14 km/h * 100 (halbiert bei Kursfehler > 60 Grad).
//  STAND: nicht gemessen und nicht auf dem Wasser getestet. Die 14 km/h bei 100 % Gas sind eine Annahme, die Reglerwerte sind Standardwerte.
#pragma once
#include "Geo.h"
#include "Fence.h"
#include <vector>
#include <stdint.h>

namespace nav {

struct Waypoint {
    LL    p;
    bool  home = false;       // {home:true}: loest sich zur aktuellen Home-Position auf
    float speed = -1;         // km/h, <0 = Voreinstellung
    float radius = -1;        // m, <0 = Voreinstellung
    float hold = -1;          // s, <0 oder 0 = nicht warten
    int   light = -1;         // 0..5, -1 = unveraendert
};

struct NavParams {
    float cruiseKmh = 5.6f;
    float maxThrottlePct = 70.0f;
    float arriveRadius = 8.0f;
    bool  loop = true;
    int   loopCount = 0;      // 0 = endlos
    float fullThrottleKmh = 14.0f;   // ANNAHME: Tempo bei 100 % Gas (nicht gemessen)
};

struct NavInput {
    bool   posValid = false;
    LL     pos;
    bool   headingValid = false;     // IMU-Kurs gueltig
    double headingDeg = 0;
    double courseDeg = 0;            // GPS-Kurs ueber Grund (Ersatz bei Fahrt)
    double speedKmh = 0;
};

enum class NavEventType : uint8_t { NONE = 0, WP_REACHED, MISSION_DONE, HOME_REACHED, NO_ROUTE, DETOUR, FENCE_EXIT };
struct NavEvent { NavEventType type = NavEventType::NONE; int index = 0; double value = 0; };

struct NavOutput {
    bool  valid = false;        // false: kein Sollwert (kein Ziel, keine Position, kein Kurs)
    float throttlePct = 0;
    float rudderPct = 50;
    bool  holding = false;
};

enum class StartErr { OK = 0, NO_MISSION, NO_FENCE, NO_POS, OUTSIDE_FENCE, NO_HOME, NO_ROUTE };

class Navigator {
public:
    enum class Mode : uint8_t { IDLE = 0, MISSION, RTH };

    // ---- Fahrgebiet und Home ----
    Fence& fence() { return fence_; }
    const Fence& fence() const { return fence_; }
    void setHome(const LL& h) { home_ = h; hasHome_ = true; }
    bool hasHome() const { return hasHome_; }
    const LL& home() const { return home_; }

    // ---- Mission ----
    void clearMission() { wps_.clear(); active_ = 0; round_ = 1; if (mode_ == Mode::MISSION) stop(); }
    bool addWaypoint(const Waypoint& w) { if (wps_.size() >= MAX_WPS) return false; wps_.push_back(w); return true; }
    size_t count() const { return wps_.size(); }
    const Waypoint& wp(size_t i) const { return wps_[i]; }
    int  active() const { return active_; }
    int  round() const { return round_; }
    bool setActive(int i);                       // 0-basiert; false bei ungueltigem Index
    static constexpr size_t MAX_WPS = 500;

    // ---- Ablauf ----
    StartErr startMission(const LL& pos, const NavParams& P);   // am aktiven Punkt weiter; Position muss im Gebiet liegen
    StartErr startRth(const LL& pos);
    void stop();
    Mode mode() const { return mode_; }
    bool holding() const { return holding_; }

    NavOutput update(uint32_t nowMs, const NavInput& in, const NavParams& P);
    NavEvent popEvent();
    // Lichtwunsch aus dem Kurs: >= 0 Modus setzen, -2 vorherigen Modus wiederherstellen, -1 nichts (einmalig, Abruf loescht ihn)
    int takeLight() { int l = lightChanged_ ? pendingLight_ : -1; lightChanged_ = false; return l; }

    // fuer die Anzeige: aktuelles Ziel und Umweg
    bool target(LL& t) const { if (!haveTarget_) return false; t = target_; return true; }
    const std::vector<LL>& detour() const { return route_; }

private:
    Fence fence_;
    std::vector<Waypoint> wps_;
    LL home_; bool hasHome_ = false;
    int active_ = 0, round_ = 1;
    Mode mode_ = Mode::IDLE;
    bool holding_ = false; uint32_t holdEndMs_ = 0;
    bool wasOutside_ = false;
    // Umweg / Rueckweg
    std::vector<LL> route_; int routeIdx_ = 0; int routeForWp_ = -2; bool routeActive_ = false;
    bool haveTarget_ = false; LL target_;
    int pendingLight_ = -1;
    bool lightChanged_ = false;
    static constexpr int EVQ = 8;
    NavEvent ev_[EVQ]; int evH_ = 0, evT_ = 0;
    void push(NavEventType t, int idx = 0, double v = 0);
    void advanceAfterReach(const NavParams& P);
    LL wpPos(const Waypoint& w) const { return w.home ? home_ : w.p; }
};

}  // namespace nav
