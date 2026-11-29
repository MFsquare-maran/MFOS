// ERZEUGT von firmware/TESTS/test_imu/tools/export_header.py aus cal_lsm9ds1.json (Kalibrierung vom 2026-11-29T16:40:32, 4166 Zeilen).
// Nicht von Hand ändern: neu kalibrieren (Test-Assistent im cube_server) und dieses Skript neu laufen lassen.
// Bootrahmen: X rechts, Y vorne, Z oben. Kurs = Richtung der Y-Achse, 0 = Norden, im Uhrzeigersinn.
#pragma once

namespace lsm9ds1cal {

// Empfindlichkeit laut Datenblatt (LSM9DS1) für die eingestellten Bereiche ±4 g, ±500 °/s, ±4 gauss. Nicht 'Bereich / 32768'!
static const float SENS_ACC_G  = 0.122e-3f;   // g je Zähler
static const float SENS_GYRO_DPS = 17.5e-3f;  // °/s je Zähler
static const float SENS_MAG_GAUSS = 0.14e-3f; // gauss je Zähler

static const float MAG_OFFSET[3] = {0.08476f, 0.04339f, -0.31549f};   // gauss, Chip-Achsen (Hard Iron)
static const float MAG_TO_BOAT[3][3] = {
    {-0.006489f, 0.949941f, -0.006501f},
    {-0.970700f, -0.006572f, -0.039175f},
    {-0.037229f, 0.005788f, 1.022572f}
};   // Feld_Boot = MAG_TO_BOAT * (m_roh - MAG_OFFSET), enthält Skala und Achsenlage
static const float ACC_TO_BOAT[3][3] = {
    {0.006680f, 0.999958f, -0.006353f},
    {0.999243f, -0.006918f, -0.038282f},
    {0.038324f, 0.006092f, 0.999247f}
};   // Beschleunigung Chip -> Boot. Determinante -1: die Beschleunigungsachsen sind gegenüber Gyro und Magnetometer gespiegelt!
static const float GYRO_TO_BOAT[3][3] = {
    {-0.006680f, 0.999958f, -0.006353f},
    {-0.999243f, -0.006918f, -0.038282f},
    {-0.038324f, 0.006092f, 0.999247f}
};   // Gyro (°/s) Chip -> Boot, eine echte Drehung
static const float ACC_OFFSET_G[3] = {-0.02150f, 0.00720f, 0.01386f};   // g, Chip-Achsen: a = (a_roh - ACC_OFFSET_G) * ACC_SCALE
static const float ACC_SCALE[3] = {0.99403f, 1.02464f, 0.98940f};   // 
static const float GYRO_BIAS_DPS[3] = {-0.140f, 2.013f, 1.225f};   // °/s, nur Ersatzwert; die Firmware misst den Bias beim Start (Boot still)
static const float FIELD_GAUSS = 0.4481f;   // erwartete Feldstärke nach der Kalibrierung (Störungserkennung)
static const float HEADING_OFFSET_DEG = 19.43f;   // zu addieren (Einbau + Missweisung + Ausrichtung beim Richtungstest)
static const float HEADING_SWING[4] = {8.4741f, 3.0291f, 3.7589f, 1.8315f};   // Deviation in Grad: dh = c0*cos(h)+c1*sin(h)+c2*cos(2h)+c3*sin(2h), h = gemessener Kurs

}  // namespace lsm9ds1cal
