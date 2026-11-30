// SdStore – INI-Datei auf der SD-Karte (TF-Karte der T-A7670G). Nur Arduino, am PC nicht prüfbar.
//  Pins MISO 2, MOSI 15, SCLK 14, CS 13 (pins.h). Karte FAT32, höchstens 32 GB.
//  Die Datei /mfos.ini enthält Parameter, Sensor-Abgleich und WLAN-Zugang. Sie liegt im Klartext auf der Karte:
//  wer die Karte hat, hat das WLAN-Passwort. Das Passwort wird nie angezeigt, protokolliert oder zurückgesendet.
//  Speichern geht über eine Zwischendatei (/mfos.tmp), damit ein Stromausfall die Datei nicht halb leer lässt.
#pragma once
#include <Arduino.h>
#include "IniFile.h"
#include <vector>
#include <string>

class SdStore {
public:
    // Pins kommen von aussen (include/pins.h ist fuer Bibliotheken nicht sichtbar).
    // true, wenn eine Karte erkannt wurde (auch ohne Datei)
    bool begin(int sclk, int miso, int mosi, int cs);
    bool ready() const { return ready_; }
    bool load(IniFile& ini);              // false, wenn keine Karte oder keine Datei; ini bleibt dann unverändert
    bool save(const IniFile& ini);        // false bei Fehler, die alte Datei bleibt dann erhalten
    uint64_t sizeMB() const;
    // Allgemeine Dateien (Fahrgebiet, Kurse). Pfade beginnen mit /; schreiben geht ueber eine Zwischendatei (/.tmp), nie halb.
    bool readText(const char* path, std::string& out, size_t maxBytes = 65536);
    bool writeText(const char* path, const std::string& text);
    bool removeFile(const char* path);
    bool exists(const char* path);
    bool makeDir(const char* path);
    // Namen der Dateien in einem Ordner (ohne Pfad), hoechstens maxN
    bool listDir(const char* dir, std::vector<std::string>& names, size_t maxN = 100);
private:
    bool ready_ = false;
};
