#include "Params.h"
#include <cmath>

// Reihenfolge fest: Index = Platz in v_. Nur Werte, die das Boot braucht oder weiterreicht.
static const ParamDef DEFS[] = {
    {"cruiseSpeed", 5.6, 1, 14},
    {"maxThrottle", 70, 20, 100},
    {"arriveRadius", 8, 2, 30},
    {"loop", 1, 0, 1},
    {"loopCount", 0, 0, 99},
    {"reserve", 25, 0, 80},
    {"linkTimeout", 10, 3, 120},
    {"pumpOn", 40, 20, 90},
    {"pumpOff", 33, 15, 85},
    {"pumpSpeed", 100, 0, 100},        // Regler 0 bis 100: 0 = aus, darueber laeuft die Pumpe mit 70 bis 100 % PWM (sie foerdert erst ab 70 %)
    {"telemetry", 1000, 100, 10000},
    {"battWarn", 14.4, 6, 17},
    {"battCrit", 13.8, 6, 17},
    {"battEmpty", 13.6, 6, 17},
    {"battFull", 16.8, 6, 17},
    {"battCap", 5000, 500, 20000},
    {"escWarn", 60, 30, 120},
    {"escCrit", 75, 30, 120},
    {"hullWarn", 45, 20, 80},
    {"dataLimit", 1000, 50, 20000},
};
static const int N = (int)(sizeof DEFS / sizeof DEFS[0]);

static std::string lowerKey(const std::string& k) {
    std::string r;
    for (char c : k) r += (char)((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
    return r;
}

Params::Params() { resetDefaults(); }
int Params::count() { return N; }
const ParamDef& Params::def(int i) { return DEFS[i]; }

int Params::indexOf(const std::string& key) {
    std::string lk = lowerKey(key);                    // Gross-/Kleinschreibung egal
    for (int i = 0; i < N; i++) if (lk == lowerKey(DEFS[i].key)) return i;
    return -1;
}

double Params::get(const std::string& key) const {
    int i = indexOf(key);
    return i < 0 ? 0 : v_[i];
}

bool Params::set(const std::string& key, double v) {
    int i = indexOf(key);
    if (i < 0 || !std::isfinite(v) || v < DEFS[i].min || v > DEFS[i].max) return false;
    if (i == indexOf("pumpOn") && v_[indexOf("pumpOff")] > v - 2.0) return false;
    if (i == indexOf("pumpOff") && v > v_[indexOf("pumpOn")] - 2.0) return false;
    v_[i] = v;
    return true;
}

void Params::resetDefaults() { for (int i = 0; i < N; i++) v_[i] = DEFS[i].def; }

void Params::loadFrom(const IniFile& ini) {
    // Das Paar pumpOn/pumpOff wird gemeinsam geprüft (sonst klemmt es an den Standardwerten)
    int iOn = indexOf("pumpOn"), iOff = indexOf("pumpOff");
    double on = ini.getNum("params.pumpon", v_[iOn]);
    double off = ini.getNum("params.pumpoff", v_[iOff]);
    if (on >= DEFS[iOn].min && on <= DEFS[iOn].max && off >= DEFS[iOff].min && off <= DEFS[iOff].max &&
        off <= on - 2.0) {
        v_[iOn] = on;
        v_[iOff] = off;
    }
    for (int i = 0; i < N; i++) {
        if (i == iOn || i == iOff) continue;
        std::string lk = "params." + lowerKey(DEFS[i].key);
        if (ini.has(lk)) set(DEFS[i].key, ini.getNum(lk, v_[i]));
    }
}

void Params::saveTo(IniFile& ini) const {
    for (int i = 0; i < N; i++) ini.setNum(std::string("params.") + DEFS[i].key, v_[i]);
}

bool pumpAutoWanted(double t, bool wasOn, bool motorActive, double pumpOn, double pumpOff) {
    if (!std::isfinite(t) || t < -20.0 || t > 120.0) return motorActive;
    if (t >= pumpOn) return true;
    if (t < pumpOff) return false;
    return wasOn;
}
