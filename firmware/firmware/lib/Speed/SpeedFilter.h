// SpeedFilter – Tempo aus GPS, mit Stillstandserkennung durch die IMU (Stufe 1, reine Logik, am PC pruefbar).
//
//  Das GPS (u-blox M8N) hat im Stillstand ein Rauschen von etwa 0,3 bis 1 km/h. Die IMU erkennt den Stillstand sicherer:
//  Steht das Boot, drehen sich die Gyros kaum und der Beschleunigungssensor misst nur die Erdbeschleunigung (kaum Schwankung).
//  Regeln:
//   - "Ruhig": Gyro-Betrag und Schwankung des Beschleunigungsbetrags liegen eine Weile unter den Schwellen.
//   - "Steht": ruhig, kein Gas (Befehl unter 3 %) und GPS-Tempo unter 1,5 km/h. Dann ist das Tempo 0.
//     Ein Treiben unter 1,5 km/h ohne Gas wird dabei als 0 gemeldet (bewusst, nicht von Rauschen zu unterscheiden).
//   - Schlechter Empfang (wenige Satelliten oder HDOP hoch): GPS-Tempo unter 1 km/h gilt als 0.
//   - Sonst: leichter Tiefpass auf das GPS-Tempo.
//   - Ohne GPS-Fix: kein gueltiges Tempo (valid() ist false), es wird nichts erfunden.
//  Stufe 2 (Beschleunigung mit dem GPS verschmelzen) braucht Aufzeichnungen vom Wasser und kommt spaeter.
#pragma once
#include <stdint.h>

class SpeedFilter {
public:
    struct Config {
        float gyroQuietDps = 3.0f;       // Gyro-Betrag (Grad/s), darunter ist es ruhig
        float accelQuietG = 0.03f;       // Schwankung des Beschleunigungsbetrags (g), darunter ist es ruhig
        float stillGasPct = 3.0f;        // Gasbefehl darunter zaehlt als "kein Gas"
        float stillMaxKmh = 1.5f;        // GPS-Tempo darunter darf als Stillstand gelten (Eintritt)
        float stillExitKmh = 3.0f;       // erst darueber endet der Stillstand (Hysterese: einzelne Rauschspitzen stoeren nicht)
        uint32_t stillHoldMs = 1500;     // so lange muss alles zutreffen
        float poorMaxKmh = 1.0f;         // bei schlechtem Empfang gilt GPS-Tempo darunter als 0
        int   poorSats = 6;              // weniger Satelliten = schlecht
        float poorHdop = 2.5f;           // HDOP darueber = schlecht
        float smoothTauMs = 600.0f;      // Zeitkonstante des Tiefpasses
    };

    SpeedFilter() {}
    explicit SpeedFilter(const Config& c) : cfg_(c) {}

    // Etwa alle 100 bis 250 ms aufrufen. gyroDps und accelG sind die Betraege aus der IMU (g = 1 im Stand).
    void update(uint32_t nowMs, bool gpsFix, float gpsKmh, int sats, float hdop, float gasPct, float gyroDps, float accelG);

    bool  valid() const { return valid_; }
    float kmh() const { return kmh_; }           // gefiltertes Tempo, nur wenn valid()
    bool  still() const { return still_; }       // Stillstand erkannt
    bool  quiet() const { return quiet_; }       // IMU ruhig

private:
    Config   cfg_;
    bool     valid_ = false, still_ = false, quiet_ = false, init_ = false;
    float    kmh_ = 0, gyroEma_ = 0, accDevEma_ = 0;
    uint32_t lastMs_ = 0, stillSinceMs_ = 0;
    bool     stillCandidate_ = false;
};
