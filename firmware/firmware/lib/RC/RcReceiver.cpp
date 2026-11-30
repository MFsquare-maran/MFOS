#include "RcReceiver.h"

RcReceiver::RcReceiver(uint8_t rxPin, HardwareSerial& serial)
    : _serial(serial),
      _rxPin(rxPin),
      _index(0),
      _failsafe(true),
      _frameLost(true),
      _lastFrameMs(0), _lostEma(0.0f), _linkBad(false),
      _winStartMs(0), _winFrames(0), _winGood(0), _winMaxGapMs(0),
      _lq(0.0f), _rate(0.0f), _maxGap(0), _framesTotal(0) {
    // Sicherer Startwert: alle Kanäle auf 0 %.
    for (uint8_t i = 0; i < NUM_CHANNELS; i++) {
        _channels[i] = SBUS_MIN;
        _rMin[i] = SBUS_MIN;
        _rMax[i] = SBUS_MAX;
        _rMid[i] = (uint16_t)((SBUS_MIN + SBUS_MAX) / 2);
    }
}

void RcReceiver::begin() {
    // SBUS: 100000 Baud, 8 Datenbits, gerade Parität, 2 Stoppbits, invertiert.
    // txPin = -1, da nichts zum Empfänger gesendet wird.
    _serial.begin(SBUS_BAUD, SERIAL_8E2, _rxPin, -1, true);
    _winStartMs = millis();
}

void RcReceiver::update() {
    while (_serial.available() > 0) {
        uint8_t b = _serial.read();

        if (_index == 0) {
            // Noch nicht synchron: auf das Startbyte warten.
            if (b == SBUS_HEADER) {
                _frame[0] = b;
                _index = 1;
            }
        } else {
            _frame[_index] = b;
            _index++;

            if (_index >= SBUS_FRAME_SIZE) {
                _index = 0;
                // Frame nur übernehmen, wenn das Fussbyte stimmt.
                // Sonst war das 0x0F nur zufällig in den Nutzdaten und
                // wir synchronisieren beim nächsten Startbyte neu.
                if (_frame[SBUS_FRAME_SIZE - 1] == SBUS_FOOTER) {
                    decodeFrame();
                    uint32_t now = millis();
                    if (_lastFrameMs != 0) {
                        uint32_t gap = now - _lastFrameMs;
                        if (gap > 65535) gap = 65535;
                        if (gap > _winMaxGapMs) _winMaxGapMs = (uint16_t)gap;
                    }
                    _lastFrameMs = now;
                    _framesTotal++;
                    _winFrames++;
                    if (!_frameLost && !_failsafe) _winGood++;
                }
            }
        }
    }

    // Fenster von 1 s abschliessen (auch ohne Frames, damit die Qualität auf 0 fällt)
    uint32_t nowMs = millis();
    uint32_t elapsed = nowMs - _winStartMs;
    if (elapsed >= LINK_WINDOW_MS) {
        _rate = _winFrames * 1000.0f / (float)elapsed;
        _lq   = (_winFrames > 0) ? 100.0f * (float)_winGood / (float)_winFrames : 0.0f;
        // Pause seit dem letzten Frame mitzählen: bleibt der Empfänger stumm, wächst sie
        uint32_t sinceLast = (_lastFrameMs != 0) ? (nowMs - _lastFrameMs) : elapsed;
        if (sinceLast > 65535) sinceLast = 65535;
        _maxGap = (_winMaxGapMs > sinceLast) ? _winMaxGapMs : (uint16_t)sinceLast;
        _winStartMs = nowMs;
        _winFrames = 0;
        _winGood = 0;
        _winMaxGapMs = 0;
    }
}

// Kam seit mehr als einer Sekunde kein Frame, gilt die Funkstrecke als tot (Qualität und Rate 0), auch wenn das Fenster noch nicht abgelaufen ist.
float    RcReceiver::getLinkQuality() { return (_lastFrameMs != 0 && millis() - _lastFrameMs <= LINK_WINDOW_MS) ? _lq : 0.0f; }
float    RcReceiver::getFrameRate()   { return (_lastFrameMs != 0 && millis() - _lastFrameMs <= LINK_WINDOW_MS) ? _rate : 0.0f; }
uint16_t RcReceiver::getMaxGapMs()    { return _maxGap; }
uint32_t RcReceiver::getFramesTotal() { return _framesTotal; }

