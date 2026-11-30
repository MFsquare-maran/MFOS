#include "GpsModule.h"

GpsModule::GpsModule(HardwareSerial& serial)
    : _serial(serial),
      _lat(0.0), _lon(0.0),
      _speedMs(0.0f), _speedKmh(0.0f),
      _course(0.0f),
      _sats(0) {
}

void GpsModule::begin(uint8_t rx, uint8_t tx) {
    _rx = rx;
    _tx = tx;
    _baud = BAUD;
    _rateHz = 1.0f;
    openUart(BAUD);
}

void GpsModule::openUart(uint32_t baud) {
    _serial.end();
    _serial.begin(baud, SERIAL_8N1, _rx, _tx);
}

// Kommen innerhalb von ms mindestens zwei gültige NMEA-Sätze an? (liest und parst dabei)
bool GpsModule::dataFlowing(uint32_t ms) {
    uint32_t p0 = _gps.passedChecksum();
    uint32_t t0 = millis();
    while (millis() - t0 < ms) {
        while (_serial.available() > 0) {
            _gps.encode(_serial.read());
        }
        if (_gps.passedChecksum() >= p0 + 2) {
            return true;
        }
        delay(2);
    }
    return false;
}

void GpsModule::ubxSend(uint8_t cls, uint8_t id, const uint8_t* payload, uint16_t len) {
    uint8_t head[6] = {0xB5, 0x62, cls, id, (uint8_t)(len & 0xFF), (uint8_t)(len >> 8)};
    uint8_t ckA = 0, ckB = 0;
    for (int i = 2; i < 6; i++) { ckA += head[i]; ckB += ckA; }
    for (uint16_t i = 0; i < len; i++) { ckA += payload[i]; ckB += ckA; }
    _serial.write(head, 6);
    _serial.write(payload, len);
    _serial.write(ckA);
    _serial.write(ckB);
    _serial.flush();
    delay(20);
}

// NMEA-Sätze ein-/ausschalten (UBX-CFG-MSG, UART1). ids: GGA 0, GLL 1, GSA 2, GSV 3, RMC 4, VTG 5

void GpsModule::setNmeaMinimal() {
    const uint8_t ids[6]  = {0, 1, 2, 3, 4, 5};
    const bool    an[6]   = {true, false, false, false, true, false};   // nur GGA (Position, Satelliten, HDOP) und RMC (Tempo, Kurs, Datum)
    for (int i = 0; i < 6; i++) {
        uint8_t p[8] = {0xF0, ids[i], 0, (uint8_t)(an[i] ? 1 : 0), 0, 0, 0, 0};
        ubxSend(0x06, 0x01, p, 8);
    }
}

void GpsModule::setModelSea() {
    uint8_t p[36] = {0};
    p[0] = 0x01;      // Maske: nur das Fahrzeugmodell
    p[2] = 5;         // 5 = See
    ubxSend(0x06, 0x24, p, 36);
}

void GpsModule::setRate(float hz) {
    if (hz < 1.0f) hz = 1.0f;
    if (hz > 10.0f) hz = 10.0f;
    uint16_t ms = (uint16_t)(1000.0f / hz + 0.5f);
    uint8_t p[6] = {(uint8_t)(ms & 0xFF), (uint8_t)(ms >> 8), 1, 0, 1, 0};   // Messrate, 1 Lösung je Messung, Zeitbezug GPS
    ubxSend(0x06, 0x08, p, 6);
    _rateHz = hz;
}

void GpsModule::setBaud(uint32_t baud) {
    uint8_t p[20] = {0};
    p[0] = 1;                                                   // UART1
    p[4] = 0xD0; p[5] = 0x08;                                   // 8N1
    p[8] = (uint8_t)(baud & 0xFF); p[9] = (uint8_t)((baud >> 8) & 0xFF); p[10] = (uint8_t)((baud >> 16) & 0xFF); p[11] = (uint8_t)(baud >> 24);
    p[12] = 0x03;                                               // UBX + NMEA rein
    p[14] = 0x03;                                               // UBX + NMEA raus
    ubxSend(0x06, 0x00, p, 20);
    delay(100);
    openUart(baud);
    _baud = baud;
}

void GpsModule::restoreDefaults() {
    for (uint8_t id = 0; id < 6; id++) {
        uint8_t p[8] = {0xF0, id, 0, 1, 0, 0, 0, 0};
        ubxSend(0x06, 0x01, p, 8);
    }
    uint8_t m[36] = {0};
    m[0] = 0x01;
    m[2] = 0;                                                    // Standardmodell
    ubxSend(0x06, 0x24, m, 36);
    setRate(1.0f);
}

bool GpsModule::configure(float rateHz, uint32_t baud) {
    // 1) Empfänger finden: erst Auslieferung (9600), sonst die Zielbaudrate
    openUart(BAUD);
    _baud = BAUD;
    bool found = dataFlowing(1500);
    if (!found && baud != BAUD) {
        openUart(baud);
        _baud = baud;
        found = dataFlowing(1500);
    }
    if (!found) {
        openUart(BAUD);                                          // nichts gehört: Auslieferungszustand annehmen
        _baud = BAUD;
        return false;
    }
    uint32_t alt = _baud;

    // 2) Sätze, Modell, Rate (bei der gefundenen Baudrate)
    setNmeaMinimal();
    setModelSea();
    setRate(rateHz);

    // 3) Baudrate umstellen und prüfen
    if (_baud != baud) {
        setBaud(baud);
        if (!dataFlowing(2000)) {
            openUart(alt);                                       // Umschalten ohne Wirkung: zurück
            _baud = alt;
            if (!dataFlowing(2000)) {
                restoreDefaults();
                openUart(BAUD);
                _baud = BAUD;
                return false;
            }
        }
    }
    return dataFlowing(1500);
}

void GpsModule::update() {
    // Alle wartenden Bytes in den Parser schieben.
    while (_serial.available() > 0) {
        _gps.encode(_serial.read());
    }

    // Zwischenspeichern, sobald ein Wert gültig ist.
    if (_gps.location.isValid()) {
        _lat = _gps.location.lat();
        _lon = _gps.location.lng();
    }
    if (_gps.speed.isValid()) {
        _speedMs  = _gps.speed.mps();
        _speedKmh = _gps.speed.kmph();
    }
    if (_gps.course.isValid()) {
        _course = _gps.course.deg();
    }
    _sats = _gps.satellites.value();
}

double  GpsModule::getLat()      { return _lat; }
double  GpsModule::getLon()      { return _lon; }
float   GpsModule::getSpeedMs()  { return _speedMs; }
float   GpsModule::getSpeedKmh() { return _speedKmh; }
float   GpsModule::getCourse()   { return _course; }
uint8_t GpsModule::getSats()     { return _sats; }
float   GpsModule::getHdop()     { return _gps.hdop.isValid() ? (float)_gps.hdop.hdop() : -1.0f; }
float   GpsModule::getAltitude() { return _gps.altitude.isValid() ? (float)_gps.altitude.meters() : NAN; }

bool GpsModule::hasFix() {
    // Position muss gültig UND frisch sein (nicht älter als FIX_TIMEOUT_MS).
    if (_gps.location.isValid() && _gps.location.age() < FIX_TIMEOUT_MS) {
        return true;
    } else {
        return false;
    }
}
