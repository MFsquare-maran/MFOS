#pragma once
// ===================================================================
//  Vehicle  –  die Sicherheitsschicht des Boots (reine Logik, ohne Arduino, am PC testbar)
//
//  EINE Stelle entscheidet, ob und wie Gas und Ruder bewegt werden: scharf, NOT-AUS, Modus, Funk, Verbindung zum Dashboard.
//  Alles, was den ESC oder den Servo bewegt, kommt aus tick() (Outputs). Direktes Schreiben an ESC oder Servo ausserhalb ist ein Fehler.
//  Regeln: docs/schnittstelle.md (Grundregeln, Abschnitt 5 Befehle, Abschnitt 9 Sicherheitsanforderungen) und CLAUDE.md «Sicherheitsregeln».
//
//  Umgesetzt (Stand 30.11., nicht auf dem ESP gebaut, am PC geprüft):
//    Befehle arm, disarm, manual, stop, estop, release mit Vorbedingungen, Fehlercodes, Verfall (ts/ttl_ms)
//    Nach dem Start: nicht scharf, Modus STOP. NOT-AUS wirkt sofort, release lässt entschärft.
//    Ohne Fahrgebiet kein Scharfschalten. Funkverlust und Gas-oben-Sperre im Modus MANUAL. Verbindungsverlust zum Dashboard (failsafe).
//    start, rth, soft, setSoftSpeed (30.11.): Modus AUTO/RTH/SOFT. Die Sollwerte kommen von aussen (lib/Nav, Inputs.nav*), hier gelten nur die Schranken:
//    scharf, kein NOT-AUS, Fahrgebiet gueltig, Kurs geladen, maxThrottle. Soft-Tempo verfaellt nach softHoldMs ohne Erneuerung.
//  Noch NICHT umgesetzt: Testmodus, Tuning (Befehle antworten «unsupported»).
//
//  Werkstattmodus (befristet): Solange noch nie eine Dashboard-Verbindung da war UND cfg.workshopManual gesetzt ist, startet das Boot im
//  Modus MANUAL ohne Scharfschalten, damit man an Land mit der Fernsteuerung fahren kann. Sobald die erste Dashboard-Verbindung da ist,
//  endet er für immer bis zum nächsten Start (Modus STOP, nicht scharf). Mit der Dashboard-Anbindung gehört das Flag auf false.
// ===================================================================
#include <stdint.h>
#include <string.h>

