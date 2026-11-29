#pragma once

#include <Arduino.h>
#include <Wire.h>
#include <SparkFunLSM9DS1.h>

// LSM9DS1 (9DOF) mit Kalibrierung aus lib/LSM9DS1Sensor/LSM9DS1Calibration.h (erzeugt von tools/export_header.py).
//
// Alles, was diese Klasse liefert, gilt im BOOTRAHMEN: X rechts, Y vorne, Z oben.
//   Roll    Steuerbord (rechts) nach unten = positiv
//   Pitch   Bug nach oben = positiv
//   Kurs    Richtung des Bugs, 0 = Norden, im Uhrzeigersinn, 0..360 Grad
//
// Kurs: Der Gyro führt ihn kurzfristig, das Magnetometer korrigiert langsam (Zeitkonstante MAG_TAU_S). Das Magnetometer
// wird mit der Deviationstabelle und dem Versatz aus der Kalibrierung korrigiert. Bei gestörtem Feld (Feldstärke weicht
// von FIELD_GAUSS ab) wird nicht nachgeführt, der Gyro hält den Kurs weiter.
//
// Wichtig (Fehler, die beim Kalibrieren gefunden wurden, siehe docs/sensor-kalibrierung.md):
//  - SparkFun begin() setzt alle Einstellungen auf Standardwerte zurück. Skalen und Raten werden darum erst NACH begin() gesetzt.
//  - Gyro und Magnetometer rechnen wir mit den Datenblatt-Empfindlichkeiten, nicht mit Bereich/32768.
//  - Die Beschleunigungsachsen sind gegenüber Gyro und Magnetometer gespiegelt (ACC_TO_BOAT hat Determinante -1).
class LSM9DS1Sensor {
public:
    explicit LSM9DS1Sensor(TwoWire& wire = Wire);

    // Chip starten, Skalen setzen, Gyro-Bias messen (Boot dabei ruhig halten, etwa 1 s).
    bool begin(uint8_t sda, uint8_t scl);

    // Nicht blockierend: liest nur, wenn der Chip neue Werte hat. Regelmässig aufrufen (alle 10 ms).
    void update();

    float getRoll()    const { return _roll; }       // Grad
    float getPitch()   const { return _pitch; }      // Grad
    float getHeading() const { return _headingFused; }   // Grad, Gyro + Magnet, deviationskorrigiert
    float getHeadingMag() const { return _headingMag; }  // Grad, nur Magnetometer (zum Vergleich)
    float getYawRate() const { return _yawRateCw; }  // Grad/s, im Uhrzeigersinn positiv

    // kalibrierte Rohwerte im Bootrahmen
    float getAccelX() const { return _acc[0]; }  float getAccelY() const { return _acc[1]; }  float getAccelZ() const { return _acc[2]; }   // g
    float getGyroX()  const { return _gyr[0]; }  float getGyroY()  const { return _gyr[1]; }  float getGyroZ()  const { return _gyr[2]; }   // Grad/s
    float getMagX()   const { return _mag[0]; }  float getMagY()   const { return _mag[1]; }  float getMagZ()   const { return _mag[2]; }   // gauss

    bool  isMagDisturbed() const { return _magDisturbed; }   // Feldstärke ausserhalb des erwarteten Bereichs
    bool  hasHeading() const { return _hInit; }
    bool  gyroBiasMeasured() const { return _biasMeasured; }

private:
    LSM9DS1  _imu;
    TwoWire& _wire;

    float _acc[3], _gyr[3], _mag[3];      // Bootrahmen
    float _up[3];                          // 'oben' im Bootrahmen (Einheitsvektor, leicht geglättet)
    float _gyrChip[3];                     // Gyro in Chip-Achsen, ohne Bias (zum Nachführen des Bias)
    float _bias[3];                        // Gyro-Bias in Chip-Achsen (°/s)
    float _roll, _pitch;
    float _headingMag, _headingFused, _yawRateCw;
    bool  _hInit, _upInit, _magDisturbed, _biasMeasured;
    uint32_t _tGyroUs;
    uint32_t _stillSinceMs;

    void readAccel();
    void readGyro();
    void readMag();
    bool measureGyroBias();
};
