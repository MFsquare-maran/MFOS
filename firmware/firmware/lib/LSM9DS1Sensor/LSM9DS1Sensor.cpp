#include "LSM9DS1Sensor.h"
#include "LSM9DS1Calibration.h"
#include <math.h>

namespace {

constexpr uint8_t AG_ADDR = 0x6B;
constexpr uint8_t M_ADDR  = 0x1E;

// Einstellungen des Chips (müssen zu SENS_* in LSM9DS1Calibration.h passen)
constexpr uint16_t GYRO_SCALE_DPS  = 500;    // 245, 500, 2000
constexpr uint8_t  GYRO_ODR_CODE   = 3;      // 119 Hz
constexpr uint8_t  ACCEL_SCALE_G   = 4;      // 2, 4, 8, 16
constexpr uint8_t  ACCEL_ODR_CODE  = 3;      // 119 Hz
constexpr uint8_t  MAG_SCALE_GAUSS = 4;      // 4, 8, 12, 16
constexpr uint8_t  MAG_ODR_CODE    = 7;      // 80 Hz

constexpr float UP_ALPHA        = 0.25f;     // Glättung von 'oben' (je Beschleunigungswert)
constexpr float MAG_TAU_S       = 4.0f;      // Zeitkonstante, mit der das Magnetometer den Gyro-Kurs nachführt
constexpr float FIELD_TOLERANCE = 0.25f;     // erlaubte relative Abweichung der Feldstärke von FIELD_GAUSS
constexpr float BIAS_TRACK_A    = 0.002f;    // Nachführen des Gyro-Bias im Stillstand (je Gyro-Wert)
constexpr uint32_t STILL_MS     = 2000;      // so lange muss das Boot ruhig sein, bevor der Bias nachgeführt wird

inline float wrap180(float a) {
    while (a > 180.0f)  a -= 360.0f;
    while (a < -180.0f) a += 360.0f;
    return a;
}

inline float wrap360(float a) {
    while (a >= 360.0f) a -= 360.0f;
    while (a < 0.0f)    a += 360.0f;
    return a;
}

inline void mul3(const float M[3][3], const float v[3], float out[3]) {
    for (int i = 0; i < 3; i++) {
        out[i] = M[i][0] * v[0] + M[i][1] * v[1] + M[i][2] * v[2];
    }
}

inline float dot3(const float a[3], const float b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

}  // namespace

LSM9DS1Sensor::LSM9DS1Sensor(TwoWire& wire)
    : _wire(wire),
      _roll(0.0f), _pitch(0.0f), _headingMag(0.0f), _headingFused(0.0f), _yawRateCw(0.0f),
      _hInit(false), _upInit(false), _magDisturbed(false), _biasMeasured(false),
      _tGyroUs(0), _stillSinceMs(0) {
    for (int i = 0; i < 3; i++) {
        _acc[i] = 0.0f;
        _gyr[i] = 0.0f;
        _mag[i] = 0.0f;
        _gyrChip[i] = 0.0f;
        _bias[i] = lsm9ds1cal::GYRO_BIAS_DPS[i];
    }
    _up[0] = 0.0f;
    _up[1] = 0.0f;
    _up[2] = 1.0f;
}

bool LSM9DS1Sensor::begin(uint8_t sda, uint8_t scl) {
    _wire.begin(sda, scl);
    _wire.setClock(400000);

    _imu.settings.device.commInterface = IMU_MODE_I2C;
    _imu.settings.device.agAddress     = AG_ADDR;
    _imu.settings.device.mAddress      = M_ADDR;

    if (_imu.begin(AG_ADDR, M_ADDR, _wire) == 0) {
        return false;
    }

    // begin() ruft intern init() auf und setzt damit ALLE Einstellungen auf die Standardwerte der Bibliothek zurück
    // (Beschleunigung 2 g, Gyro 245 °/s). Darum Skalen und Raten erst jetzt mit den Setzern schreiben.
    _imu.setGyroScale(GYRO_SCALE_DPS);
    _imu.setAccelScale(ACCEL_SCALE_G);
    _imu.setMagScale(MAG_SCALE_GAUSS);
    _imu.setGyroODR(GYRO_ODR_CODE);
    _imu.setAccelODR(ACCEL_ODR_CODE);
    _imu.setMagODR(MAG_ODR_CODE);

    // Chip-Offsets des Magnetometers auf 0: die Hard-Iron-Korrektur machen wir selbst (MAG_OFFSET)
    _imu.magOffset(0, 0);
    _imu.magOffset(1, 0);
    _imu.magOffset(2, 0);
    delay(30);

    _biasMeasured = measureGyroBias();
    return true;
}

// Gyro-Bias beim Start: Mittel über etwa 1 s. Nur gültig, wenn das Boot ruhig liegt (kleine Streuung), sonst gilt der Ersatzwert.
bool LSM9DS1Sensor::measureGyroBias() {
    constexpr int N = 100;
    float sum[3] = {0, 0, 0}, sum2[3] = {0, 0, 0};
    int n = 0;
    uint32_t t0 = millis();
    while (n < N && millis() - t0 < 2000) {
        if (_imu.gyroAvailable()) {
            _imu.readGyro();
            float g[3] = {_imu.gx * lsm9ds1cal::SENS_GYRO_DPS, _imu.gy * lsm9ds1cal::SENS_GYRO_DPS, _imu.gz * lsm9ds1cal::SENS_GYRO_DPS};
            for (int i = 0; i < 3; i++) {
                sum[i] += g[i];
                sum2[i] += g[i] * g[i];
            }
            n++;
        } else {
            delay(1);
        }
    }
    if (n < N / 2) {
        return false;
    }
    float mean[3];
    for (int i = 0; i < 3; i++) {
        mean[i] = sum[i] / n;
        float var = sum2[i] / n - mean[i] * mean[i];
        if (var < 0.0f) var = 0.0f;
        if (sqrtf(var) > 2.5f || fabsf(mean[i]) > 20.0f) {
            return false;        // Boot bewegt: Ersatzwert behalten
        }
    }
    for (int i = 0; i < 3; i++) {
        _bias[i] = mean[i];
    }
    return true;
}

void LSM9DS1Sensor::update() {
    readAccel();
    readGyro();
    readMag();
}

void LSM9DS1Sensor::readAccel() {
    if (!_imu.accelAvailable()) {
        return;
    }
    _imu.readAccel();
    using namespace lsm9ds1cal;
    float a[3] = {
        (_imu.ax * SENS_ACC_G - ACC_OFFSET_G[0]) * ACC_SCALE[0],
        (_imu.ay * SENS_ACC_G - ACC_OFFSET_G[1]) * ACC_SCALE[1],
        (_imu.az * SENS_ACC_G - ACC_OFFSET_G[2]) * ACC_SCALE[2],
    };
    mul3(ACC_TO_BOAT, a, _acc);
    float n = sqrtf(dot3(_acc, _acc));
    if (n < 0.3f || n > 3.0f) {
        return;                  // nicht auswertbar (Stoss, Freifall)
    }
    float u[3] = {_acc[0] / n, _acc[1] / n, _acc[2] / n};
    if (!_upInit) {
        for (int i = 0; i < 3; i++) _up[i] = u[i];
        _upInit = true;
    } else {
        for (int i = 0; i < 3; i++) _up[i] += UP_ALPHA * (u[i] - _up[i]);
        float l = sqrtf(dot3(_up, _up));
        for (int i = 0; i < 3; i++) _up[i] /= l;
    }
    _pitch = asinf(constrain(_up[1], -1.0f, 1.0f)) * RAD_TO_DEG;          // Bug hoch = +
    _roll  = -asinf(constrain(_up[0], -1.0f, 1.0f)) * RAD_TO_DEG;         // Steuerbord unten = +
}

void LSM9DS1Sensor::readGyro() {
    if (!_imu.gyroAvailable()) {
        return;
    }
    _imu.readGyro();
    using namespace lsm9ds1cal;
    uint32_t now = micros();
    float dt = _tGyroUs ? (now - _tGyroUs) * 1e-6f : 0.0f;
    _tGyroUs = now;
    if (dt > 0.1f) dt = 0.0f;                       // Lücke: nicht integrieren

    float raw[3] = {_imu.gx * SENS_GYRO_DPS, _imu.gy * SENS_GYRO_DPS, _imu.gz * SENS_GYRO_DPS};
    for (int i = 0; i < 3; i++) _gyrChip[i] = raw[i] - _bias[i];
    mul3(GYRO_TO_BOAT, _gyrChip, _gyr);

    // Gyro-Bias im Stillstand langsam nachführen (driftet mit der Temperatur)
    float g2 = dot3(_gyrChip, _gyrChip);
    float an = sqrtf(dot3(_acc, _acc));
    bool still = g2 < 4.0f && fabsf(an - 1.0f) < 0.03f;
    if (!still) {
        _stillSinceMs = 0;
    } else {
        uint32_t ms = millis();
        if (_stillSinceMs == 0) _stillSinceMs = ms;
        if (ms - _stillSinceMs > STILL_MS) {
            for (int i = 0; i < 3; i++) _bias[i] += BIAS_TRACK_A * _gyrChip[i];
        }
    }

    // Drehrate um 'oben' (Uhrzeigersinn positiv), Gyro-Kurs weiterrechnen
    _yawRateCw = -dot3(_gyr, _up);
    if (_hInit && _upInit) {
        _headingFused = wrap360(_headingFused + _yawRateCw * dt);
    }
}

void LSM9DS1Sensor::readMag() {
    if (!_imu.magAvailable()) {
        return;
    }
    _imu.readMag();
    using namespace lsm9ds1cal;
    float m[3] = {
        _imu.mx * SENS_MAG_GAUSS - MAG_OFFSET[0],
        _imu.my * SENS_MAG_GAUSS - MAG_OFFSET[1],
        _imu.mz * SENS_MAG_GAUSS - MAG_OFFSET[2],
    };
    mul3(MAG_TO_BOAT, m, _mag);

    float field = sqrtf(dot3(_mag, _mag));
    _magDisturbed = fabsf(field / FIELD_GAUSS - 1.0f) > FIELD_TOLERANCE;
    if (!_upInit || field < 1e-6f) {
        return;
    }

    // Kurs der Bug-Achse aus Magnetfeld und 'oben' (neigungskompensiert), wie tools/imu_tool.py heading_from()
    float d = dot3(_mag, _up);
    float n[3] = {_mag[0] - d * _up[0], _mag[1] - d * _up[1], _mag[2] - d * _up[2]};          // waagrechter Anteil, zeigt nach Norden
    float e[3] = {n[1] * _up[2] - n[2] * _up[1], n[2] * _up[0] - n[0] * _up[2], n[0] * _up[1] - n[1] * _up[0]};   // Osten = Norden x oben
    float fy = 1.0f;
    float fwd[3] = {-_up[1] * _up[0], fy - _up[1] * _up[1], -_up[1] * _up[2]};              // Bug-Achse (0,1,0) in die Waagrechte
    float h = atan2f(dot3(fwd, e), dot3(fwd, n)) * RAD_TO_DEG;
    h = wrap360(h);

    // Deviationstabelle und Versatz
    float hr = h * DEG_TO_RAD;
    h += HEADING_SWING[0] * cosf(hr) + HEADING_SWING[1] * sinf(hr) + HEADING_SWING[2] * cosf(2.0f * hr) + HEADING_SWING[3] * sinf(2.0f * hr);
    h = wrap360(h + HEADING_OFFSET_DEG);
    _headingMag = h;

    // Fusion: Gyro führt, Magnetometer zieht langsam nach (nicht bei gestörtem Feld)
    static uint32_t tMagUs = 0;
    uint32_t now = micros();
    float dt = tMagUs ? (now - tMagUs) * 1e-6f : 0.0f;
    tMagUs = now;
    if (dt > 0.5f) dt = 0.5f;

    if (!_hInit) {
        if (!_magDisturbed) {
            _headingFused = h;
            _hInit = true;
        }
    } else if (!_magDisturbed) {
        _headingFused = wrap360(_headingFused + wrap180(h - _headingFused) * (dt / MAG_TAU_S));
    }
}