void RcReceiver::decodeFrame() {
    // 16 Kanäle à 11 Bit aus den Bytes 1..22 entpacken.
    _channels[0]  = (((_frame[1])        | (_frame[2]  << 8))                     & 0x07FF);
    _channels[1]  = (((_frame[2]  >> 3)  | (_frame[3]  << 5))                     & 0x07FF);
    _channels[2]  = (((_frame[3]  >> 6)  | (_frame[4]  << 2) | (_frame[5]  << 10)) & 0x07FF);
    _channels[3]  = (((_frame[5]  >> 1)  | (_frame[6]  << 7))                     & 0x07FF);
    _channels[4]  = (((_frame[6]  >> 4)  | (_frame[7]  << 4))                     & 0x07FF);
    _channels[5]  = (((_frame[7]  >> 7)  | (_frame[8]  << 1) | (_frame[9]  << 9))  & 0x07FF);
    _channels[6]  = (((_frame[9]  >> 2)  | (_frame[10] << 6))                     & 0x07FF);
    _channels[7]  = (((_frame[10] >> 5)  | (_frame[11] << 3))                     & 0x07FF);
    _channels[8]  = (((_frame[12])       | (_frame[13] << 8))                     & 0x07FF);
    _channels[9]  = (((_frame[13] >> 3)  | (_frame[14] << 5))                     & 0x07FF);
    _channels[10] = (((_frame[14] >> 6)  | (_frame[15] << 2) | (_frame[16] << 10)) & 0x07FF);
    _channels[11] = (((_frame[16] >> 1)  | (_frame[17] << 7))                     & 0x07FF);
    _channels[12] = (((_frame[17] >> 4)  | (_frame[18] << 4))                     & 0x07FF);
    _channels[13] = (((_frame[18] >> 7)  | (_frame[19] << 1) | (_frame[20] << 9))  & 0x07FF);
    _channels[14] = (((_frame[20] >> 2)  | (_frame[21] << 6))                     & 0x07FF);
    _channels[15] = (((_frame[21] >> 5)  | (_frame[22] << 3))                     & 0x07FF);

    // Flags aus Byte 23:
    //   Bit 2 (0x04) = Frame Lost
    //   Bit 3 (0x08) = Failsafe aktiv
    _frameLost = (_frame[23] & 0x04) != 0;
    _failsafe  = (_frame[23] & 0x08) != 0;

    // Anteil verlorener Frames als gleitender Mittelwert (Zeitkonstante etwa 90 ms). Der Empfänger markiert bei Funkverlust nur
    // die MEISTEN Frames als verloren (im Test etwa 89 %), nicht alle, und hält die letzten Werte, bis er nach etwa 1,4 s Failsafe meldet.
    // Darum zählt der Anteil, nicht eine lückenlose Folge. Mit Hysterese, damit das Signal nicht flattert.
    float lost = (_frameLost || _failsafe) ? 1.0f : 0.0f;
    _lostEma += LOST_EMA_ALPHA * (lost - _lostEma);
    if (_lostEma > LOST_ENTER) {
        _linkBad = true;
    } else if (_lostEma < LOST_EXIT) {
        _linkBad = false;
    }
}

float RcReceiver::getChannel(uint8_t channel) {
    if (channel >= NUM_CHANNELS) {
        return 0.0f;
    }
    return rawToPercent(channel, _channels[channel]);
}

uint16_t RcReceiver::getRaw(uint8_t channel) {
    if (channel >= NUM_CHANNELS) {
        return 0;
    }
    return _channels[channel];
}

bool RcReceiver::hasSignal() {
    bool recent = (millis() - _lastFrameMs) < SIGNAL_TIMEOUT_MS;
    // Der Empfänger meldet Failsafe erst nach etwa 1,4 s. Überwiegend verlorene Frames gelten schon nach etwa 100 ms als Funkverlust.
    if (recent && !_failsafe && !_linkBad) {
        return true;
    } else {
        return false;
    }
}

bool RcReceiver::isFailsafe() {
    return _failsafe;
}

bool RcReceiver::isFrameLost() {
    return _frameLost;
}

void RcReceiver::setChannelRange(uint8_t channel, uint16_t minRaw, uint16_t midRaw, uint16_t maxRaw) {
    if (channel >= NUM_CHANNELS || !(minRaw < midRaw && midRaw < maxRaw)) {
        return;                              // ungültig: Standardwerte behalten
    }
    _rMin[channel] = minRaw;
    _rMid[channel] = midRaw;
    _rMax[channel] = maxRaw;
}

float RcReceiver::rawToPercent(uint8_t channel, uint16_t raw) {
    uint16_t lo = _rMin[channel], mid = _rMid[channel], hi = _rMax[channel];
    // Auf den gültigen Bereich klemmen.
    if (raw < lo) {
        raw = lo;
    }
    if (raw > hi) {
        raw = hi;
    }
    // Zwei Hälften: unten bis Mitte = 0..50 %, Mitte bis oben = 50..100 %
    if (raw <= mid) {
        return (float)(raw - lo) / (float)(mid - lo) * 50.0f;
    }
    return 50.0f + (float)(raw - mid) / (float)(hi - mid) * 50.0f;
}