#include "Vehicle.h"

namespace vehicle {

const char* errName(Err e) {
    switch (e) {
        case Err::NONE:          return "";
        case Err::NO_RUN:        return "no_run";
        case Err::WRONG_MODE:    return "wrong_mode";
        case Err::EXPIRED:       return "expired";
        case Err::NOT_ARMED:     return "not_armed";
        case Err::ARMED:         return "armed";
        case Err::ESTOP_ACTIVE:  return "estop_active";
        case Err::NOT_STOPPED:   return "not_stopped";
        case Err::TEST_INACTIVE: return "test_inactive";
        case Err::TEST_ACTIVE:   return "test_active";
        case Err::OFFLINE_LINK:  return "offline_link";
        case Err::INVALID_ARG:   return "invalid_arg";
        case Err::NO_WIFI:       return "no_wifi";
        case Err::BUSY:          return "busy";
        case Err::UNSUPPORTED:   return "unsupported";
        case Err::NO_FENCE:      return "no_fence";
        case Err::OUTSIDE_FENCE: return "outside_fence";
        case Err::NO_ROUTE:      return "no_route";
    }
    return "";
}

const char* modeName(Mode m) {
    switch (m) {
        case Mode::STOP:   return "STOP";
        case Mode::MANUAL: return "MANUAL";
        case Mode::SOFT:   return "SOFT";
        case Mode::AUTO:   return "AUTO";
        case Mode::RTH:    return "RTH";
        case Mode::TUNE:   return "TUNE";
        case Mode::ESTOP:  return "ESTOP";
    }
    return "?";
}

Vehicle::Vehicle(const Config& cfg) : cfg_(cfg) {
    workshop_ = cfg.workshopManual;
    mode_ = workshop_ ? Mode::MANUAL : Mode::STOP;      // sonst gilt nach dem Start: nicht scharf, STOP
}

void Vehicle::push(EventType t, const char* reason) {
    int next = (qHead_ + 1) % QN;
    if (next == qTail_) {
        qTail_ = (qTail_ + 1) % QN;                     // voll: ältestes Ereignis verwerfen
    }
    q_[qHead_].type = t;
    strncpy(q_[qHead_].reason, reason ? reason : "", sizeof(q_[qHead_].reason) - 1);
    q_[qHead_].reason[sizeof(q_[qHead_].reason) - 1] = 0;
    qHead_ = next;
}

Event Vehicle::popEvent() {
    Event e;
    if (qTail_ != qHead_) {
        e = q_[qTail_];
        qTail_ = (qTail_ + 1) % QN;
    }
    return e;
}

// Befehle, die nur in die sichere Richtung wirken: sie werden auch ausgeführt, wenn sie abgelaufen sind oder die Uhr nicht gesetzt ist
bool Vehicle::safeCommand(const char* n) const {
    return strcmp(n, "stop") == 0 || strcmp(n, "estop") == 0 || strcmp(n, "disarm") == 0;
}

void Vehicle::toStop(const char* reason, bool disarm) {
    mode_ = estop_ ? Mode::ESTOP : Mode::STOP;
    motorReleased_ = false;
    lowActive_ = false;
    if (disarm && armed_) {
        armed_ = false;
        push(EventType::DISARMED, reason);
    }
}

void Vehicle::endWorkshop() {
    if (!workshop_) return;
    workshop_ = false;
    mode_ = estop_ ? Mode::ESTOP : Mode::STOP;
    motorReleased_ = false;
    lowActive_ = false;
    armed_ = false;
    push(EventType::WORKSHOP_ENDED, "dashboard");
}

CmdResult Vehicle::command(const Command& cmd, const Inputs& in) {
    CmdResult r;
    const char* n = cmd.name ? cmd.name : "";

    // Ein Befehl vom Dashboard, der etwas freigibt oder startet, beendet den Werkstattmodus (ab dann gilt: scharf nur mit Fahrgebiet).
    // Sicherheitsbefehle (stop, estop, disarm), der Rueckweg in den Funkmodus (manual, release) und ein gescheiterter Scharf-Versuch beenden ihn nicht (arm beendet ihn erst, wenn es gelingt): sie geben nichts frei,
    // was nicht schon seit dem Start frei war. So kommt man nach einem Stopp aus dem Dashboard wieder in Manuell.
    if (!cmd.local && !safeCommand(n) && strcmp(n, "manual") != 0 && strcmp(n, "release") != 0 && strcmp(n, "arm") != 0) {
        endWorkshop();
    }

    // Verfall: nur für Befehle, die etwas freigeben oder starten
    if (!cmd.local && !safeCommand(n)) {
        if (in.utcMs == 0) {
            r.err = Err::EXPIRED;                       // Uhr nicht gesetzt: Alter nicht prüfbar, nichts ausführen
            return r;
        }
        if (cmd.ttlMs > 0 && (in.utcMs - cmd.tsMs) > (int64_t)cmd.ttlMs) {
            r.err = Err::EXPIRED;
            return r;
        }
    }

    const char* src = cmd.local ? "boat" : "dashboard";

    if (strcmp(n, "estop") == 0) {
        estop_ = true;
        armed_ = false;
        mode_ = Mode::ESTOP;
        motorReleased_ = false;
        lowActive_ = false;
        push(EventType::ESTOP, src);
        r.ok = true;
    } else if (strcmp(n, "release") == 0) {
        if (!estop_) {
            r.err = Err::WRONG_MODE;
        } else {
            estop_ = false;
            mode_ = Mode::STOP;                         // bleibt entschärft
            push(EventType::ESTOP_RELEASED, src);
            r.ok = true;
        }
    } else if (strcmp(n, "stop") == 0) {
        toStop(src, false);
        push(EventType::STOPPED, src);
        r.ok = true;
    } else if (strcmp(n, "disarm") == 0) {
        toStop(src, true);
        r.ok = true;
    } else if (strcmp(n, "arm") == 0) {
        if (estop_) {
            r.err = Err::ESTOP_ACTIVE;
        } else if (armed_) {
            r.err = Err::ARMED;
        } else if (!fenceValid_) {
            r.err = Err::NO_FENCE;                      // ohne Fahrgebiet kein Scharfschalten
        } else {
            endWorkshop();                              // ab hier gilt der Normalbetrieb (scharf nur mit Fahrgebiet)
            armed_ = true;
            push(EventType::ARMED, src);
            r.ok = true;
        }
    } else if (strcmp(n, "manual") == 0) {
        if (estop_) {
            r.err = Err::ESTOP_ACTIVE;
        } else if (mode_ == Mode::TUNE) {
            r.err = Err::WRONG_MODE;
        } else if (!armed_ && !workshop_) {
            r.err = Err::NOT_ARMED;
        } else {
            mode_ = Mode::MANUAL;
            motorReleased_ = false;                     // Motor muss neu frei werden (Gashebel unten)
            lowActive_ = false;
            r.ok = true;
        }
    } else if (strcmp(n, "start") == 0 || strcmp(n, "rth") == 0) {
        bool rth = (n[0] == 'r');
        if (estop_) {
            r.err = Err::ESTOP_ACTIVE;
        } else if (mode_ == Mode::TUNE) {
            r.err = Err::WRONG_MODE;
        } else if (!armed_) {
            r.err = Err::NOT_ARMED;
        } else if (!fenceValid_) {
            r.err = Err::NO_FENCE;                      // ohne Fahrgebiet weder Start noch Return Home
        } else if (rth ? !homeSet_ : !missionLoaded_) {
            r.err = Err::NO_RUN;                        // kein Home bzw. kein Kurs
        } else {
            mode_ = rth ? Mode::RTH : Mode::AUTO;
            motorReleased_ = true;                      // die Navigation gibt Gas; die Gashebel-Sperre gilt nur fuer die Fernsteuerung
            escActive_ = true;
            lowActive_ = false;
            if (!rth) push(EventType::MISSION_STARTED, src);
            r.ok = true;
        }
    } else if (strcmp(n, "soft") == 0) {
        if (estop_) {
            r.err = Err::ESTOP_ACTIVE;
        } else if (mode_ == Mode::TUNE) {
            r.err = Err::WRONG_MODE;
        } else if (!armed_) {
            r.err = Err::NOT_ARMED;
        } else {
            mode_ = Mode::SOFT;
            softKmh_ = 0; softMs_ = 0;                  // Tempo beim Eintritt 0
            motorReleased_ = true; escActive_ = true; lowActive_ = false;
            r.ok = true;
        }
    } else if (strcmp(n, "setSoftSpeed") == 0) {
        if (mode_ != Mode::SOFT) {
            r.err = Err::WRONG_MODE;
        } else if (!(cmd.value >= 0.0f) || cmd.value > cfg_.fullThrottleKmh) {
            r.err = Err::INVALID_ARG;
        } else {
            softKmh_ = cmd.value; softMs_ = in.nowMs; r.ok = true;
        }
    } else {
        r.err = Err::UNSUPPORTED;
    }
    return r;
}

void Vehicle::autoEnded(EventType ev, const char* reason) {
    if (mode_ != Mode::AUTO && mode_ != Mode::RTH) return;
    toStop(reason, false);
    push(ev, reason);
}

Outputs Vehicle::tick(const Inputs& in) {
    // Verbindung zum Dashboard
    if (in.linkUp) {
        linkEver_ = true;
        lastLinkMs_ = in.nowMs;
        failsafe_ = false;                              // der Werkstattmodus endet NICHT mehr durch die Verbindung, sondern erst durch ein gelungenes arm
    }

    // Verbindungsverlust: das Dashboard hat sich gemeldet und schweigt jetzt zu lange -> Stopp und entschärfen
    if (!workshop_ && !in.linkUp && linkEver_ && (uint32_t)(in.nowMs - lastLinkMs_) > cfg_.linkTimeoutMs) {
        bool aktiv = armed_ || (mode_ != Mode::STOP && mode_ != Mode::ESTOP);
        if (aktiv && !failsafe_) {
            failsafe_ = true;
            toStop("failsafe", true);
            push(EventType::FAILSAFE, "link");
        }
    }

    // Fernsteuerung nur im Modus MANUAL (scharf, oder Werkstattmodus), nie bei NOT-AUS
    bool manualOk = (mode_ == Mode::MANUAL) && (armed_ || workshop_) && !estop_;
    if (!manualOk || !in.rcSignal) {
        motorReleased_ = false;                         // Funkverlust oder Modus weg: Freigabe verfällt
        lowActive_ = false;
    } else if (!motorReleased_) {
        if (in.rcThrottlePct <= cfg_.releasePct) {
            if (!lowActive_) {
                lowActive_ = true;
                lowSinceMs_ = in.nowMs;
            }
            if ((uint32_t)(in.nowMs - lowSinceMs_) >= cfg_.releaseHoldMs) {
                motorReleased_ = true;
                escActive_ = true;                      // ab jetzt darf der ESC ein Signal bekommen
            }
        } else {
            lowActive_ = false;                         // Gashebel nicht unten: Freigabe von vorn
        }
    }

    Outputs out;
    out.escActive = escActive_;
    out.motorReleased = motorReleased_;
    bool autoMode = (mode_ == Mode::AUTO || mode_ == Mode::RTH) && armed_ && !estop_;
    bool softMode = (mode_ == Mode::SOFT) && armed_ && !estop_;
    if (!autoMode && !softMode && (mode_ == Mode::AUTO || mode_ == Mode::RTH || mode_ == Mode::SOFT)) {
        // Modus ohne scharf/mit NOT-AUS kann nicht bestehen (Sicherheitsnetz)
        mode_ = estop_ ? Mode::ESTOP : Mode::STOP; motorReleased_ = false;
    }
    if (autoMode) {
        out.motorReleased = true;
        if (in.navValid) {
            float t = in.navThrottlePct; if (t < 0.0f) t = 0.0f; if (t > cfg_.maxThrottlePct) t = cfg_.maxThrottlePct;
            float ru = in.navRudderPct; if (ru < 0.0f) ru = 0.0f; if (ru > 100.0f) ru = 100.0f;
            out.throttlePct = t; out.rudderPct = ru;
        }                                       // sonst Gas 0 und Ruder Mitte (Standard von Outputs)
    } else if (softMode) {
        out.motorReleased = true;
        bool fresh = softMs_ != 0 && (uint32_t)(in.nowMs - softMs_) <= cfg_.softHoldMs;
        float t = fresh ? softKmh_ / cfg_.fullThrottleKmh * 100.0f : 0.0f;
        if (t > cfg_.maxThrottlePct) t = cfg_.maxThrottlePct;
        out.throttlePct = t;
        if (in.rcSignal) { float ru = in.rcRudderPct; if (ru < 0.0f) ru = 0.0f; if (ru > 100.0f) ru = 100.0f; out.rudderPct = ru; }
    } else if (manualOk && in.rcSignal && motorReleased_) {
        float t = in.rcThrottlePct;
        if (t < 0.0f) t = 0.0f;
        if (t > cfg_.maxThrottlePct) t = cfg_.maxThrottlePct;   // Schranke im Boot
        float ru = in.rcRudderPct;
        if (ru < 0.0f) ru = 0.0f;
        if (ru > 100.0f) ru = 100.0f;
        out.throttlePct = t;
        out.rudderPct = ru;
    }
    return out;
}

}  // namespace vehicle
