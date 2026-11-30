#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "pins.h"
#include "sensor_offsets.h"      // Offsets und Faktoren aus dem Hardware-Test (erzeugt von firmware/TESTS/hw_test/hw_test.py)
#include "PCA9685Driver.h"
#include "Pump.h"
#include "Lights.h"
#include "RcReceiver.h"
#include "Actuators.h"
#include "LSM9DS1Sensor.h"
#include "INA226.h"
#include <Adafruit_BMP280.h>
#include "ADS1115.h"
#include "GpsModule.h"

#define TIC1_MS 10      // Update-Periode der Lichter [ms]
#define TIC2_MS 10     // Update-Periode der Regelung [ms]
// ===================================================================
//  KANAL-BELEGUNG PCA9685  (0..7 = Output-Treiber)
// ===================================================================
#define PCA_ADDR   0x40      // steht (noch) nicht in pins.h

// ===================================================================
//  OBJEKTE  –  EIN gemeinsames PCA-Objekt, per Referenz geteilt
// ===================================================================
PCA9685Driver pca(Wire1, PCA_ADDR, PCA_OE_PIN, 1000);
Pump          pump(pca);
Lights        lights(pca);
RcReceiver    rc(SBUS_PIN);   // GPIO34, UART1 per Default
Actuators actuators(ESC_PIN, SERVO_PIN);   // GPIO25, GPIO18 aus pins.h
LSM9DS1Sensor imu;   // Default: Wire (Bus1)
INA226 INA(0x45, &Wire1);    // Adresse, dann Zeiger auf den Bus
Adafruit_BMP280 bmp(&Wire1);   // Zeiger auf den Bus
ADS1115 ads(Wire1, 0x48);     // Zeiger auf den Bus, Adresse
GpsModule gps(Serial2);

TaskHandle_t  hLightsTask = nullptr;

// ===================================================================
//  ABGLEICH DER SENSOREN  (aus dem Hardware-Test, include/sensor_offsets.h)
// ===================================================================
static float tempNtcC()   { return ads.getTemperature() + TEMP_NTC_OFFSET_C; }
static float tempBmpC()   { return bmp.readTemperature() + TEMP_BMP_OFFSET_C; }
static float batteryV()   { return INA.getBusVoltage() * VBUS_SCALE + VBUS_OFFSET_V + VBUS_DROP_OHM * INA.getCurrent(); }
static float currentMA()  { return INA.getCurrent() * 1000.0f * CURRENT_SCALE; }
static bool  waterLeak()  { return ads.getWaterVoltage() > WATER_THRESHOLD_V; }

// ===================================================================
//  I2C BUS 2 (Wire1): nur mit Mutex  (PCA9685 mit Lichtern und Pumpe, ADS1115, INA226, BMP280)
// ===================================================================
//  Der Bus wird vom Licht-Task (Core 0) und von loop() (Core 1) benutzt und ist nicht thread-sicher.
static SemaphoreHandle_t wire1Mutex = nullptr;
#define WIRE1_LOCK()   xSemaphoreTake(wire1Mutex, portMAX_DELAY)
#define WIRE1_UNLOCK() xSemaphoreGive(wire1Mutex)

// ===================================================================
//  MODUS  –  wer darf Gas und Ruder steuern?   (docs/schnittstelle.md Grundregel 6)
// ===================================================================
//  Die Fernsteuerung steuert nur im Modus MANUAL Gas und Ruder, sonst nichts (keine Pumpe, keine Lichter, kein NOT-AUS, kein
//  Moduswechsel). In jedem anderen Modus wird sie ignoriert, und das Dashboard hat immer Vorrang.
//  Es gibt noch keine Verbindung zum Dashboard: bis es sie gibt, ist MODE_MANUAL der Startmodus. SOFT (Tempo vom Dashboard, Ruder vom
//  Sender), AUTO, RTH, TUNE und ESTOP kommen mit der Dashboard-Anbindung und der Sicherheitsschicht.
enum ControlMode { MODE_STOP = 0, MODE_MANUAL = 1 };
static volatile ControlMode controlMode = MODE_MANUAL;

// ===================================================================
//  STARTZUSTAND UND FREIGABE  –  nach dem Einschalten ist alles AUS
// ===================================================================
//  - Motor (ESC) und Ruder-Servo bekommen KEIN Signal (Pins LOW), bis die Fernsteuerung da ist
//    und der Gashebel mindestens THROTTLE_RELEASE_HOLD_MS lang ganz unten steht.
//  - Fehlt das Funksignal spaeter (oder ist der Modus nicht MANUAL), geht der Motor auf Ruhewert, das Ruder in die Mitte, und die
//    Freigabe fuer den Motor ist wieder gesperrt (erneut Gashebel unten halten).
//  - Lichter sind aus, bis das Dashboard sie schaltet. Die Pumpe laeuft nur, solange der Motor laeuft (siehe unten).
#define THROTTLE_RELEASE_PCT      5.0f     // Gashebel hoechstens so hoch [%]
#define THROTTLE_RELEASE_HOLD_MS  1000     // so lange muss er so stehen [ms]
bool     outputsAttached = false;          // PWM fuer ESC und Servo ist eingerichtet
bool     motorReleased   = false;          // Motor und Ruder folgen der Fernsteuerung
uint32_t throttleLowSinceMs = 0;

