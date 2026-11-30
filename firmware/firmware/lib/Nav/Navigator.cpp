#include "Navigator.h"
#include <algorithm>

namespace nav {

void Navigator::push(NavEventType t, int idx, double v) {
    int next = (evH_ + 1) % EVQ;
    if (next == evT_) return;
    ev_[evH_].type = t; ev_[evH_].index = idx; ev_[evH_].value = v;
    evH_ = next;
}

NavEvent Navigator::popEvent() {
    NavEvent e;
    if (evT_ != evH_) { e = ev_[evT_]; evT_ = (evT_ + 1) % EVQ; }
    return e;
}

bool Navigator::setActive(int i) {
    if (i < 0 || i >= (int)wps_.size()) return false;
    active_ = i;
    holding_ = false;
    routeForWp_ = -2; routeActive_ = false;
    if (i == 0) round_ = 1;
    return true;
}

void Navigator::stop() {
    mode_ = Mode::IDLE;
    holding_ = false;
    routeActive_ = false; routeForWp_ = -2; route_.clear();
    haveTarget_ = false;
}

StartErr Navigator::startMission(const LL& pos, const NavParams&) {
    if (wps_.empty()) return StartErr::NO_MISSION;
    if (!fence_.isSet()) return StartErr::NO_FENCE;
    if (!fence_.inside(pos)) return StartErr::OUTSIDE_FENCE;
    for (auto& w : wps_) if (w.home && !hasHome_) return StartErr::NO_HOME;
    if (active_ >= (int)wps_.size()) active_ = 0;
    wasOutside_ = false;
    holding_ = false; routeActive_ = false; routeForWp_ = -2;
    mode_ = Mode::MISSION;
    if (wps_[active_].light >= 0) { pendingLight_ = wps_[active_].light; lightChanged_ = true; }
    return StartErr::OK;
}

StartErr Navigator::startRth(const LL& pos) {
    if (!fence_.isSet()) return StartErr::NO_FENCE;
    if (!hasHome_) return StartErr::NO_HOME;
    if (!fence_.inside(pos)) return StartErr::OUTSIDE_FENCE;
    std::vector<LL> r;
    if (!fence_.route(pos, home_, r)) return StartErr::NO_ROUTE;
    route_ = r; routeIdx_ = 1; routeActive_ = true;
    wasOutside_ = false;
    holding_ = false;
    mode_ = Mode::RTH;
    return StartErr::OK;
}

// naechster Wegpunkt; beachtet Schleife und Rundenzahl
void Navigator::advanceAfterReach(const NavParams& P) {
    routeActive_ = false; routeForWp_ = -2;
    holding_ = false;
    int n = (int)wps_.size(), next = active_ + 1;
    if (next >= n) {
        bool again = P.loop && n > 1 && !(P.loopCount > 0 && round_ >= P.loopCount);
        if (again) { active_ = 0; round_++; }
        else {
            push(NavEventType::MISSION_DONE, round_);
            pendingLight_ = -2; lightChanged_ = true;             // Licht wie vor dem Kurs
            stop();
            active_ = 0; round_ = 1;                              // ein neuer Kurs beginnt wieder bei 1
            return;
        }
    } else {
        active_ = next;
    }
    if (wps_[active_].light >= 0) { pendingLight_ = wps_[active_].light; lightChanged_ = true; }
}

NavOutput Navigator::update(uint32_t nowMs, const NavInput& in, const NavParams& P) {
    NavOutput out;
    if (mode_ == Mode::IDLE) return out;
    if (!in.posValid) { haveTarget_ = false; return out; }

    // Fahrgebiet: draussen heisst Stopp (Hysterese 3 m)
    if (fence_.isSet() && !fence_.insideHyst(in.pos, wasOutside_)) {
        push(NavEventType::FENCE_EXIT, 0, fence_.distToEdge(in.pos));
        stop();
        return out;
    }

    LL tgt;
    float spd = P.cruiseKmh;
    float radius = P.arriveRadius;
    bool finalLeg = true;

    if (mode_ == Mode::RTH) {
        if (!routeActive_ || routeIdx_ >= (int)route_.size()) { stop(); return out; }
        tgt = route_[routeIdx_];
        finalLeg = (routeIdx_ == (int)route_.size() - 1);
        if (!finalLeg) radius = std::max(P.arriveRadius, 5.0f);
    } else {
        if (active_ >= (int)wps_.size()) { stop(); return out; }
        const Waypoint& w = wps_[active_];
        LL wp = wpPos(w);
        if (w.speed > 0) spd = w.speed;
        if (w.radius > 0) radius = w.radius;
        // Warten an einem Punkt
        if (holding_) {
            out.valid = true; out.holding = true; out.throttlePct = 0; out.rudderPct = 50;
            tgt = wp; haveTarget_ = true; target_ = tgt;
            if ((int32_t)(nowMs - holdEndMs_) >= 0) { holding_ = false; advanceAfterReach(P); }
            return out;
        }
        tgt = wp;
        // Umweg: fuehrt die Gerade aus dem Gebiet, den kuerzesten Weg im Gebiet fahren
        if (fence_.isSet()) {
            if (routeForWp_ != active_) {
                routeForWp_ = active_; routeActive_ = false;
                if (fence_.legOutside(in.pos, wp)) {
                    std::vector<LL> r;
                    if (!fence_.route(in.pos, wp, r)) { push(NavEventType::NO_ROUTE, active_ + 1); stop(); return out; }
                    route_ = r; routeIdx_ = 1; routeActive_ = true;
                    push(NavEventType::DETOUR, active_ + 1, (double)r.size() - 2);
                }
            }
            if (routeActive_) {
                if (!fence_.legOutside(in.pos, wp)) routeActive_ = false;                   // Gerade ist wieder frei
                else {
                    while (routeIdx_ < (int)route_.size() - 1 && distM(in.pos, route_[routeIdx_]) < std::max(radius, 5.0f)) routeIdx_++;
                    if (routeIdx_ < (int)route_.size() - 1) { tgt = route_[routeIdx_]; finalLeg = false; }
                }
            }
        }
    }

    haveTarget_ = true; target_ = tgt;
    double dist = distM(in.pos, tgt);

    // Angekommen?
    if (finalLeg && dist < radius) {
        if (mode_ == Mode::RTH) {
            push(NavEventType::HOME_REACHED);
            stop();
            return out;
        }
        const Waypoint& w = wps_[active_];
        push(NavEventType::WP_REACHED, active_ + 1);
        if (w.hold > 0) { holding_ = true; holdEndMs_ = nowMs + (uint32_t)(w.hold * 1000.0f); out.valid = true; out.holding = true; return out; }
        advanceAfterReach(P);
        return out;                                                     // naechster Takt rechnet mit dem neuen Ziel
    }
    if (!finalLeg && dist < radius) { routeIdx_++; }

    // Fuehrung: Kurs (IMU, sonst GPS-Kurs bei Fahrt)
    double heading;
    if (in.headingValid) heading = in.headingDeg;
    else if (in.speedKmh > 2.0) heading = in.courseDeg;
    else return out;                                                    // kein Kurs: kein Sollwert (die Sicherheitsschicht stoppt nach kurzer Zeit)
    double brg = bearingDeg(in.pos, tgt), err = wrap180(brg - heading);
    double rud = 50.0 + std::max(-1.0, std::min(1.0, err / 40.0)) * 50.0;
    double thr = spd / P.fullThrottleKmh * 100.0 * (std::fabs(err) > 60.0 ? 0.5 : 1.0);
    thr = std::min(thr, (double)P.maxThrottlePct);
    thr = std::max(0.0, std::min(100.0, thr));
    out.valid = true; out.throttlePct = (float)thr; out.rudderPct = (float)rud;
    return out;
}

}  // namespace nav
