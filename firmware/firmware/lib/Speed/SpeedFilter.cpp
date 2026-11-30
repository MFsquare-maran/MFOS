#include "SpeedFilter.h"
#include <cmath>

void SpeedFilter::update(uint32_t nowMs, bool gpsFix, float gpsKmh, int sats, float hdop, float gasPct, float gyroDps, float accelG) {
    float dt = init_ ? (float)(nowMs - lastMs_) : 0.0f;
    if (dt > 2000.0f) dt = 2000.0f;
    lastMs_ = nowMs;

    // IMU-Ruhe: geglaettete Betraege (Tiefpass ueber etwa 0,5 s)
    float a = init_ ? (dt / (dt + 500.0f)) : 1.0f;
    float accDev = std::fabs(accelG - 1.0f);
    gyroEma_ = init_ ? gyroEma_ + a * (std::fabs(gyroDps) - gyroEma_) : std::fabs(gyroDps);
    accDevEma_ = init_ ? accDevEma_ + a * (accDev - accDevEma_) : accDev;
    quiet_ = (gyroEma_ < cfg_.gyroQuietDps) && (accDevEma_ < cfg_.accelQuietG);

    if (!gpsFix || !std::isfinite(gpsKmh)) {          // kein Fix: kein gueltiges Tempo
        valid_ = false;
        still_ = false;
        stillCandidate_ = false;
        init_ = true;
        return;
    }
    if (gpsKmh < 0) gpsKmh = 0;

    // Stillstand: alles muss ueber stillHoldMs zutreffen
    float lim = still_ ? cfg_.stillExitKmh : cfg_.stillMaxKmh;      // Hysterese: im Stillstand erst bei hoeherem Tempo verlassen
    bool cand = quiet_ && gasPct < cfg_.stillGasPct && gpsKmh < lim;
    if (cand) {
        if (!stillCandidate_) { stillCandidate_ = true; stillSinceMs_ = nowMs; }
        still_ = (nowMs - stillSinceMs_) >= cfg_.stillHoldMs;
    } else {
        stillCandidate_ = false;
        still_ = false;
    }

    float in = gpsKmh;
    bool poor = (sats < cfg_.poorSats) || (hdop > cfg_.poorHdop);
    if (still_ || (poor && gpsKmh < cfg_.poorMaxKmh)) in = 0.0f;

    if (!valid_ || !init_) {
        kmh_ = in;                                   // erster Wert: ohne Tiefpass
    } else {
        float k = dt / (dt + cfg_.smoothTauMs);
        kmh_ += k * (in - kmh_);
        if (still_ && kmh_ < 0.05f) kmh_ = 0.0f;     // sauber auf 0 landen
    }
    valid_ = true;
    init_ = true;
}