// ---- Kuehlpumpe (Ersatzregel, bis es eine Temperaturregel und das Dashboard gibt) ----
//  Gemessen (Hardware-Test): die Pumpe foerdert erst ab etwa 70 % PWM, darum nur aus oder 100 %.
//  Sie laeuft, solange der Motor laeuft (Gas ueber PUMP_MOTOR_MIN_PCT), und PUMP_RUNON_MS danach weiter.
#define PUMP_MOTOR_MIN_PCT   5.0f
#define PUMP_RUNON_MS        15000
static volatile float pumpTargetPct = 0.0f;   // wird vom Licht-Task an die PCA9685 geschrieben (nur dort wird der Bus benutzt)
static uint32_t       pumpLastMotorMs = 0;


// ===================================================================
//  LICHT-TASK  (laeuft auf Core 0, praezise periodisch)
// ===================================================================
void lightsTask(void* param) {
  const TickType_t period = pdMS_TO_TICKS(TIC1_MS);
  TickType_t lastWake = xTaskGetTickCount();

  static float    pumpWritten = -1.0f;
  static uint32_t tAds = 0;

  for (;;) {
    WIRE1_LOCK();
    lights.update(TIC1_MS);                 // rechnet Pattern, schreibt PCA
    float want = pumpTargetPct;
    if (want != pumpWritten) {              // Pumpe nur bei Aenderung schreiben
      if (want <= 0.0f) {
        pump.off();
      } else {
        pump.setSpeed(want);
      }
      pumpWritten = want;
    }
    if (millis() - tAds >= 250) {           // die ADS-Wandlung blockiert etwa 16 ms: nur 4 mal pro Sekunde
      tAds = millis();
      ads.update();
    }
    WIRE1_UNLOCK();
    vTaskDelayUntil(&lastWake, period);     // exakt alle TIC1_MS ms
  }
}


// ===================================================================
//  regelung-TASK  (laeuft auf Core 0, praezise periodisch)
// ===================================================================
void controllerTask(void* param) {
  const TickType_t period = pdMS_TO_TICKS(TIC2_MS);
  TickType_t lastWake = xTaskGetTickCount();

  for (;;) {
   
    rc.update();
    gps.update();
    imu.update();

    // Motor und Ruder nur im Modus MANUAL, mit gueltigem Funksignal und nach der Freigabe (siehe oben).
    // Das ist die EINE Stelle, die Gas und Ruder schreibt.
    if (controlMode != MODE_MANUAL || !rc.hasSignal()) {
        if (outputsAttached) {
            actuators.stop();               // Motor Ruhewert, Ruder Mitte
        }
        motorReleased = false;
        throttleLowSinceMs = 0;
    } else if (!motorReleased) {
        if (rc.getChannel(ThrottleChannel) <= THROTTLE_RELEASE_PCT) {
            if (throttleLowSinceMs == 0) {
                throttleLowSinceMs = millis();
            }
            if (millis() - throttleLowSinceMs >= THROTTLE_RELEASE_HOLD_MS) {
                if (!outputsAttached) {
                    actuators.begin();      // erst jetzt PWM einrichten: Motor Ruhewert, Ruder Mitte
                    outputsAttached = true;
                }
                motorReleased = true;
            }
        } else {
            throttleLowSinceMs = 0;         // Gashebel nicht unten: Freigabe wieder von vorn
        }
    } else {
        actuators.setThrottle(rc.getChannel(ThrottleChannel));
        actuators.setRudder(rc.getChannel(RudderChannel));
    }

    // Kuehlpumpe: laeuft, solange der Motor Gas bekommt, und PUMP_RUNON_MS danach
    if (outputsAttached && motorReleased && actuators.getThrottle() > PUMP_MOTOR_MIN_PCT) {
        pumpLastMotorMs = millis();
    }
    pumpTargetPct = (pumpLastMotorMs != 0 && millis() - pumpLastMotorMs < PUMP_RUNON_MS) ? 100.0f : 0.0f;


    vTaskDelayUntil(&lastWake, period);     // exakt alle TIC2_MS ms
  }
}