namespace vehicle {

enum class Mode : uint8_t { STOP = 0, MANUAL, SOFT, AUTO, RTH, TUNE, ESTOP };

// Fehlercodes wie in docs/schnittstelle.md Abschnitt 5 (dazu no_fence)
enum class Err : uint8_t {
    NONE = 0, NO_RUN, WRONG_MODE, EXPIRED, NOT_ARMED, ARMED, ESTOP_ACTIVE, NOT_STOPPED, TEST_INACTIVE, TEST_ACTIVE,
    OFFLINE_LINK, INVALID_ARG, NO_WIFI, BUSY, UNSUPPORTED, NO_FENCE, OUTSIDE_FENCE, NO_ROUTE
};

enum class EventType : uint8_t { NONE = 0, ARMED, DISARMED, ESTOP, ESTOP_RELEASED, STOPPED, FAILSAFE, WORKSHOP_ENDED, MISSION_STARTED, MISSION_DONE, HOME_REACHED, GEOFENCE_EXIT };

struct Event {
    EventType type = EventType::NONE;
    char reason[24] = {0};
};

struct Config {
    uint32_t linkTimeoutMs = 10000;       // Dashboard schweigt länger: failsafe (Parameter linkTimeout)
    float    maxThrottlePct = 100.0f;     // Gas darf nie darüber (Parameter maxThrottle); gilt auch bei der Fernsteuerung
    float    releasePct = 5.0f;           // Gashebel höchstens so hoch, damit der Motor frei wird
    uint32_t releaseHoldMs = 1000;        // so lange muss er so stehen
    bool     workshopManual = false;      // befristeter Werkstattmodus (siehe oben)
    float    fullThrottleKmh = 14.0f;     // ANNAHME: Tempo bei 100 % Gas (Soft-Tempo -> Gas), nicht gemessen
    uint32_t softHoldMs = 3000;           // Soft-Tempo gilt so lange nach dem letzten setSoftSpeed, danach Gas 0
};

// Befehl wie vom Dashboard: id, Name, ts (UTC ms) und ttl_ms. local = von der Konsole am Boot (kein Zeitstempel).
struct Command {
    const char* name = "";
    int64_t     tsMs = 0;
    uint32_t    ttlMs = 0;
    bool        local = false;
    float       value = 0;          // Zahlenargument (setSoftSpeed: km/h)
};

struct CmdResult {
    bool ok = false;
    Err  err = Err::NONE;
};

struct Inputs {
    uint32_t nowMs = 0;        // monotone Zeit des Boots
    int64_t  utcMs = 0;        // UTC in ms seit 1970, 0 = Uhr nicht gesetzt
    bool     rcSignal = false; // gültiges Funksignal
    float    rcThrottlePct = 0;
    float    rcRudderPct = 50;
    bool     linkUp = false;   // Verbindung zum Dashboard steht (Server meldet sich)
    bool     navValid = false; // Sollwert der Navigation (lib/Nav) gueltig
    float    navThrottlePct = 0;
    float    navRudderPct = 50;
};

struct Outputs {
    bool  escActive = false;   // ESC und Servo dürfen ein Signal bekommen (einmal true, bleibt true bis zum Neustart)
    float throttlePct = 0;     // an den ESC
    float rudderPct = 50;      // an den Servo
    bool  motorReleased = false;
};

const char* errName(Err e);
const char* modeName(Mode m);

class Vehicle {
public:
    explicit Vehicle(const Config& cfg = Config());

    // Fahrgebiet ist gesetzt und gültig (ohne Fahrgebiet kein Scharfschalten)
    void setFenceValid(bool valid) { fenceValid_ = valid; }
    // Kurs geladen / Home gesetzt (Voraussetzung fuer start und rth)
    void setMissionLoaded(bool v) { missionLoaded_ = v; }
    void setHomeSet(bool v) { homeSet_ = v; }
    // Die Navigation meldet das Ende (Mission fertig, Home erreicht, Fahrgebiet verlassen, kein Kurs ...): Modus STOP, bleibt scharf
    void autoEnded(EventType ev, const char* reason);
    float softKmh() const { return softKmh_; }

    CmdResult command(const Command& cmd, const Inputs& in);
    Outputs   tick(const Inputs& in);          // alle 10 ms aufrufen

    bool armed() const { return armed_; }
    bool estopActive() const { return estop_; }
    Mode mode() const { return mode_; }
    bool workshop() const { return workshop_; }
    bool motorReleased() const { return motorReleased_; }
    bool failsafeTriggered() const { return failsafe_; }
    Event popEvent();                          // nächstes Ereignis (type NONE = keins)
    void setMaxThrottle(float pct) { cfg_.maxThrottlePct = pct < 0 ? 0 : (pct > 100 ? 100 : pct); }
    void setLinkTimeout(uint32_t ms) { cfg_.linkTimeoutMs = ms; }

private:
    Config cfg_;
    bool   armed_ = false, estop_ = false, fenceValid_ = false, workshop_ = false, missionLoaded_ = false, homeSet_ = false;
    float  softKmh_ = 0; uint32_t softMs_ = 0;
    Mode   mode_ = Mode::STOP;
    bool   motorReleased_ = false, escActive_ = false, failsafe_ = false;
    bool   linkEver_ = false;
    uint32_t lastLinkMs_ = 0;
    bool   lowActive_ = false;
    uint32_t lowSinceMs_ = 0;

    static constexpr int QN = 8;
    Event  q_[QN];
    int    qHead_ = 0, qTail_ = 0;

    void push(EventType t, const char* reason);
    void toStop(const char* reason, bool disarm);
    void endWorkshop();
    bool safeCommand(const char* n) const;
};

}  // namespace vehicle
