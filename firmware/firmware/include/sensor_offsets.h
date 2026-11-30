// ERZEUGT von firmware/TESTS/hw_test/hw_test.py (2026-11-30 17:58). Nicht von Hand ändern: Test neu laufen lassen.
// Offsets und Faktoren aus dem Abgleich gegen Referenzgeräte. Die Hauptfirmware wendet sie noch NICHT an.
// Gebrauch: Temperatur = gemessen + OFFSET; Akkuspannung = V_ina * VBUS_SCALE + VBUS_OFFSET_V + VBUS_DROP_OHM * Strom_in_A; Strom = gemessen * CURRENT_SCALE.
#pragma once

static const float TEMP_NTC_OFFSET_C  = -0.495f;   // °C, zum NTC-Wert addieren
static const float TEMP_BMP_OFFSET_C  = 0.227f;   // °C, zum BMP280-Wert addieren
static const float VBUS_SCALE         = 0.99597f;   // INA226 Spannung mal Faktor
static const float VBUS_OFFSET_V      = 0.000f;   // Festabfall zwischen Akku und INA226 [V], zur INA-Spannung addieren
static const float VBUS_DROP_OHM      = 0.000f;   // Widerstand zwischen Akku und INA226 [Ohm] (Abfall wächst mit dem Strom)
static const float CURRENT_SCALE      = 0.98260f;   // INA226 Strom mal Faktor
static const float WATER_THRESHOLD_V  = 0.697f;   // Wasser-Sensor: Schwelle (Vorschlag aus trocken/nass)
