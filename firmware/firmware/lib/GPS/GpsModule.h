#pragma once

#include <Arduino.h>
#include <TinyGPSPlus.h>

// GPS-Klasse für den u-blox M8N auf UART2 (GPIO21 RX, GPIO22 TX).
//
// begin() startet die UART, update() schiebt die empfangenen Bytes in
// TinyGPSPlus und aktualisiert die zwischengespeicherten Werte. update()
// muss oft aufgerufen werden (im Task), sonst läuft der UART-Puffer über
// und es gehen NMEA-Sätze verloren.
//
// configure() stellt den Empfänger beim Start ein (Rate, Baudrate, nur GGA + RMC, Fahrzeugmodell «See»).
// Das Modul speichert nichts davon (Einstellung gilt bis zum Ausschalten), also nach jedem Start aufrufen.
// Gemessen (Test-Firmware, 30.11.): 9600 Baud, 5 Hz und 10 Hz bei 38400 Baud laufen ohne Prüfsummenfehler; bei 10 Hz und
// 38400 Baud ist die Leitung mit allen Sätzen voll. Die Wirkung der Sätze-Auswahl und des Modells «See» ist am M8N noch nicht gemessen.
class GpsModule {
public:
    explicit GpsModule(HardwareSerial& serial = Serial2);

    // UART starten. rx/tx sind die ESP32-Pins (rx <- GPS-TX, tx -> GPS-RX).
    void begin(uint8_t rx, uint8_t tx);

    // Empfänger einstellen. Sucht erst den Empfänger bei 9600 Baud (Auslieferung), dann bei der Zielbaudrate, schickt
    // UBX-Befehle und prüft danach, dass noch gültige Sätze ankommen. Gelingt das nicht, bleibt oder geht er auf 9600 Baud, 1 Hz.
    // Blockiert bis zu etwa 6 s, nur im setup() aufrufen. Rückgabe true, wenn der Empfänger antwortet und die Einstellung greift.
    bool configure(float rateHz = 5.0f, uint32_t baud = 38400);

    // Empfangene Bytes parsen und Werte aktualisieren. Oft aufrufen.
    void update();

    double  getLat();          // Breitengrad
    double  getLon();          // Längengrad
    float   getSpeedMs();      // Geschwindigkeit [m/s]
    float   getSpeedKmh();     // Geschwindigkeit [km/h]
    float   getCourse();       // Kurs über Grund [°]
    uint8_t getSats();         // Anzahl Satelliten
    float   getHdop();         // HDOP (klein ist gut), -1 = ungültig
    float   getAltitude();     // Höhe [m]
    bool    hasFix();          // true, wenn Position gültig und frisch
    uint32_t getBaud() const { return _baud; }
    float   getRateHz() const { return _rateHz; }
    uint32_t getCharsProcessed() { return _gps.charsProcessed(); }
    uint32_t getFailedChecksums() { return _gps.failedChecksum(); }

private:
    TinyGPSPlus     _gps;
    HardwareSerial& _serial;
    uint8_t  _rx = 21, _tx = 22;
    uint32_t _baud = BAUD;
    float    _rateHz = 1.0f;

    double  _lat, _lon;
    float   _speedMs, _speedKmh;
    float   _course;
    uint8_t _sats;

    static constexpr uint32_t BAUD           = 9600;   // M8N-Default
    static constexpr uint32_t FIX_TIMEOUT_MS = 5000;   // danach gilt Fix als alt

    void openUart(uint32_t baud);
    bool dataFlowing(uint32_t ms);                      // kommen in ms gültige NMEA-Sätze an?
    void ubxSend(uint8_t cls, uint8_t id, const uint8_t* payload, uint16_t len);
    void setNmeaMinimal();                              // nur GGA und RMC
    void setModelSea();                                 // Fahrzeugmodell «See» (UBX-CFG-NAV5)
    void setRate(float hz);                             // Messrate (UBX-CFG-RATE)
    void setBaud(uint32_t baud);                        // Baudrate des M8N (UBX-CFG-PRT), schaltet die eigene UART mit
    void restoreDefaults();                             // 9600 Baud, 1 Hz, alle Sätze, Standardmodell
};
