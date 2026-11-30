// Test der Sicherheitsschicht (lib/Vehicle) am PC.
//   g++ -std=c++17 -Wall -Wextra -I ../../firmware/lib/Vehicle test_vehicle.cpp ../../firmware/lib/Vehicle/Vehicle.cpp -o test_vehicle && ./test_vehicle
// Prüft die Regeln aus docs/schnittstelle.md (Grundregeln, Abschnitt 5 und 9) und CLAUDE.md «Sicherheitsregeln».
#include "Vehicle.h"
#include <stdio.h>
#include <string.h>
#include <cmath>

using namespace vehicle;

static int fails = 0, checks = 0;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { fails++; printf("  FEHLER: %s   (%s, Zeile %d)\n", msg, #cond, __LINE__); } } while (0)

static Inputs mk(uint32_t now, bool rc = true, float thr = 0, float rud = 50, bool link = false, int64_t utc = 1000000) {
    Inputs i;
    i.nowMs = now; i.utcMs = utc; i.rcSignal = rc; i.rcThrottlePct = thr; i.rcRudderPct = rud; i.linkUp = link;
    return i;
}
static Command cmd(const char* n, int64_t ts = 1000000, uint32_t ttl = 5000, bool local = false) {
    Command c; c.name = n; c.tsMs = ts; c.ttlMs = ttl; c.local = local;
    return c;
}
// tickt ms Millisekunden lang im 10-ms-Takt
static Outputs run(Vehicle& v, uint32_t& t, uint32_t ms, bool rc, float thr, float rud, bool link) {
    Outputs o;
    for (uint32_t k = 0; k < ms; k += 10) { t += 10; o = v.tick(mk(t, rc, thr, rud, link, 1000000 + t)); }
    return o;
}
static bool hasEvent(Vehicle& v, EventType t) {
    for (;;) { Event e = v.popEvent(); if (e.type == EventType::NONE) return false; if (e.type == t) return true; }
}

static void start_zustand() {
    printf("Startzustand\n");
    Vehicle v;
    CHECK(!v.armed(), "nach dem Start nicht scharf");
    CHECK(v.mode() == Mode::STOP, "nach dem Start Modus STOP");
    uint32_t t = 0;
    Outputs o = run(v, t, 3000, true, 0, 50, false);
    CHECK(!o.escActive && !o.motorReleased && o.throttlePct == 0, "ohne Scharfschalten kein Signal an den ESC, kein Gas");
    o = run(v, t, 100, true, 80, 20, false);
    CHECK(o.throttlePct == 0 && o.rudderPct == 50, "Fernsteuerung im Modus STOP wird ignoriert (Gas und Ruder)");
}

static void scharf_schalten() {
    printf("Scharfschalten\n");
    Vehicle v;
    Inputs in = mk(0);
    CmdResult r = v.command(cmd("arm"), in);
    CHECK(!r.ok && r.err == Err::NO_FENCE, "ohne Fahrgebiet kein Scharfschalten (no_fence)");
    v.setFenceValid(true);
    r = v.command(cmd("arm"), in);
    CHECK(r.ok && v.armed(), "mit Fahrgebiet scharf");
    CHECK(v.mode() == Mode::STOP, "scharf ändert den Modus nicht");
    r = v.command(cmd("arm"), in);
    CHECK(!r.ok && r.err == Err::ARMED, "zweimal scharf: armed");
    v.command(cmd("estop"), in);
    CHECK(!v.armed() && v.estopActive() && v.mode() == Mode::ESTOP, "NOT-AUS entschärft und setzt ESTOP");
    r = v.command(cmd("arm"), in);
    CHECK(!r.ok && r.err == Err::ESTOP_ACTIVE, "bei NOT-AUS nicht scharf schaltbar");
    r = v.command(cmd("release"), in);
    CHECK(r.ok && !v.estopActive() && v.mode() == Mode::STOP && !v.armed(), "release gibt frei, bleibt aber entschärft im Modus STOP");
    r = v.command(cmd("release"), in);
    CHECK(!r.ok && r.err == Err::WRONG_MODE, "release ohne NOT-AUS: wrong_mode");
    r = v.command(cmd("arm"), in);
    CHECK(r.ok, "nach release wieder scharf schaltbar");
}

static void verfall() {
    printf("Verfall der Befehle (ts, ttl_ms)\n");
    Vehicle v;
    v.setFenceValid(true);
    Inputs in = mk(0, true, 0, 50, false, 2000000);
    CmdResult r = v.command(cmd("arm", 2000000 - 6000, 5000), in);
    CHECK(!r.ok && r.err == Err::EXPIRED && !v.armed(), "abgelaufener Befehl wird nicht ausgeführt (expired)");
    r = v.command(cmd("arm", 2000000 - 1000, 5000), in);
    CHECK(r.ok && v.armed(), "frischer Befehl wird ausgeführt");
    Inputs ohneUhr = mk(0, true, 0, 50, false, 0);
    Vehicle w;
    w.setFenceValid(true);
    r = w.command(cmd("arm"), ohneUhr);
    CHECK(!r.ok && r.err == Err::EXPIRED && !w.armed(), "ohne gesetzte Uhr nichts freigeben (expired)");
    // sichere Befehle gelten auch abgelaufen oder ohne Uhr
    r = v.command(cmd("disarm", 1, 1), in);
    CHECK(r.ok && !v.armed(), "disarm gilt auch abgelaufen");
    w.command(cmd("estop", 1, 1), ohneUhr);
    CHECK(w.estopActive(), "estop gilt auch ohne Uhr");
    r = w.command(cmd("stop", 1, 1), ohneUhr);
    CHECK(r.ok, "stop gilt auch ohne Uhr");
}

static void manuell_und_funk() {
    printf("MANUAL und Fernsteuerung\n");
    Config c;
    Vehicle v(c);
    v.setFenceValid(true);
    uint32_t t = 0;
    Inputs in = mk(t);
    CmdResult r = v.command(cmd("manual"), in);
    CHECK(!r.ok && r.err == Err::NOT_ARMED, "manual ohne scharf: not_armed");
    v.command(cmd("arm"), in);
    r = v.command(cmd("manual"), in);
    CHECK(r.ok && v.mode() == Mode::MANUAL, "manual mit scharf");
    // Gas oben beim Start: nicht frei
    Outputs o = run(v, t, 3000, true, 60, 30, false);
    CHECK(!o.motorReleased && o.throttlePct == 0 && !o.escActive, "Gas oben: Motor bleibt gesperrt, ESC ohne Signal");
    // Gas unten, 500 ms: noch nicht frei
    o = run(v, t, 500, true, 0, 50, false);
    CHECK(!o.motorReleased, "nach 0,5 s Gas unten noch nicht frei");
    o = run(v, t, 600, true, 0, 50, false);
    CHECK(o.motorReleased && o.escActive, "nach 1 s Gas unten frei, ESC darf ein Signal bekommen");
    o = run(v, t, 100, true, 40, 20, false);
    CHECK(o.throttlePct == 40 && o.rudderPct == 20, "Gas und Ruder des Senders gehen durch");
    // Funkverlust
    o = run(v, t, 100, false, 40, 20, false);
    CHECK(!o.motorReleased && o.throttlePct == 0 && o.rudderPct == 50 && o.escActive, "Funkverlust: Gas 0, Ruder Mitte, Freigabe weg, ESC hält Ruhewert");
    o = run(v, t, 100, true, 40, 20, false);
    CHECK(o.throttlePct == 0 && !o.motorReleased, "Funk zurück mit Gas oben: bleibt gesperrt");
    o = run(v, t, 1100, true, 0, 50, false);
    CHECK(o.motorReleased, "Funk zurück, Gas 1 s unten: wieder frei");
    // Schranke maxThrottle im Boot
    v.setMaxThrottle(30);
    o = run(v, t, 50, true, 90, 50, false);
    CHECK(o.throttlePct == 30, "maxThrottle begrenzt das Gas der Fernsteuerung im Boot");
    // stop
    v.command(cmd("stop"), mk(t));
    o = run(v, t, 20, true, 50, 70, false);
    CHECK(v.mode() == Mode::STOP && o.throttlePct == 0 && o.rudderPct == 50 && !o.motorReleased, "stop: Motor aus, Ruder Mitte, Fernsteuerung wirkt nicht mehr");
    // manual wieder: Freigabe muss neu erfolgen
    v.command(cmd("manual"), mk(t));
    o = run(v, t, 100, true, 0, 50, false);
    CHECK(!o.motorReleased, "nach erneutem manual muss der Motor neu frei werden");
}

static void not_aus() {
    printf("NOT-AUS wirkt sofort\n");
    Vehicle v;
    v.setFenceValid(true);
    uint32_t t = 0;
    v.command(cmd("arm"), mk(t));
    v.command(cmd("manual"), mk(t));
    Outputs o = run(v, t, 1500, true, 0, 50, false);
    o = run(v, t, 100, true, 70, 80, false);
    CHECK(o.throttlePct == 70, "fährt");
    v.command(cmd("estop"), mk(t));
    o = v.tick(mk(t + 10, true, 70, 80));
    CHECK(o.throttlePct == 0 && o.rudderPct == 50 && !o.motorReleased, "schon im nächsten Takt Gas 0, Ruder Mitte");
    CmdResult r = v.command(cmd("manual"), mk(t));
    CHECK(!r.ok && r.err == Err::ESTOP_ACTIVE, "bei NOT-AUS kein manual");
    v.command(cmd("release"), mk(t));
    r = v.command(cmd("manual"), mk(t));
    CHECK(!r.ok && r.err == Err::NOT_ARMED, "nach release entschärft: manual braucht scharf");
    CHECK(hasEvent(v, EventType::ESTOP), "Ereignis estop gemeldet");
}

static void verbindungsverlust() {
    printf("Verbindungsverlust zum Dashboard (failsafe)\n");
    Config c;
    c.linkTimeoutMs = 5000;
    Vehicle v(c);
    v.setFenceValid(true);
    uint32_t t = 0;
    v.tick(mk(0, true, 0, 50, true));
    v.command(cmd("arm"), mk(t, true, 0, 50, true));
    v.command(cmd("manual"), mk(t, true, 0, 50, true));
    Outputs o = run(v, t, 1500, true, 0, 50, true);
    CHECK(o.motorReleased, "mit Verbindung frei");
    o = run(v, t, 70, true, 60, 50, true);
    CHECK(o.throttlePct == 60, "fährt");
    // Verbindung weg, aber noch innerhalb des Timeouts
    o = run(v, t, 3000, true, 60, 50, false);
    CHECK(v.armed() && o.throttlePct == 60, "innerhalb von linkTimeout noch keine Aktion");
    o = run(v, t, 2500, true, 60, 50, false);
    CHECK(!v.armed() && v.mode() == Mode::STOP && o.throttlePct == 0, "nach linkTimeout: Stopp und entschärft, trotz Fernsteuerung");
    CHECK(v.failsafeTriggered(), "failsafe gemerkt");
    // Verbindung kommt zurück: bleibt entschärft
    o = run(v, t, 200, true, 60, 50, true);
    CHECK(!v.armed() && v.mode() == Mode::STOP && o.throttlePct == 0, "Verbindung zurück: bleibt entschärft im Modus STOP");
    CHECK(hasEvent(v, EventType::FAILSAFE), "Ereignis failsafe gemeldet");
    // Boot ohne je eine Verbindung: kein failsafe
    Vehicle w;
    uint32_t t2 = 0;
    run(w, t2, 60000, true, 0, 50, false);
    CHECK(!w.failsafeTriggered(), "ohne je eine Verbindung kein failsafe");
}

static void werkstattmodus() {
    printf("Werkstattmodus (befristet, bis es die Dashboard-Anbindung gibt)\n");
    Config c;
    c.workshopManual = true;
    Vehicle v(c);
    uint32_t t = 0;
    CHECK(v.mode() == Mode::MANUAL && !v.armed() && v.workshop(), "startet im Modus MANUAL, nicht scharf");
    Outputs o = run(v, t, 1500, true, 0, 50, false);
    CHECK(o.motorReleased && o.escActive, "Fernsteuerung wird nach 1 s Gas unten frei");
    o = run(v, t, 50, true, 50, 60, false);
    CHECK(o.throttlePct == 50 && o.rudderPct == 60, "fährt mit der Fernsteuerung");
    v.command(cmd("estop", 0, 0, true), mk(t));
    o = run(v, t, 20, true, 50, 60, false);
    CHECK(v.mode() == Mode::ESTOP && o.throttlePct == 0, "lokaler NOT-AUS stoppt");
    v.command(cmd("release", 0, 0, true), mk(t));
    CmdResult r = v.command(cmd("manual", 0, 0, true), mk(t));
    CHECK(r.ok && v.mode() == Mode::MANUAL, "lokal wieder manual (Werkstatt), ohne scharf");
    // Die Verbindung zum Dashboard beendet den Werkstattmodus NICHT mehr (nur ein gelungenes arm)
    o = run(v, t, 1500, true, 0, 50, false);
    CHECK(o.motorReleased, "wieder frei");
    o = run(v, t, 50, true, 40, 50, true);
    CHECK(v.workshop() && v.mode() == Mode::MANUAL && o.throttlePct == 40, "Dashboard-Verbindung: Werkstattmodus bleibt, Funk fuehrt weiter");
    o = run(v, t, 20000, true, 40, 50, false);
    CHECK(v.workshop() && v.mode() == Mode::MANUAL, "im Werkstattmodus kein Verbindungs-Failsafe");
    // Neu: Sicherheitsbefehle und der Rueckweg nach Manuell vom Dashboard beenden den Werkstattmodus NICHT
    {
        Config c2; c2.workshopManual = true;
        Vehicle d(c2); uint32_t t2 = 0;
        run(d, t2, 1500, true, 0, 50, false);
        CmdResult q = d.command(cmd("stop", 1000000, 5000, false), mk(t2));
        CHECK(q.ok && d.mode() == Mode::STOP && d.workshop(), "Stopp vom Dashboard: Modus STOP, Werkstatt bleibt");
        q = d.command(cmd("manual", 1000000, 5000, false), mk(t2));
        CHECK(q.ok && d.mode() == Mode::MANUAL && d.workshop() && !d.armed(), "manual vom Dashboard geht im Werkstattmodus");
        q = d.command(cmd("estop", 1000000, 5000, false), mk(t2));
        q = d.command(cmd("release", 1000000, 5000, false), mk(t2));
        CHECK(q.ok && d.mode() == Mode::STOP && d.workshop(), "NOT-AUS freigeben vom Dashboard, Werkstatt bleibt");
        q = d.command(cmd("arm", 1000000, 5000, false), mk(t2));
        CHECK(!q.ok && q.err == Err::NO_FENCE && d.workshop(), "arm ohne Fahrgebiet scheitert, der Werkstattmodus bleibt");
        d.setFenceValid(true);
        q = d.command(cmd("arm", 1000000, 5000, false), mk(t2));
        CHECK(q.ok && d.armed() && !d.workshop(), "arm mit Fahrgebiet gelingt und beendet den Werkstattmodus");
        q = d.command(cmd("disarm", 1000000, 5000, false), mk(t2));
        q = d.command(cmd("manual", 1000000, 5000, false), mk(t2));
        CHECK(!q.ok && q.err == Err::NOT_ARMED, "danach braucht manual wieder scharf");
    }
    // Ohne Werkstattmodus (Standard) startet nichts
    Vehicle w;
    CHECK(w.mode() == Mode::STOP && !w.workshop(), "ohne Flag kein Werkstattmodus");
}

static void start_rth_soft() {
    puts("start, rth, soft");
    Config c; c.maxThrottlePct = 60;
    Vehicle v(c);
    Inputs in = mk(0);
    CmdResult r = v.command(cmd("start"), in);
    CHECK(!r.ok && r.err == Err::NOT_ARMED, "start ohne scharf: not_armed");
    v.setFenceValid(true);
    v.command(cmd("arm"), in);
    r = v.command(cmd("start"), in);
    CHECK(!r.ok && r.err == Err::NO_RUN, "start ohne Kurs: no_run");
    r = v.command(cmd("rth"), in);
    CHECK(!r.ok && r.err == Err::NO_RUN, "rth ohne Home: no_run");
    v.setMissionLoaded(true); v.setHomeSet(true);
    r = v.command(cmd("start"), in);
    CHECK(r.ok && v.mode() == Mode::AUTO, "start: Modus AUTO");
    // Sollwerte der Navigation, begrenzt auf maxThrottle
    Inputs t1 = mk(10, false, 0, 50, false); t1.navValid = true; t1.navThrottlePct = 80; t1.navRudderPct = 70;
    Outputs o = v.tick(t1);
    CHECK(o.escActive && o.motorReleased && o.throttlePct == 60 && o.rudderPct == 70, "AUTO: Navigation fuehrt, Gas begrenzt");
    t1.navValid = false;
    o = v.tick(t1);
    CHECK(o.throttlePct == 0 && o.rudderPct == 50, "AUTO ohne gueltigen Sollwert: Gas 0, Ruder Mitte");
    // die Fernsteuerung wirkt in AUTO nicht
    Inputs rc = mk(20, true, 90, 10, false); rc.navValid = true; rc.navThrottlePct = 30; rc.navRudderPct = 55;
    o = v.tick(rc);
    CHECK(o.throttlePct == 30 && o.rudderPct == 55, "Fernsteuerung wirkt in AUTO nicht");
    v.autoEnded(EventType::MISSION_DONE, "fertig");
    CHECK(v.mode() == Mode::STOP && v.armed() && hasEvent(v, EventType::MISSION_DONE), "Navigation meldet Ende: STOP, bleibt scharf");
    o = v.tick(mk(30));
    CHECK(o.throttlePct == 0, "danach Gas 0");
    r = v.command(cmd("rth"), in);
    CHECK(r.ok && v.mode() == Mode::RTH, "rth: Modus RTH");
    v.command(cmd("estop"), in);
    o = v.tick(mk(40));
    CHECK(v.mode() == Mode::ESTOP && o.throttlePct == 0, "NOT-AUS in RTH: sofort Gas 0");
    v.command(cmd("release"), in);
    r = v.command(cmd("start"), in);
    CHECK(!r.ok && r.err == Err::NOT_ARMED, "nach NOT-AUS wieder nicht scharf");
    // ohne Fahrgebiet
    Vehicle w; w.setMissionLoaded(true); w.setHomeSet(true);
    w.command(cmd("arm"), in);
    CHECK(!w.armed(), "ohne Fahrgebiet kein arm");
    // soft
    Config c3; c3.maxThrottlePct = 100; c3.softHoldMs = 3000;
    Vehicle s(c3); s.setFenceValid(true);
    s.command(cmd("arm"), in);
    r = s.command(cmd("setSoftSpeed", 1000000, 5000, false), mk(0));
    CHECK(!r.ok && r.err == Err::WRONG_MODE, "setSoftSpeed ausserhalb SOFT: wrong_mode");
    r = s.command(cmd("soft"), in);
    CHECK(r.ok && s.mode() == Mode::SOFT && s.softKmh() == 0, "soft: Tempo beim Eintritt 0");
    Command c1 = cmd("setSoftSpeed", 1000000, 5000, false); c1.value = 7.0f;
    Inputs si = mk(1000, true, 0, 50, false); si.rcRudderPct = 80;
    r = s.command(c1, si);
    CHECK(r.ok, "setSoftSpeed 7 km/h");
    o = s.tick(si);
    CHECK(std::fabs(o.throttlePct - 50.0f) < 0.1f && o.rudderPct == 80, "SOFT: 7 von 14 km/h = 50 % Gas, Ruder vom Sender");
    si.nowMs = 5000;
    o = s.tick(si);
    CHECK(o.throttlePct == 0 && s.mode() == Mode::SOFT, "ohne Erneuerung nach 3 s: Gas 0 (Modus bleibt)");
    c1.value = 20.0f;
    r = s.command(c1, mk(5000));
    CHECK(!r.ok && r.err == Err::INVALID_ARG, "Tempo ueber dem Maximum: invalid_arg");
    // Unbekannt und Namen
    r = s.command(cmd("gibtsnicht"), in);
    CHECK(!r.ok && r.err == Err::UNSUPPORTED, "unbekannter Befehl: unsupported");
    CHECK(strcmp(errName(Err::NO_FENCE), "no_fence") == 0 && strcmp(errName(Err::OUTSIDE_FENCE), "outside_fence") == 0 && strcmp(errName(Err::NO_ROUTE), "no_route") == 0, "Fehlernamen wie im Vertrag");
}

int main() {
    start_zustand();
    scharf_schalten();
    verfall();
    manuell_und_funk();
    not_aus();
    verbindungsverlust();
    werkstattmodus();
    start_rth_soft();
    printf("\n%d Prüfungen, %d Fehler\n", checks, fails);
    return fails ? 1 : 0;
}
