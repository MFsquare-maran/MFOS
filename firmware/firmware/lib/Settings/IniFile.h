// IniFile – minimaler INI-Leser/-Schreiber (reine Logik, ohne Arduino, am PC prüfbar).
//  Format:  [abschnitt]  schluessel = wert   (Kommentar: Zeile beginnt mit ; oder #)
//  Schlüssel werden intern klein geschrieben als "abschnitt.schluessel" gespeichert.
//  Die Reihenfolge bleibt erhalten.
#pragma once
#include <string>
#include <vector>

class IniFile {
public:
    // Liest Text (LF oder CRLF). Fehlerhafte Zeilen werden gezählt und übersprungen, nie abgebrochen.
    // Rückgabe: Anzahl überhörter Zeilen.
    int parse(const std::string& text);
    std::string serialize() const;          // schreibt gruppiert nach Abschnitt

    bool has(const std::string& key) const;
    std::string get(const std::string& key, const std::string& def = "") const;
    double getNum(const std::string& key, double def) const;
    void set(const std::string& key, const std::string& value);
    void setNum(const std::string& key, double value);
    void remove(const std::string& key);
    size_t size() const { return items_.size(); }

private:
    std::vector<std::pair<std::string, std::string>> items_;
    int find(const std::string& key) const;
};