// ===================================================================
//  SETUP
// ===================================================================
void setup() {
  // ---- Sicherer Zustand, noch vor allem anderen ----
  // PCA9685 (Lichter, Pumpe): Ausgaenge sperren (OE HIGH). Motor-ESC und Ruder-Servo: Pin fest LOW = kein Signal.
  // Nicht angefasst: LTE-Modem (PWRKEY), GPS, SBUS.
  pinMode(PCA_OE_PIN, OUTPUT);  digitalWrite(PCA_OE_PIN, HIGH);
  pinMode(ESC_PIN, OUTPUT);     digitalWrite(ESC_PIN, LOW);
  pinMode(SERVO_PIN, OUTPUT);   digitalWrite(SERVO_PIN, LOW);

  Serial.begin(115200);
  delay(300);
  Serial.println("\n\n======================================");
  Serial.println(" MFOS FW. 1.0.0");
  Serial.println("======================================");

  // Bus2 (Wire1) einmal initialisieren -> PCA + spaeter BMP/INA
  if (pca.begin(BUS2_SDA, BUS2_SCL)) {
    Serial.println("  PCA9685  : OK");
  } else {
    Serial.println("  PCA9685  : FAIL (Verdrahtung/Adresse pruefen)");
  }

  wire1Mutex = xSemaphoreCreateMutex();     // vor dem Start der Tasks

  lights.allOff();
  pump.off();
  lights.set_mode(0);                       // Startmodus: aus
  gps.begin(GPS_RX_PIN, GPS_TX_PIN);   // GPIO21 RX, GPIO22 TX (aus pins.h)
  // M8N einstellen (5 Hz, 38400 Baud, nur GGA + RMC, Modell See). Das Modul merkt sich nichts, also bei jedem Start. Blockiert bis etwa 6 s.
  if (gps.configure(5.0f, 38400)) {
    Serial.printf("  GPS      : OK (%lu Baud, %.0f Hz)\n", (unsigned long)gps.getBaud(), gps.getRateHz());
  } else {
    Serial.println("  GPS      : FAIL (kein Empfaenger gefunden: Verdrahtung RX/TX und Spannung pruefen)");
  }
  rc.begin();
  // actuators.begin() erst bei der Freigabe im controllerTask (Motor und Ruder bleiben bis dahin ohne Signal)


  if (!bmp.begin(0x76)) {
      Serial.println("  BMP280   : FAIL");
  } else {
      Serial.println("  BMP280   : OK");
  }


  if (!ads.begin()) {
      Serial.println("  ADS1115  : FAIL");
  } else {
      Serial.println("  ADS1115  : OK");
  }


  if (!INA.begin()) {
    Serial.println("  INA226   : FAIL");
  } else {
    Serial.println("  INA226   : OK");
    INA.setMaxCurrentShunt(10.0, 0.003);   // maxStrom [A], Shunt [Ohm]
  }


  // Das Boot beim Start etwa 1 s ruhig halten: dabei wird der Gyro-Bias gemessen.
  // Kalibrierung (Magnetometer, Achsenlage, Deviation): lib/LSM9DS1Sensor/LSM9DS1Calibration.h
  if (!imu.begin(BUS1_SDA, BUS1_SCL)) {   // GPIO23, GPIO19
    Serial.println("  LSM9DS1  : FAIL");
  }else {
    Serial.printf("  LSM9DS1  : OK (Gyro-Bias %s)\n", imu.gyroBiasMeasured() ? "gemessen" : "Ersatzwert, Boot war nicht ruhig");
  }
  // Licht-Task auf Core 0 starten (dort liegt die Bus2-Peripherie)
  xTaskCreatePinnedToCore(
    lightsTask,      // Task-Funktion
    "lights",        // Name
    4096,            // Stack [Bytes]
    nullptr,         // Parameter
    1,               // Prioritaet (1 = niedrig, ueber Idle)
    &hLightsTask,    // Handle
    0                // Core 0
  );
    // Licht-Task auf Core 0 starten (dort liegt die Bus2-Peripherie)
  xTaskCreatePinnedToCore(
    controllerTask,      // Task-Funktion
    "controller",        // Name
    4096,            // Stack [Bytes]
    nullptr,         // Parameter
    10,               // Prioritaet (1 = niedrig, ueber Idle)
    &hLightsTask,    // Handle
    0                // Core 0
  );

  Serial.println(" Setup fertig – Licht-Task laeuft\n");
}

// ===================================================================
//  LOOP  (Core 1)  –  wechselt zum Test alle 3s den Modus durch
// ===================================================================


