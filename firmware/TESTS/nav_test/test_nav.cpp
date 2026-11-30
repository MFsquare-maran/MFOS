// Test der Navigation (Fahrgebiet, Mission, Return Home, Fuehrung) am PC. Aufruf siehe README.md.
#include "Navigator.h"
#include <cstdio>
#include <cmath>
using namespace nav;

static int fails = 0, total = 0;
#define CHECK(c) do { total++; if (!(c)) { fails++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)

static const LL ORG = {47.0, 8.0};
// lokaler Punkt in Metern (x Ost, y Nord) -> LL
static LL at(double x, double y) {
    LL r; r.lat = ORG.lat + y / 111320.0; r.lon = ORG.lon + x / (111320.0 * std::cos(ORG.lat * DEG2RAD)); return r;
}

// Rechteck 400 x 300 m
static std::vector<LL> rect() { return {at(0, 0), at(400, 0), at(400, 300), at(0, 300)}; }
// L-Form: (0,0) (400,0) (400,100) (100,100) (100,300) (0,300)
static std::vector<LL> lshape() { return {at(0, 0), at(400, 0), at(400, 100), at(100, 100), at(100, 300), at(0, 300)}; }

struct Boat {
    LL pos; double heading = 0, speed = 0;     // km/h
    void step(double dt, float thr, float rud) {
        speed += (thr / 100.0 * 14.0 - speed) * 0.25;
        double turn = ((rud - 50) / 50.0) * 45.0 * (0.35 + std::min(speed, 8.0) / 8.0);
        heading = wrap360(heading + turn * dt);
        pos = moveM(pos, heading, speed / 3.6 * dt);
    }
};

// fuehrt den Navigator mit dem simulierten Boot, bis er endet oder maxS Sekunden um sind. Gibt Anzahl Ereignisse je Typ zurueck.
struct Run { int done = 0, home = 0, noRoute = 0, detour = 0, exitF = 0, wp = 0; double secs = 0; bool leftFence = false; };
static Run drive(Navigator& n, Boat& b, const NavParams& P, double maxS, bool tracksFence = true) {
    Run r; uint32_t t = 0;
    for (double s = 0; s < maxS; s += 1.0) {
        t += 1000;
        NavInput in; in.posValid = true; in.pos = b.pos; in.headingValid = true; in.headingDeg = b.heading; in.speedKmh = b.speed;
        NavOutput o = n.update(t, in, P);
        for (;;) {
            NavEvent e = n.popEvent();
            if (e.type == NavEventType::NONE) break;
            if (e.type == NavEventType::MISSION_DONE) r.done++;
            if (e.type == NavEventType::HOME_REACHED) r.home++;
            if (e.type == NavEventType::NO_ROUTE) r.noRoute++;
            if (e.type == NavEventType::DETOUR) r.detour++;
            if (e.type == NavEventType::FENCE_EXIT) r.exitF++;
            if (e.type == NavEventType::WP_REACHED) r.wp++;
        }
        if (n.mode() == Navigator::Mode::IDLE) { r.secs = s; return r; }
        b.step(1.0, o.valid ? o.throttlePct : 0, o.valid ? o.rudderPct : 50);
        if (tracksFence && !n.fence().inside(b.pos)) r.leftFence = true;
        r.secs = s;
    }
    return r;
}

