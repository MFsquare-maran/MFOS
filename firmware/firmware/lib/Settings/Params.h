// Params – Einstellungen des Boots mit Standardwert und Grenzen (reine Logik, am PC prüfbar).
//  Die Tabelle entspricht docs/schnittstelle.md Abschnitt 6 und dashboard/js/tune-defs.js (PARAM_DEFS).
//  Jeder Wert wird beim Setzen geprüft (Bereich); Ungültiges wird abgelehnt, der alte Wert bleibt.
//  Gespeichert wird in der INI-Datei auf der SD-Karte, Abschnitt [params].
#pragma once
#include <string>
#include "IniFile.h"

struct ParamDef { const char* key; double def, min, max; };

class Params {
public:
    Params();
    static int count();
    static const ParamDef& def(int i);
    static int indexOf(const std::string& key);       // -1 wenn unbekannt

    double get(const std::string& key) const;          // unbekannt -> 0
    // false und Wert unverändert, wenn Schlüssel unbekannt, Zahl ungültig, ausserhalb des Bereichs,
    // oder wenn der Abstand pumpOn - pumpOff unter 2 °C fiele.
    bool set(const std::string& key, double v);
    void resetDefaults();

    void loadFrom(const IniFile& ini);                 // nur gültige Werte übernehmen, Rest bleibt
    void saveTo(IniFile& ini) const;

private:
    double v_[32];
};

// Kühlpumpe, Modus auto: Hysterese nach der ESC-Temperatur.
//  Ein ab pumpOn, aus unter pumpOff. Ist die Temperatur ungültig (NaN oder ausserhalb -20 bis 120 °C),
//  läuft die Pumpe, solange der Motor Gas bekommt (sicherer Ersatz), sonst nicht.
bool pumpAutoWanted(double tempC, bool wasOn, bool motorActive, double pumpOn, double pumpOff);