void loop() {
    // Maschinenlesbare Fernsteuer-Zeile alle 100 ms (fuer firmware/TESTS/rc_test/rc_test.py):
    //   RC,ms,signal,qualitaet,frames_pro_s,max_pause_ms,motor_frei,kanal1..kanal10 (roh)
    //   danach Flag «Frame verloren» und Flag «Failsafe» des letzten Frames (0/1)
    static uint32_t tFastMs = 0;
    static uint32_t tSlowMs = 0;
    if (millis() - tFastMs >= 100) {
      tFastMs = millis();
      Serial.printf("RC,%lu,%d,%.0f,%.0f,%u,%d,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%d,%d\n", (unsigned long)millis(), rc.hasSignal() ? 1 : 0, rc.getLinkQuality(), rc.getFrameRate(),
                    rc.getMaxGapMs(), motorReleased ? 1 : 0, rc.getRaw(0), rc.getRaw(1), rc.getRaw(2), rc.getRaw(3), rc.getRaw(4), rc.getRaw(5), rc.getRaw(6),
                    rc.getRaw(7), rc.getRaw(8), rc.getRaw(9), rc.isFrameLost() ? 1 : 0, rc.isFailsafe() ? 1 : 0);
    }
    // Der Rest (Anzeige aller Sensoren, Pumpe, Lichter) nur einmal pro Sekunde
    if (millis() - tSlowMs < 1000) {
      delay(10);
      return;
    }
    tSlowMs = millis();

    Serial.printf("  Throttle: %.1f %%\n", rc.getChannel(ThrottleChannel));
    Serial.printf("  Rudder:   %.1f %%\n", rc.getChannel(RudderChannel));
    Serial.printf("  Signal: %d %%\n", rc.hasSignal());
    Serial.printf("  Funk: Qualitaet %.0f %%, %.0f Frames/s, laengste Pause %u ms\n", rc.getLinkQuality(), rc.getFrameRate(), rc.getMaxGapMs());
    // Rohwerte aller 10 Kanaele (SBUS 172 = 0 %, 992 = Mitte, 1811 = 100 %), zum Pruefen der Kanalzuordnung und der Endpunkte am Sender
    Serial.printf("  Kanaele roh: %u %u %u %u %u %u %u %u %u %u\n", rc.getRaw(0), rc.getRaw(1), rc.getRaw(2), rc.getRaw(3), rc.getRaw(4),
                  rc.getRaw(5), rc.getRaw(6), rc.getRaw(7), rc.getRaw(8), rc.getRaw(9));
    Serial.printf(" iMU: Roll %.1f °, Pitch %.1f °, Kurs %.1f ° (nur Magnet %.1f °)%s\n", imu.getRoll(), imu.getPitch(), imu.getHeading(), imu.getHeadingMag(),
                  imu.isMagDisturbed() ? "  Magnetfeld gestoert" : "");
    Serial.printf("  Mag: %.3f, %.3f, %.3f\n", imu.getMagX(), imu.getMagY(), imu.getMagZ());
    Serial.printf("  Accel: %.3f, %.3f, %.3f\n", imu.getAccelX(), imu.getAccelY(), imu.getAccelZ());
    Serial.printf("  Gyro:  %.3f, %.3f, %.3f\n", imu.getGyroX(), imu.getGyroY(), imu.getGyroZ());
    // INA226 und BMP280 liegen am Bus 2: nur mit Mutex (der Licht-Task benutzt ihn auch)
    WIRE1_LOCK();
    float batV = batteryV(), curMA = currentMA(), bmpC = tempBmpC(), bmpHpa = bmp.readPressure() / 100.0f;
    WIRE1_UNLOCK();
    Serial.printf("  Akku: %.2f V, %.0f mA (abgeglichen)\n", batV, curMA);
    Serial.printf("  Temperatur: NTC %.2f °C, BMP280 %.2f °C, Druck %.1f hPa\n", tempNtcC(), bmpC, bmpHpa);
    Serial.printf("  Wasser: %.3f V  %s\n", ads.getWaterVoltage(), waterLeak() ? "LECK ERKANNT" : "trocken");
    Serial.printf("  Pumpe: %.0f %%\n", (float)pumpTargetPct);

    if (gps.hasFix()) {
        Serial.printf("  GPS: %.6f, %.6f  %.1f km/h  %.0f°  Sats %d  HDOP %.1f  (%lu Baud, %.0f Hz)\n",
        gps.getLat(), gps.getLon(), gps.getSpeedKmh(), gps.getCourse(), gps.getSats(), gps.getHdop(), (unsigned long)gps.getBaud(), gps.getRateHz());
    } else {
        Serial.printf("  GPS: kein Fix (Sats %d)\n", gps.getSats());
    }
    
    Serial.println("--------------------------------------------------");

    // Pumpe und Lichter gehoeren NICHT mehr der Fernsteuerung (Entscheidung 30.11.): die Pumpe folgt dem Motor (controllerTask),
    // die Lichter kommen vom Dashboard und sind bis dahin aus.
    Serial.printf("  Modus: %s, Motor: %s\n", controlMode == MODE_MANUAL ? "MANUAL" : "STOP", motorReleased ? "freigegeben" : "gesperrt (Funk und Gashebel unten abwarten)");
}
 