int main() {
    // ---------- Fahrgebiet ----------
    Fence f;
    LL home = at(50, 50);
    CHECK(f.set(rect(), {}, &home) == Fence::Err::OK);
    CHECK(f.inside(at(200, 150)) && !f.inside(at(450, 150)) && !f.inside(at(-5, 10)));
    CHECK(f.distToEdge(at(200, 150)) > 100 && f.distToEdge(at(200, 2)) < 3);
    CHECK(!f.legOutside(at(10, 10), at(390, 290)));
    CHECK(f.legOutside(at(10, 10), at(450, 10)));
    {   // Fehler
        Fence g;
        CHECK(g.set({at(0, 0), at(10, 0)}, {}, nullptr) == Fence::Err::FEW);
        CHECK(g.set({at(0, 0), at(10, 10), at(10, 0), at(0, 10)}, {}, nullptr) == Fence::Err::SELF);
        CHECK(g.set({at(0, 0), at(5, 0), at(5, 5), at(0, 5)}, {}, nullptr) == Fence::Err::SMALL);
        LL out = at(900, 900);
        CHECK(g.set(rect(), {}, &out) == Fence::Err::HOME_OUT);
        Fence::Zone zOut; zOut.pts = {at(300, 200), at(500, 200), at(500, 250)};
        CHECK(g.set(rect(), {zOut}, &home) == Fence::Err::ZONE_OUT);
        CHECK(!g.isSet());                                   // bei Fehler nichts uebernommen
        Fence::Zone zIn; zIn.pts = {at(40, 40), at(60, 40), at(60, 60), at(40, 60)};
        CHECK(g.set(rect(), {zIn}, &home) == Fence::Err::HOME_ZONE);
        Fence::Zone zOk; zOk.pts = {at(200, 100), at(260, 100), at(260, 160), at(200, 160)};
        CHECK(g.set(rect(), {zOk}, &home) == Fence::Err::OK);
        CHECK(!g.inside(at(230, 130)) && g.inside(at(100, 130)));
        CHECK(g.legOutside(at(150, 130), at(320, 130)));       // durch die Sperrflaeche
    }
    {   // Hysterese
        bool wo = false;
        CHECK(f.insideHyst(at(200, 150), wo) && !wo);
        CHECK(!f.insideHyst(at(-1, 150), wo) && wo);
        CHECK(!f.insideHyst(at(1, 150), wo));                  // nur 1 m drin: noch draussen
        CHECK(f.insideHyst(at(10, 150), wo) && !wo);
    }
    {   // Weg um die Ecke der L-Form
        Fence l; LL h = at(50, 50);
        CHECK(l.set(lshape(), {}, &h) == Fence::Err::OK);
        std::vector<LL> r; double len = 0;
        LL a = at(350, 50), b = at(50, 250);
        CHECK(l.legOutside(a, b));
        CHECK(l.route(a, b, r, &len));
        CHECK(r.size() >= 3 && len > distM(a, b));
        bool allInside = true;
        for (auto& p : r) if (!l.inside(p)) allInside = false;
        CHECK(allInside);
        bool legsOk = true;
        for (size_t i = 0; i + 1 < r.size(); i++) if (l.legOutside(r[i], r[i + 1])) legsOk = false;
        CHECK(legsOk);
        CHECK(!l.route(at(350, 50), at(900, 900), r));         // Ziel ausserhalb: kein Weg
    }

    // ---------- Mission ----------
    NavParams P; P.loop = false; P.cruiseKmh = 5.6f; P.maxThrottlePct = 70; P.arriveRadius = 8;
    {
        Navigator n; n.fence().set(rect(), {}, &home); n.setHome(home);
        Waypoint a, b, c; a.p = at(150, 80); b.p = at(300, 120); c.p = at(250, 250);
        n.addWaypoint(a); n.addWaypoint(b); n.addWaypoint(c);
        Boat boat; boat.pos = at(50, 50); boat.heading = 45;
        CHECK(n.startMission(boat.pos, P) == StartErr::OK);
        Run r = drive(n, boat, P, 600);
        CHECK(r.done == 1 && r.wp == 3 && !r.leftFence);
        CHECK(n.mode() == Navigator::Mode::IDLE && n.active() == 0);
    }
    {   // Schleife mit 2 Runden
        Navigator n; n.fence().set(rect(), {}, &home); n.setHome(home);
        Waypoint a, b; a.p = at(150, 80); b.p = at(300, 120);
        n.addWaypoint(a); n.addWaypoint(b);
        NavParams L = P; L.loop = true; L.loopCount = 2;
        Boat boat; boat.pos = at(50, 50); boat.heading = 45;
        n.startMission(boat.pos, L);
        Run r = drive(n, boat, L, 900);
        CHECK(r.done == 1 && r.wp == 4);                       // 2 Runden x 2 Punkte
    }
    {   // Warten (hold) und Abschnittstempo, Licht
        Navigator n; n.fence().set(rect(), {}, &home); n.setHome(home);
        Waypoint a, b; a.p = at(120, 60); a.hold = 20; a.light = 3; b.p = at(160, 90);
        n.addWaypoint(a); n.addWaypoint(b);
        Boat boat; boat.pos = at(50, 50); boat.heading = 70;
        n.startMission(boat.pos, P);
        CHECK(n.takeLight() == 3);
        Run r = drive(n, boat, P, 400);
        CHECK(r.done == 1);
        CHECK(n.takeLight() == -2);                            // Licht wie vorher
        Navigator n2; n2.fence().set(rect(), {}, &home); n2.setHome(home);
        Waypoint a2; a2.p = at(120, 60); n2.addWaypoint(a2); n2.addWaypoint(a2);
        Boat b2; b2.pos = at(50, 50); b2.heading = 70;
        n2.startMission(b2.pos, P);
        Run r2 = drive(n2, b2, P, 400);
        CHECK(r.secs > r2.secs + 15);                           // das Warten kostet Zeit
    }
    {   // Umweg um die Ecke der L-Form, Mission wird trotzdem fertig und das Boot bleibt im Gebiet
        Navigator n; LL h = at(50, 50);
        n.fence().set(lshape(), {}, &h); n.setHome(h);
        Waypoint a; a.p = at(50, 250);
        n.addWaypoint(a);
        Boat boat; boat.pos = at(350, 50); boat.heading = 270;
        CHECK(n.startMission(boat.pos, P) == StartErr::OK);
        Run r = drive(n, boat, P, 900);
        CHECK(r.detour == 1 && r.done == 1 && !r.leftFence);
    }
    {   // kein Weg: Wegpunkt liegt in einer Sperrflaeche
        Navigator n; LL h = at(50, 50);
        Fence::Zone z; z.pts = {at(280, 130), at(320, 130), at(320, 170), at(280, 170)};
        CHECK(n.fence().set(rect(), {z}, &h) == Fence::Err::OK);
        n.setHome(h);
        Waypoint a; a.p = at(300, 150);
        n.addWaypoint(a);
        Boat boat; boat.pos = at(50, 150); boat.heading = 90;
        n.startMission(boat.pos, P);
        Run r = drive(n, boat, P, 100);
        CHECK(r.noRoute == 1 && n.mode() == Navigator::Mode::IDLE);
    }
    {   // Return Home
        Navigator n; LL h = at(50, 50);
        n.fence().set(lshape(), {}, &h); n.setHome(h);
        Boat boat; boat.pos = at(350, 50); boat.heading = 180;
        CHECK(n.startRth(boat.pos) == StartErr::OK);
        Run r = drive(n, boat, P, 600);
        CHECK(r.home == 1 && !r.leftFence && distM(boat.pos, h) < 15);
        Navigator m2; m2.fence().set(lshape(), {}, &h);
        CHECK(m2.startRth(at(350, 50)) == StartErr::NO_HOME);
    }
    {   // Startbedingungen
        Navigator n;
        Waypoint a; a.p = at(150, 80); n.addWaypoint(a);
        CHECK(n.startMission(at(50, 50), P) == StartErr::NO_FENCE);
        n.fence().set(rect(), {}, &home);
        CHECK(n.startMission(at(500, 50), P) == StartErr::OUTSIDE_FENCE);
        Navigator e; e.fence().set(rect(), {}, &home);
        CHECK(e.startMission(at(50, 50), P) == StartErr::NO_MISSION);
    }
    {   // Boot verlaesst das Gebiet: Stopp mit Ereignis
        Navigator n; n.fence().set(rect(), {}, &home); n.setHome(home);
        Waypoint a; a.p = at(300, 150); n.addWaypoint(a);
        Boat boat; boat.pos = at(50, 50); boat.heading = 90;
        n.startMission(boat.pos, P);
        NavInput in; in.posValid = true; in.pos = at(-30, 50); in.headingValid = true; in.headingDeg = 90;
        NavOutput o = n.update(1000, in, P);
        CHECK(!o.valid && n.mode() == Navigator::Mode::IDLE);
        NavEvent e = n.popEvent();
        CHECK(e.type == NavEventType::FENCE_EXIT);
    }
    {   // kein Kurs und keine Fahrt: kein Sollwert; mit Fahrt gilt der GPS-Kurs
        Navigator n; n.fence().set(rect(), {}, &home); n.setHome(home);
        Waypoint a; a.p = at(300, 150); n.addWaypoint(a);
        n.startMission(at(50, 50), P);
        NavInput in; in.posValid = true; in.pos = at(50, 50); in.headingValid = false; in.speedKmh = 0.5;
        CHECK(!n.update(1000, in, P).valid);
        in.speedKmh = 5; in.courseDeg = 90;
        NavOutput o = n.update(2000, in, P);
        CHECK(o.valid && o.throttlePct > 0);
        in.posValid = false;
        CHECK(!n.update(3000, in, P).valid);                     // keine Position: kein Sollwert
    }
    {   // Gasgrenze und Abschnittstempo
        Navigator n; n.fence().set(rect(), {}, &home); n.setHome(home);
        Waypoint a; a.p = at(300, 150); a.speed = 14; n.addWaypoint(a);
        n.startMission(at(50, 50), P);
        NavInput in; in.posValid = true; in.pos = at(50, 50); in.headingValid = true; in.headingDeg = 70;   // ungefaehr auf Kurs
        NavOutput o = n.update(1000, in, P);
        CHECK(o.valid && o.throttlePct <= 70.001f);              // Gasgrenze gilt
        NavParams P2 = P; P2.maxThrottlePct = 100;
        Navigator m; m.fence().set(rect(), {}, &home); m.setHome(home);
        Waypoint b = a; b.speed = 7; m.addWaypoint(b);
        m.startMission(at(50, 50), P2);
        in.headingDeg = LL{}.lat + bearingDeg(at(50, 50), at(300, 150));
        o = m.update(1000, in, P2);
        CHECK(std::fabs(o.throttlePct - 50.0f) < 0.5f);          // 7 km/h von 14 = 50 %
    }
    {   // setActive
        Navigator n; n.fence().set(rect(), {}, &home);
        Waypoint a; a.p = at(100, 100); n.addWaypoint(a); n.addWaypoint(a); n.addWaypoint(a);
        CHECK(n.setActive(2) && n.active() == 2);
        CHECK(!n.setActive(3) && !n.setActive(-1));
    }
    printf("%d Pruefungen, %d Fehler\n", total, fails);
    return fails ? 1 : 0;
}
