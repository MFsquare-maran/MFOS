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
#include "Vehicle.h"
#include "IniFile.h"
#include "Params.h"
#include "SdStore.h"
#include <WiFi.h>
#include <ArduinoJson.h>
#include "MqttLink.h"
#include "SpeedFilter.h"
#include <time.h>           // Sicherheitsschicht (scharf, NOT-AUS, Modus, Funk, Verbindung)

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
//  Standardwerte aus sensor_offsets.h; die INI-Datei auf der SD-Karte ([offsets]) darf sie beim Start ueberschreiben.
static float offNtc = TEMP_NTC_OFFSET_C, offBmp = TEMP_BMP_OFFSET_C;
static float offVScale = VBUS_SCALE, offVOffset = VBUS_OFFSET_V, offVDrop = VBUS_DROP_OHM;
static float offIScale = CURRENT_SCALE, offWater = WATER_THRESHOLD_V;
static float tempNtcC()   { return ads.getTemperature() + offNtc; }
static float tempBmpC()   { return bmp.readTemperature() + offBmp; }
static float batteryV()   { return INA.getBusVoltage() * offVScale + offVOffset + offVDrop * INA.getCurrent(); }
static float currentMA()  { return INA.getCurrent() * 1000.0f * offIScale; }
static bool  waterLeak()  { return ads.getWaterVoltage() > offWater; }

// ===================================================================
//  EINSTELLUNGEN  (SD-Karte, INI-Datei /mfos.ini)
// ===================================================================
static SdStore  sdStore;
static IniFile  settingsIni;      // WLAN, Netzart, Sensor-Abgleich, Parameter (das WLAN-Passwort verlaesst diese Datei nie)
static Params   params;           // Parameter mit Grenzen (lib/Settings/Params)
static volatile bool pumpWasOn = false;

static void applySettings() {
  params.loadFrom(settingsIni);
  offNtc     = (float)settingsIni.getNum("offsets.ntc", offNtc);
  offBmp     = (float)settingsIni.getNum("offsets.bmp", offBmp);
  offVScale  = (float)settingsIni.getNum("offsets.vbus_scale", offVScale);
  offVOffset = (float)settingsIni.getNum("offsets.vbus_offset_v", offVOffset);
  offVDrop   = (float)settingsIni.getNum("offsets.vbus_drop_ohm", offVDrop);
  offIScale  = (float)settingsIni.getNum("offsets.current_scale", offIScale);
  offWater   = (float)settingsIni.getNum("offsets.water_threshold_v", offWater);
}

// Schreibt Parameter und Abgleich in die INI und auf die Karte. Rueckgabe false, wenn keine Karte da ist oder das Schreiben scheitert.
static bool saveSettings() {
  params.saveTo(settingsIni);
  settingsIni.setNum("offsets.ntc", offNtc);
  settingsIni.setNum("offsets.bmp", offBmp);
  settingsIni.setNum("offsets.vbus_scale", offVScale);
  settingsIni.setNum("offsets.vbus_offset_v", offVOffset);
  settingsIni.setNum("offsets.vbus_drop_ohm", offVDrop);
  settingsIni.setNum("offsets.current_scale", offIScale);
  settingsIni.setNum("offsets.water_threshold_v", offWater);
  return sdStore.save(settingsIni);
}

// ===================================================================
//  I2C BUS 2 (Wire1): nur mit Mutex  (PCA9685 mit Lichtern und Pumpe, ADS1115, INA226, BMP280)
// ===================================================================
//  Der Bus wird vom Licht-Task (Core 0) und von loop() (Core 1) benutzt und ist nicht thread-sicher.
static SemaphoreHandle_t wire1Mutex = nullptr;
#define WIRE1_LOCK()   xSemaphoreTake(wire1Mutex, portMAX_DELAY)
#define WIRE1_UNLOCK() xSemaphoreGive(wire1Mutex)

// ===================================================================
//  SICHERHEITSSCHICHT  (lib/Vehicle)  –  die EINE Stelle fuer scharf, NOT-AUS, Modus, Funk und Verbindung
// ===================================================================
//  Gas und Ruder des Boots kommen NUR aus vehicleCore.tick(). Direktes Schreiben an ESC oder Servo ausserhalb ist ein Fehler.
//  Regeln: docs/schnittstelle.md (Grundregel 6, Abschnitt 5 und 9). Die Fernsteuerung steuert nur im Modus MANUAL Gas und Ruder.
//
//  WERKSTATTMODUS (befristet): Solange es noch keine Dashboard-Anbindung gibt, startet das Boot im Modus MANUAL ohne Scharfschalten,
//  damit man an Land mit der Fernsteuerung fahren kann. Sobald sich ein Dashboard meldet, endet er (Modus STOP, nicht scharf).
//  Mit der Dashboard-Anbindung (WLAN, MQTT) auf 0 setzen: dann startet das Boot immer nicht scharf im Modus STOP.
#ifndef MFOS_WORKSHOP_MANUAL
#define MFOS_WORKSHOP_MANUAL 1
#endif
static vehicle::Config vehicleConfig() {
  vehicle::Config c;
  c.workshopManual = (MFOS_WORKSHOP_MANUAL != 0);
  return c;
}
static vehicle::Vehicle vehicleCore(vehicleConfig());
static SemaphoreHandle_t vehicleMutex = nullptr;       // tick() laeuft im controllerTask, Befehle kommen aus loop() und spaeter aus dem Netz
#define VEHICLE_LOCK()   xSemaphoreTake(vehicleMutex, portMAX_DELAY)
#define VEHICLE_UNLOCK() xSemaphoreGive(vehicleMutex)

// Parameter, die die Sicherheitsschicht betreffen (maxThrottle, linkTimeout), dorthin uebergeben
static void applyParamsToVehicle() {
  VEHICLE_LOCK();
  vehicleCore.setMaxThrottle((float)params.get("maxThrottle"));
  vehicleCore.setLinkTimeout((uint32_t)(params.get("linkTimeout") * 1000.0));
  VEHICLE_UNLOCK();
}

// Ereignisse der Sicherheitsschicht: der controllerTask legt sie ab, loop() meldet sie ueber MQTT
#define EVQN 8
struct NetEvent { uint8_t type; char reason[24]; };
static NetEvent evQ[EVQN];
static volatile int evHead = 0, evTail = 0;
static void evPush(uint8_t type, const char* reason) {
  int next = (evHead + 1) % EVQN;
  if (next == evTail) return;                       // voll: verwerfen
  evQ[evHead].type = type;
  strncpy(evQ[evHead].reason, reason, sizeof(evQ[evHead].reason) - 1);
  evQ[evHead].reason[sizeof(evQ[evHead].reason) - 1] = 0;
  evHead = next;
}

// ===================================================================
//  STARTZUSTAND  –  nach dem Einschalten ist alles AUS
// ===================================================================
//  - Motor (ESC) und Ruder-Servo bekommen KEIN Signal (Pins LOW), bis die Sicherheitsschicht sie freigibt (Fernsteuerung da, Modus
//    MANUAL, Gashebel mindestens 1 s ganz unten).
//  - Fehlt das Funksignal spaeter (oder ist der Modus nicht MANUAL), geht der Motor auf Ruhewert, das Ruder in die Mitte, und die
//    Freigabe fuer den Motor ist wieder gesperrt (erneut Gashebel unten halten).
//  - Lichter sind aus, bis das Dashboard sie schaltet. Die Pumpe laeuft nur, solange der Motor laeuft (siehe unten).
bool     outputsAttached = false;                      // PWM fuer ESC und Servo ist eingerichtet (erst nach der ersten Freigabe)
static volatile bool    motorReleasedView = false;     // Abbild fuer die Ausgabe in loop()
static volatile uint8_t armedView = 0, estopView = 0, modeView = 0, workshopView = 0;
static volatile float   throttleView = 0, rudderView = 50;   // Abbild der Ausgabe an ESC und Servo (fuer Telemetrie)
// Tempo: GPS mit Stillstandserkennung durch die IMU (lib/Speed). Stufe 1; die Fusion mit der Beschleunigung kommt nach Messungen auf dem Wasser.
static SpeedFilter speedFilter;

// ---- Kuehlpumpe (Ersatzregel, bis es eine Temperaturregel und das Dashboard gibt) ----
//  Gemessen (Hardware-Test): die Pumpe foerdert erst ab etwa 70 % PWM, darum nur aus oder 100 %.
//  Regel (Modus auto): Temperatur mit Hysterese, Schwellen pumpOn/pumpOff aus den Einstellungen (im Dashboard aenderbar).
//  Ist der Temperaturfuehler ungueltig, laeuft die Pumpe, solange der Motor laeuft, plus PUMP_RUNON_MS danach.
#define PUMP_MOTOR_MIN_PCT   5.0f
#define PUMP_RUNON_MS        15000
static volatile float pumpTargetPct = 0.0f;   // wird vom Licht-Task an die PCA9685 geschrieben (nur dort wird der Bus benutzt)
static uint32_t       pumpLastMotorMs = 0;
static volatile float pumpTempC = NAN;        // zuletzt gemessene ESC-Temperatur (NTC); NAN = ungueltig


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

    // Gas und Ruder: die Sicherheitsschicht entscheidet (scharf, NOT-AUS, Modus, Funk, Verbindung). Das ist die EINE Stelle,
    // die ESC und Servo schreibt.
    vehicle::Inputs vin;
    vin.nowMs = millis();
    vin.utcMs = 0;                                     // Uhr noch nicht gesetzt (kommt mit der Netzanbindung)
    vin.rcSignal = rc.hasSignal();
    vin.rcThrottlePct = rc.getChannel(ThrottleChannel);
    vin.rcRudderPct = rc.getChannel(RudderChannel);
    vin.linkUp = false;                                // noch keine Dashboard-Verbindung
    VEHICLE_LOCK();
    vehicle::Outputs vout = vehicleCore.tick(vin);
    motorReleasedView = vout.motorReleased;
    throttleView = vout.throttlePct;
    rudderView = vout.rudderPct;
    armedView = vehicleCore.armed() ? 1 : 0;
    workshopView = vehicleCore.workshop() ? 1 : 0;
    estopView = vehicleCore.estopActive() ? 1 : 0;
    modeView = (uint8_t)vehicleCore.mode();
    for (;;) {                                         // Ereignisse melden (spaeter ans Dashboard)
        vehicle::Event ev = vehicleCore.popEvent();
        if (ev.type == vehicle::EventType::NONE) break;
        Serial.printf("# EREIGNIS %u %s\r\n", (unsigned)ev.type, ev.reason);
        evPush((uint8_t)ev.type, ev.reason);
    }
    VEHICLE_UNLOCK();
    if (vout.escActive && !outputsAttached) {
        actuators.begin();                             // erst jetzt PWM einrichten: Motor Ruhewert, Ruder Mitte
        outputsAttached = true;
    }
    if (outputsAttached) {
        actuators.setThrottle(vout.throttlePct);
        actuators.setRudder(vout.rudderPct);
    }

    // Kuehlpumpe: laeuft, solange der Motor Gas bekommt, und PUMP_RUNON_MS danach
    if (outputsAttached && vout.motorReleased && vout.throttlePct > PUMP_MOTOR_MIN_PCT) {
        pumpLastMotorMs = millis();
    }
    {
        // Wert des NTC (gecacht, kein I2C). Vor der ersten Messung ist die Spannung 0: dann ungueltig.
        pumpTempC = (ads.getNtcVoltage() > 0.0f) ? tempNtcC() : NAN;
        bool motorRecent = (pumpLastMotorMs != 0 && millis() - pumpLastMotorMs < PUMP_RUNON_MS);
        bool want = pumpAutoWanted((double)pumpTempC, pumpWasOn, motorRecent, params.get("pumpOn"), params.get("pumpOff"));
        pumpWasOn = want;
        pumpTargetPct = want ? (float)params.get("pumpSpeed") : 0.0f;
    }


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
  vehicleMutex = xSemaphoreCreateMutex();   // vor dem Laden der Einstellungen (applyParamsToVehicle sperrt ihn)

  // SD-Karte: Einstellungen laden (Parameter, Abgleich, WLAN). Ohne Karte gelten die Standardwerte.
  if (sdStore.begin(SD_SCLK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN)) {
    Serial.printf("  SD-Karte : OK (%llu MB)\r\n", (unsigned long long)sdStore.sizeMB());
    if (sdStore.load(settingsIni)) { applySettings(); applyParamsToVehicle(); Serial.println("  Einstell. : aus /mfos.ini geladen"); }
    else { Serial.println("  Einstell. : keine /mfos.ini, Standardwerte (wird beim Speichern angelegt)"); }
  } else {
    Serial.println("  SD-Karte : keine Karte (Standardwerte, Speichern nicht moeglich)");
  }
  // (vehicleMutex wird weiter oben angelegt, vor dem Laden der Einstellungen)
  modeView = (uint8_t)vehicleCore.mode();   // Werkstattmodus startet in MANUAL, sonst STOP

  lights.allOff();
  pump.off();
  lights.set_mode(0);                       // Startmodus: aus
  gps.begin(GPS_RX_PIN, GPS_TX_PIN);   // GPIO21 RX, GPIO22 TX (aus pins.h)
  // M8N einstellen (5 Hz, 38400 Baud, nur GGA + RMC, Modell See). Das Modul merkt sich nichts, also bei jedem Start. Blockiert bis etwa 6 s.
  if (gps.configure(5.0f, 38400)) {
    Serial.printf("  GPS      : OK (%lu Baud, %.0f Hz)\r\n", (unsigned long)gps.getBaud(), gps.getRateHz());
  } else {
    Serial.println("  GPS      : FAIL (kein Empfaenger gefunden: Verdrahtung RX/TX und Spannung pruefen)");
  }
  rc.begin();
  // Wertebereich von Ruder und Gas an DEINEM Sender (gemessen mit rc_test.py am 30.11.): Ruder 168 / 1009 / 1832, Gas 168 bis 1817.
  // Damit steht das Ruder in der Mitte genau auf 50 % und das Gas oben auf 100 %. Nach Aenderungen am Sender (Wege, Trimm) neu messen.
  rc.setChannelRange(RudderChannel, 168, 1009, 1832);
  rc.setChannelRange(ThrottleChannel, 168, 992, 1817);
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
    Serial.printf("  LSM9DS1  : OK (Gyro-Bias %s)\r\n", imu.gyroBiasMeasured() ? "gemessen" : "Ersatzwert, Boot war nicht ruhig");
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


// Konsole am Boot (USB, 115200): lokale Befehle fuer die Werkstatt. Es gelten dieselben Regeln wie fuer Befehle vom Dashboard.
//   status | stop | estop | release | disarm | manual | arm
// ---- Ausgabe nur auf Abruf (Standard: still) ----
//  rc <s>      Fernsteuer-Zeilen "RC,..." alle 100 ms fuer s Sekunden (rc_test.py startet das selbst)
//  watch <s>   volle Sensoranzeige jede Sekunde fuer s Sekunden
//  sensors     volle Sensoranzeige einmal
//  quiet       alles Laufende beenden
static uint32_t rcStreamUntil = 0, watchUntil = 0;
static bool     sensorsOnce = false;
static bool streamActive(uint32_t until) { return until != 0 && (int32_t)(until - millis()) > 0; }

// ===================================================================
//  WLAN (Station) und Uhrzeit (NTP)  –  nicht blockierend, aus loop() aufgerufen
// ===================================================================
//  Zugang aus [wifi] der INI (SD-Karte), Netzart aus [net] mode: bei "lte" bleibt das WLAN aus. LTE gibt es noch nicht.
//  Nach einem Fehlversuch wird mit wachsender Pause (10 s bis 60 s) neu versucht. Das Passwort wird nie ausgegeben.
static uint32_t wifiLastTryMs = 0, wifiBackoffMs = 0, wifiTries = 0;
static bool wifiStarted = false, wifiWasUp = false, wifiForceRetry = false, ntpStarted = false, timeWasValid = false;
static bool timeValid() { return time(nullptr) > 1700000000L; }
static void timeText(char* out, size_t n) {
  time_t t = time(nullptr);
  struct tm tmv;
  gmtime_r(&t, &tmv);
  strftime(out, n, "%Y-%m-%d %H:%M:%S UTC", &tmv);
}
static void netReconnect() { wifiForceRetry = true; wifiBackoffMs = 0; }
static void netUpdate() {
  std::string mode = settingsIni.get("net.mode", "wifi");
  std::string ssid = settingsIni.get("wifi.ssid");
  if (mode == "lte" || ssid.empty()) {                   // kein WLAN gewuenscht oder nichts eingetragen
    if (wifiStarted) { WiFi.disconnect(true); WiFi.mode(WIFI_OFF); wifiStarted = false; wifiWasUp = false; Serial.print("# WLAN aus\r\n"); }
    return;
  }
  bool up = (wifiStarted && WiFi.status() == WL_CONNECTED);
  if (up && wifiForceRetry) { WiFi.disconnect(); up = false; }          // neuer Zugang: alte Verbindung beenden
  if (up && !wifiWasUp) {
    Serial.printf("# WLAN verbunden: %s, IP %s, Signal %d dBm\r\n", ssid.c_str(), WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
    wifiTries = 0; wifiBackoffMs = 0;
    if (!ntpStarted) { configTime(0, 0, "pool.ntp.org", "time.cloudflare.com"); ntpStarted = true; }
  }
  if (!up && wifiWasUp) Serial.print("# WLAN getrennt\r\n");
  wifiWasUp = up;
  if (up) {
    if (!timeWasValid && timeValid()) { char b[40]; timeText(b, sizeof b); Serial.printf("# Uhrzeit per NTP: %s\r\n", b); timeWasValid = true; }
    return;
  }
  uint32_t now = millis();
  if (!wifiStarted || wifiForceRetry || now - wifiLastTryMs >= wifiBackoffMs) {
    if (!wifiStarted) { WiFi.mode(WIFI_STA); WiFi.setSleep(false); WiFi.setAutoReconnect(false); wifiStarted = true;      // Sparmodus des WLAN aus: sonst verzoegert/verliert der ESP32 gelegentlich Pakete (Aussetzer trotz gutem Signal)
    Serial.printf("# WLAN: verbinde mit %s ...\r\n", ssid.c_str()); }
    WiFi.disconnect();
    WiFi.begin(ssid.c_str(), settingsIni.get("wifi.password").c_str());
    wifiLastTryMs = now; wifiForceRetry = false; wifiTries++;
    wifiBackoffMs = wifiBackoffMs == 0 ? 10000 : (wifiBackoffMs * 2 > 60000 ? 60000 : wifiBackoffMs * 2);
  }
}

static void printNetStatus() {
  std::string ssid = settingsIni.get("wifi.ssid");
  Serial.printf("# Netzart: %s\r\n", settingsIni.get("net.mode", "wifi").c_str());
  if (ssid.empty()) { Serial.print("# WLAN: kein Zugang gesetzt (wifi <name> <passwort>)\r\n"); return; }
  if (!wifiStarted) { Serial.printf("# WLAN: %s, aus\r\n", ssid.c_str()); }
  else if (WiFi.status() == WL_CONNECTED) { Serial.printf("# WLAN: VERBUNDEN mit %s, IP %s, Signal %d dBm\r\n", ssid.c_str(), WiFi.localIP().toString().c_str(), (int)WiFi.RSSI()); }
  else { Serial.printf("# WLAN: NICHT verbunden mit %s (Versuch %lu, naechster in %lu s)\r\n", ssid.c_str(), (unsigned long)wifiTries,
                       (unsigned long)((wifiBackoffMs > millis() - wifiLastTryMs) ? (wifiBackoffMs - (millis() - wifiLastTryMs)) / 1000 : 0)); }
  if (timeValid()) { char b[40]; timeText(b, sizeof b); Serial.printf("# Uhrzeit: %s\r\n", b); }
  else Serial.print("# Uhrzeit: noch nicht gesetzt\r\n");
}

// ===================================================================
//  MQTT (wss ueber den HTTPS-Port, lib/MqttLink)  –  Status, Telemetrie, Ereignisse, Befehle mit Quittung
// ===================================================================
//  Verbunden wird erst, wenn WLAN steht, die Uhrzeit gueltig ist (TLS-Pruefung) und Server, Benutzer und Passwort eingetragen sind.
//  Das Zertifikat wird immer geprueft (RootCa.h). Die Verbindung zum Dashboard wird der Sicherheitsschicht noch NICHT gemeldet
//  (linkUp bleibt false), solange es kein Fahrgebiet und kein Scharfschalten ueber das Netz gibt: die Werkstattmodus-Fernsteuerung bleibt.
//  Ueber das Netz gehen heute: ping, getParams, setParams, setNetMode (auto/wifi), setWifi, forgetWifi, stop, estop, disarm, manual, release, arm (arm scheitert ohne Fahrgebiet). Alles andere: unsupported.
static MqttLink mqtt;
static bool     mqttRestartFlag = false, mqttWasUp = false;
static uint32_t mqttTelemMs = 0, mqttSlowMs = 0, mqttErrLogMs = 0;
// WLAN-Zugang aus dem Dashboard: wird erst nach erfolgreicher Verbindung gespeichert, sonst zurueckgesetzt (docs/schnittstelle.md Abschnitt 10)
static bool        wifiPending = false;
static uint32_t    wifiPendingUntil = 0;
static std::string wifiOldSsid, wifiOldPw;

static std::string boatId() {
  std::string id = settingsIni.get("boat.id");
  if (id.empty() || id.rfind("CHANGE_ME", 0) == 0) id = settingsIni.get("mqtt.user");
  return id;
}
static std::string mqttTopic(const char* leaf) { return "mfos/" + boatId() + "/" + leaf; }
static int64_t utcMsNow() { return timeValid() ? (int64_t)time(nullptr) * 1000LL : 0; }

static void sendJson(const char* leaf, JsonDocument& d, int qos = 0, bool retain = false) {
  std::string out;
  serializeJson(d, out);
  mqtt.publish(mqttTopic(leaf), out, qos, retain);
}

static void sendEvent(const char* level, const char* code, const char* text, const char* argKey = nullptr, bool argBool = false, const char* argStr = nullptr) {
  JsonDocument d;
  if (timeValid()) d["t"] = utcMsNow();
  d["level"] = level;
  d["code"] = code;
  d["text"] = text;
  if (argKey && argStr) d["args"][argKey] = argStr;
  else if (argKey) d["args"][argKey] = argBool;
  sendJson("event", d, 1);
}

static void sendAck(const char* id, bool ok, const char* err = nullptr, const char* msg = nullptr, int saved = -1) {
  JsonDocument d;
  d["id"] = id;
  d["ok"] = ok;
  if (err) d["error"] = err;
  if (msg) d["msg"] = msg;
  if (saved >= 0) d["saved"] = (saved == 1);
  sendJson("ack", d, 1);
}

static void sendTelemetry(bool slow) {
  static uint32_t telSeq = 0;
  JsonDocument d;
  d["seq"] = telSeq++;                                  // Laufnummer: das Dashboard sieht damit verlorene Pakete (Diagnose)
  if (timeValid()) d["t"] = utcMsNow();
  if (gps.hasFix()) {
    d["lat"] = gps.getLat();
    d["lon"] = gps.getLon();
    d["course"] = gps.getCourse();
  }
  if (speedFilter.valid()) d["speed"] = speedFilter.kmh();      // ohne Fix kein Tempo (nichts erfinden)
  d["cmd_throttle"] = (float)throttleView;
  d["cmd_rudder"] = (float)rudderView;
  d["fix"] = gps.hasFix();
  if (imu.hasHeading()) d["heading"] = imu.getHeading();
  d["roll"] = imu.getRoll();
  d["pitch"] = imu.getPitch();
  WIRE1_LOCK();
  float batV = batteryV(), curMA = currentMA(), bmpC = tempBmpC(), bmpHpa = bmp.readPressure() / 100.0f;
  WIRE1_UNLOCK();
  d["bat_v"] = batV;
  d["bat_a"] = curMA / 1000.0f;
  d["bat_w"] = batV * curMA / 1000.0f;
  d["temp_hull"] = bmpC;
  if (ads.getNtcVoltage() > 0.0f) d["temp_esc"] = tempNtcC();
  d["leak"] = waterLeak();
  d["mode"] = vehicle::modeName((vehicle::Mode)modeView);
  d["armed"] = armedView != 0;
  d["workshop"] = workshopView != 0;                       // Werkstattmodus: Funkmodus ohne Scharfschalten
  d["pump_on"] = pumpTargetPct > 0.0f;
  d["link"] = "wifi";
  if (slow) {
    d["pressure"] = bmpHpa;
    d["sats"] = gps.getSats();
    d["hdop"] = gps.getHdop();
    d["wifi_ssid"] = settingsIni.get("wifi.ssid");
    d["wifi_rssi"] = (int)WiFi.RSSI();
    d["wifi_ip"] = WiFi.localIP().toString();
    d["uptime_s"] = (uint32_t)(millis() / 1000);
    d["fw"] = "1.0.0";
    d["sd"] = sdStore.ready();
  }
  sendJson("telemetry", d, 0);
}

static void runNetCommand(const MqttMessage& m) {
  JsonDocument d;
  if (deserializeJson(d, m.payload)) return;                 // kein gueltiges JSON: keine id, also keine Quittung
  const char* id = d["id"] | "";
  const char* cmd = d["cmd"] | "";
  if (!*id || !*cmd) return;
  int64_t  ts = d["ts"] | (int64_t)0;
  uint32_t ttl = d["ttl_ms"] | (uint32_t)0;
  bool safeCmd = (!strcmp(cmd, "stop") || !strcmp(cmd, "estop") || !strcmp(cmd, "disarm"));   // wirken immer, auch abgelaufen
  if (!safeCmd && ts > 0 && ttl > 0) {
    int64_t now = utcMsNow();
    if (now == 0 || now - ts > (int64_t)ttl) { sendAck(id, false, "expired", "Befehl abgelaufen"); return; }
  }
  JsonObject args = d["args"].as<JsonObject>();

  if (!strcmp(cmd, "ping")) { sendAck(id, true); return; }

  bool vehicleCmd = safeCmd || !strcmp(cmd, "manual") || !strcmp(cmd, "release") || !strcmp(cmd, "arm");   // alles hier geht durch die Sicherheitsschicht (Regeln und Fehlercodes dort)
  if (vehicleCmd) {
    vehicle::Command c;
    c.name = cmd; c.tsMs = ts; c.ttlMs = ttl; c.local = false;
    vehicle::Inputs in;
    in.nowMs = millis();
    in.utcMs = utcMsNow();
    VEHICLE_LOCK();
    vehicle::CmdResult res = vehicleCore.command(c, in);
    VEHICLE_UNLOCK();
    if (res.ok) sendAck(id, true); else sendAck(id, false, vehicle::errName(res.err));
    return;
  }

  if (!strcmp(cmd, "setParams")) {
    if (args.isNull()) { sendAck(id, false, "invalid_arg", "args fehlt"); return; }
    Params tmp = params;
    // Zwei Durchgaenge, weil pumpOn und pumpOff zusammen geaendert werden koennen (Reihenfolge der Pruefung)
    std::string failed;
    int applied = 0;
    for (int pass = 0; pass < 2; pass++) {
      failed.clear();
      applied = 0;
      for (JsonPair kv : args) {
        JsonVariant v = kv.value();
        double val;
        if (v.is<bool>()) val = v.as<bool>() ? 1 : 0;
        else if (v.is<double>()) val = v.as<double>();
        else continue;                                      // Text und Unbekanntes gehoert dem Dashboard, nicht dem Boot
        if (Params::indexOf(kv.key().c_str()) < 0) continue;
        if (tmp.set(kv.key().c_str(), val)) applied++;
        else if (failed.empty()) failed = kv.key().c_str();
      }
      if (failed.empty()) break;
    }
    if (!failed.empty()) { std::string msg = "Wert ungueltig: " + failed; sendAck(id, false, "invalid_arg", msg.c_str()); return; }
    params = tmp;
    applyParamsToVehicle();
    bool saved = saveSettings();
    sendAck(id, true, nullptr, saved ? nullptr : "nicht auf SD-Karte gespeichert (keine Karte?), gilt bis zum Neustart", saved ? 1 : 0);
    return;
  }

  if (!strcmp(cmd, "getParams")) {                           // das Dashboard holt sich beim Verbinden die Werte des Boots
    JsonDocument r;
    r["id"] = id;
    r["ok"] = true;
    JsonObject po = r["params"].to<JsonObject>();
    for (int i = 0; i < Params::count(); i++) po[Params::def(i).key] = params.get(Params::def(i).key);
    r["netMode"] = settingsIni.get("net.mode", "wifi");
    r["sd"] = sdStore.ready();
    sendJson("ack", r, 1);
    return;
  }

  if (!strcmp(cmd, "setNetMode")) {
    const char* mode = args["mode"] | "";
    if (!strcmp(mode, "lte")) { sendAck(id, false, "unsupported", "LTE ist noch nicht eingebaut"); return; }
    if (strcmp(mode, "auto") != 0 && strcmp(mode, "wifi") != 0) { sendAck(id, false, "invalid_arg"); return; }
    settingsIni.set("net.mode", mode);
    bool saved = saveSettings();
    sendAck(id, true, nullptr, saved ? nullptr : "nicht auf SD-Karte gespeichert", saved ? 1 : 0);
    return;
  }

  if (!strcmp(cmd, "setWifi")) {
    std::string ssid = (const char*)(args["ssid"] | ""), pw = (const char*)(args["password"] | "");
    if (ssid.empty() || ssid.size() > 32 || pw.size() < 8 || pw.size() > 63) { sendAck(id, false, "invalid_arg", "Name 1-32, Passwort 8-63 Zeichen"); return; }
    if (wifiPending) { sendAck(id, false, "busy"); return; }
    wifiOldSsid = settingsIni.get("wifi.ssid");
    wifiOldPw = settingsIni.get("wifi.password");
    settingsIni.set("wifi.ssid", ssid);
    settingsIni.set("wifi.password", pw);          // erst im Speicher; auf die Karte erst nach erfolgreicher Verbindung
    wifiPending = true;
    wifiPendingUntil = millis() + 25000;
    netReconnect();
    sendAck(id, true, nullptr, "WLAN wird ausprobiert, Ergebnis kommt als Ereignis wifi_result");
    return;
  }

  if (!strcmp(cmd, "forgetWifi")) {
    settingsIni.remove("wifi.ssid");
    settingsIni.remove("wifi.password");
    bool saved = saveSettings();
    netReconnect();
    sendAck(id, true, nullptr, saved ? nullptr : "nicht auf SD-Karte gespeichert", saved ? 1 : 0);
    return;
  }

  sendAck(id, false, "unsupported", "Befehl ist in der Firmware noch nicht eingebaut");
}

static void mqttUpdate() {
  // Ergebnis eines neuen WLAN-Zugangs aus dem Dashboard
  if (wifiPending) {
    if (wifiWasUp && WiFi.status() == WL_CONNECTED && WiFi.SSID() == String(settingsIni.get("wifi.ssid").c_str())) {
      bool saved = saveSettings();
      wifiPending = false;
      sendEvent("ok", "wifi_result", saved ? "WLAN verbunden und gespeichert" : "WLAN verbunden, aber nicht auf der SD-Karte gespeichert", "ok", true);
    } else if ((int32_t)(millis() - wifiPendingUntil) > 0) {
      wifiPending = false;
      settingsIni.set("wifi.ssid", wifiOldSsid);
      settingsIni.set("wifi.password", wifiOldPw);
      netReconnect();
      sendEvent("warn", "wifi_result", "WLAN-Zugang hat nicht funktioniert, alter Zugang bleibt", "ok", false);
    }
  }

  std::string host = settingsIni.get("mqtt.host"), user = settingsIni.get("mqtt.user"), pw = settingsIni.get("mqtt.password");
  bool configured = !host.empty() && !user.empty() && pw.size() >= 20 && pw.rfind("CHANGE_ME", 0) != 0 && !boatId().empty();
  bool wantUp = configured && wifiWasUp && timeValid();
  if (!wantUp) {
    if (mqtt.started()) { mqtt.stop(); mqttWasUp = false; Serial.print("# MQTT gestoppt (WLAN, Uhrzeit oder Zugang fehlt)\r\n"); }
    return;
  }
  if (mqttRestartFlag && mqtt.started()) { mqtt.stop(); mqttWasUp = false; }
  mqttRestartFlag = false;
  if (!mqtt.started()) {
    int port = (int)settingsIni.getNum("mqtt.port", 443);
    std::string path = settingsIni.get("mqtt.path", "/mqtt");
    char uri[200];
    snprintf(uri, sizeof uri, "wss://%s:%d%s", host.c_str(), port, path.c_str());
    Serial.printf("# MQTT: verbinde mit %s als %s ...\r\n", uri, user.c_str());
    if (!mqtt.begin(uri, boatId(), user, pw, mqttTopic("status"), mqttTopic("cmd"))) Serial.print("# MQTT: Start fehlgeschlagen\r\n");
    return;
  }
  bool up = mqtt.connected();
  if (up && !mqttWasUp) {
    Serial.print("# MQTT verbunden\r\n");
    mqttTelemMs = 0;
    mqttSlowMs = 0;
  }
  if (!up && mqttWasUp) Serial.print("# MQTT getrennt\r\n");
  mqttWasUp = up;
  if (!up) {
    if (mqtt.lastError()[0] && millis() - mqttErrLogMs > 30000) { mqttErrLogMs = millis(); Serial.printf("# MQTT: noch nicht verbunden, letzter Fehler: %s\r\n", mqtt.lastError()); }
    return;
  }
  MqttMessage m;
  while (mqtt.poll(m)) {
    if (m.topic == mqttTopic("cmd")) runNetCommand(m);
  }
  while (evTail != evHead) {                                  // Ereignisse der Sicherheitsschicht melden
    NetEvent ev = evQ[evTail];
    evTail = (evTail + 1) % EVQN;
    switch ((vehicle::EventType)ev.type) {
      case vehicle::EventType::ARMED:          sendEvent("info", "armed", "Boot scharf"); break;
      case vehicle::EventType::DISARMED:       sendEvent("info", "disarmed", "Boot entschaerft"); break;
      case vehicle::EventType::ESTOP:          sendEvent("crit", "estop", "NOT-AUS", "source", false, "boat"); break;
      case vehicle::EventType::ESTOP_RELEASED: sendEvent("info", "estop_released", "NOT-AUS freigegeben"); break;
      case vehicle::EventType::STOPPED:        sendEvent("info", "stopped", "Stopp"); break;
      case vehicle::EventType::FAILSAFE:       sendEvent("warn", "failsafe", "Verbindungsverlust, gestoppt"); break;
      default: break;
    }
  }
  uint32_t now = millis();
  uint32_t period = (uint32_t)params.get("telemetry");
  if (period < 100) period = 100;
  if (mqttTelemMs == 0 || now - mqttTelemMs >= period) {
    bool slow = (mqttSlowMs == 0 || now - mqttSlowMs >= 10000);
    mqttTelemMs = now ? now : 1;
    if (slow) mqttSlowMs = now ? now : 1;
    sendTelemetry(slow);
  }
}

static void printMqttStatus() {
  std::string host = settingsIni.get("mqtt.host");
  if (host.empty()) { Serial.print("# MQTT: kein Server gesetzt (mqtt <host> <port> <benutzer> <passwort>)\r\n"); return; }
  if (mqtt.connected()) Serial.printf("# MQTT: VERBUNDEN mit %s als %s\r\n", host.c_str(), boatId().c_str());
  else if (mqtt.started()) Serial.printf("# MQTT: NICHT verbunden (%s)\r\n", mqtt.lastError()[0] ? mqtt.lastError() : "Versuch laeuft");
  else Serial.print("# MQTT: wartet auf WLAN und Uhrzeit\r\n");
}

// WLAN-Zugang: "wifi" zeigt nur den Namen, "wifi clear" loescht, "wifi <name> <passwort>" setzt und speichert SOFORT auf die SD-Karte.
// Namen mit Leerzeichen in Anfuehrungszeichen. Das Passwort wird nie ausgegeben (die Eingabe selbst zeigt nur dein Terminal).
static void handleWifiLine(const char* p) {
  p += 4;
  while (*p == ' ') p++;
  if (*p == 0) {
    std::string ssid = settingsIni.get("wifi.ssid");
    bool pw = !settingsIni.get("wifi.password").empty();
    Serial.printf("# WLAN: %s, Passwort %s\r\n", ssid.empty() ? "(nicht gesetzt)" : ssid.c_str(), pw ? "gesetzt" : "nicht gesetzt");
    return;
  }
  if (strcmp(p, "clear") == 0) {
    settingsIni.remove("wifi.ssid");
    settingsIni.remove("wifi.password");
    Serial.printf("# WLAN geloescht: %s\r\n", saveSettings() ? "auf SD-Karte gespeichert" : "FEHLER beim Speichern (keine Karte?)");
    netReconnect();
    return;
  }
  std::string ssid, pw;
  if (*p == '"') {
    p++;
    while (*p && *p != '"') ssid += *p++;
    if (*p == '"') p++;
  } else {
    while (*p && *p != ' ') ssid += *p++;
  }
  while (*p == ' ') p++;
  pw = p;
  if (ssid.empty() || ssid.size() > 32 || pw.size() < 8 || pw.size() > 63) {
    Serial.println("# WLAN ABGELEHNT: Name 1 bis 32 Zeichen, Passwort 8 bis 63 Zeichen. Aufruf: wifi <name> <passwort>");
    return;
  }
  settingsIni.set("wifi.ssid", ssid);
  settingsIni.set("wifi.password", pw);
  Serial.printf("# WLAN %s gesetzt: %s\r\n", ssid.c_str(), saveSettings() ? "auf SD-Karte gespeichert" : "FEHLER beim Speichern (keine Karte?), gilt nur bis zum Neustart");
  netReconnect();                                           // neuen Zugang sofort ausprobieren (net zeigt das Ergebnis)
}

// Server-Zugang: "mqtt" zeigt Host, Port, Benutzer (nie das Passwort); "mqtt <host> <port> <benutzer> <passwort>" setzt und speichert SOFORT.
static bool okChars(const std::string& s, const char* extra) {
  for (char c : s) { if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr(extra, c))) return false; }
  return !s.empty();
}
static void handleMqttLine(const char* p) {
  p += 4;
  while (*p == ' ') p++;
  if (*p == 0) {
    Serial.printf("# MQTT: Host %s, Port %s, Benutzer %s, Passwort %s\r\n", settingsIni.get("mqtt.host", "(nicht gesetzt)").c_str(), settingsIni.get("mqtt.port", "(nicht gesetzt)").c_str(),
                  settingsIni.get("mqtt.user", "(nicht gesetzt)").c_str(), settingsIni.get("mqtt.password").empty() ? "nicht gesetzt" : "gesetzt");
    return;
  }
  char host[80] = {0}, user[40] = {0}, pw[140] = {0}; int port = 0;
  if (sscanf(p, "%79s %d %39s %139s", host, &port, user, pw) != 4 || !okChars(host, ".-") || strlen(host) > 64 || port < 1 || port > 65535 ||
      !okChars(user, "._-") || strlen(pw) < 20) {
    Serial.println("# MQTT ABGELEHNT: mqtt <host> <port 1-65535> <benutzer> <passwort mind. 20 Zeichen ohne Leerzeichen>");
    return;
  }
  settingsIni.set("mqtt.host", host);
  settingsIni.setNum("mqtt.port", port);
  settingsIni.set("mqtt.user", user);
  settingsIni.set("mqtt.password", pw);
  mqttRestartFlag = true;
  Serial.printf("# MQTT %s:%d gesetzt: %s\r\n", host, port, saveSettings() ? "auf SD-Karte gespeichert" : "FEHLER beim Speichern (keine Karte?), gilt nur bis zum Neustart");
}

static void handleConsoleLine(String s) {
  s.trim();
  if (strncasecmp(s.c_str(), "mqtt", 4) == 0 && (s.c_str()[4] == 0 || s.c_str()[4] == ' ')) { handleMqttLine(s.c_str()); return; }
  if (strncasecmp(s.c_str(), "wifi", 4) == 0 && (s.c_str()[4] == 0 || s.c_str()[4] == ' ')) { handleWifiLine(s.c_str()); return; }   // vor dem Kleinschreiben: Passwort ist gross/klein-empfindlich
  s.toLowerCase();
  if (s.length() == 0) return;
  if (s == "help" || s == "?") {
    Serial.println("# Fahren: reset (Neustart) | status | stop | estop | release | disarm | manual | arm");
    Serial.println("# Daten (sonst ist die Ausgabe still): sensors | watch <s> | rc <s> | quiet");
    Serial.println("# Einstellungen: params | set <name> <wert> | save | wifi | wifi <name> <passwort> | wifi clear");
    Serial.println("# Server und Netz: mqtt | mqtt <host> <port> <benutzer> <passwort> | boat <kennung> | net (Status) | net auto|wifi");
    return;
  }
  if (s == "status") {
    Serial.printf("# Modus %s, scharf %s, NOT-AUS %s, Werkstatt %s, Motor %s\r\n", vehicle::modeName((vehicle::Mode)modeView), armedView ? "ja" : "nein", estopView ? "JA" : "nein",
                  vehicleCore.workshop() ? "ja" : "nein", motorReleasedView ? "freigegeben" : "gesperrt");
    return;
  }
  if (s == "sensors") { sensorsOnce = true; return; }
  if (s == "reset") {
    // Neustart: nur wenn nicht scharf (danach ist alles aus und entschaerft, wie nach dem Einschalten). Nicht gespeicherte Werte (set ohne save) gehen verloren.
    if (armedView) { Serial.println("# reset ABGELEHNT: Boot ist scharf, zuerst disarm"); return; }
    Serial.println("# Neustart ...");
    Serial.flush();
    delay(100);
    ESP.restart();
    return;
  }
  // Netzart: lte gibt es nur vom Dashboard (kostet Geld), nicht von der Konsole
  if (s == "net" || s == "net auto" || s == "net wifi") {
    if (s != "net") { settingsIni.set("net.mode", s.c_str() + 4); Serial.printf("# Netzart %s: %s\r\n", s.c_str() + 4, saveSettings() ? "auf SD-Karte gespeichert" : "FEHLER beim Speichern"); }
    else { printNetStatus(); printMqttStatus(); }
    return;
  }
  if (s.length() > 5 && strncmp(s.c_str(), "boat ", 5) == 0) {
    std::string id = s.c_str() + 5;
    if (!okChars(id, "-_") || id.size() < 3 || id.size() > 32) { Serial.println("# boat ABGELEHNT: 3 bis 32 Zeichen, nur Buchstaben, Ziffern, - und _"); return; }
    settingsIni.set("boat.id", id);
    mqttRestartFlag = true;
    Serial.printf("# Boots-Kennung %s: %s\r\n", id.c_str(), saveSettings() ? "auf SD-Karte gespeichert" : "FEHLER beim Speichern");
    return;
  }
  if (s == "quiet") { rcStreamUntil = 0; watchUntil = 0; sensorsOnce = false; Serial.println("# still"); return; }
  {
    char w[12] = {0}; int sec = 0;
    int n = sscanf(s.c_str(), "%11s %d", w, &sec);
    bool isRc = (strcmp(w, "rc") == 0), isWatch = (strcmp(w, "watch") == 0);
    if (n >= 1 && (isRc || isWatch)) {
      if (n < 2) sec = 10;                           // ohne Angabe 10 s
      if (sec < 1) sec = 1;
      if (sec > 3600) sec = 3600;
      uint32_t until = millis() + (uint32_t)sec * 1000UL;
      if (until == 0) until = 1;
      if (isRc) rcStreamUntil = until; else watchUntil = until;
      Serial.printf("# %s fuer %d s (quiet beendet es)\r\n", isRc ? "rc" : "watch", sec);
      return;
    }
  }
  if (s == "params") {
    for (int i = 0; i < Params::count(); i++) Serial.printf("# %s = %.4g\r\n", Params::def(i).key, params.get(Params::def(i).key));
    return;
  }
  if (s == "save") {
    Serial.printf("# save: %s\r\n", saveSettings() ? "OK (auf SD-Karte geschrieben)" : "FEHLER (keine Karte oder Schreibfehler)");
    return;
  }
  {
    char key[32] = {0}; double val = 0;
    if (sscanf(s.c_str(), "set %31s %lf", key, &val) == 2) {
      bool ok = params.set(key, val);
      Serial.printf("# set %s: %s\r\n", key, ok ? "OK (mit save dauerhaft speichern)" : "ABGELEHNT (unbekannt, ausserhalb des Bereichs oder pumpOn/pumpOff zu nah)");
      return;
    }
  }
  vehicle::Command c;
  c.name = s.c_str();
  c.local = true;
  vehicle::Inputs in;
  in.nowMs = millis();
  VEHICLE_LOCK();
  vehicle::CmdResult res = vehicleCore.command(c, in);
  VEHICLE_UNLOCK();
  if (!res.ok && res.err == vehicle::Err::UNSUPPORTED && s != "soft" && s != "start" && s != "rth") {
    Serial.printf("# unbekannter Befehl: %s (help zeigt die Liste)\r\n", s.c_str());
    return;
  }
  Serial.printf("# %s: %s %s\r\n", s.c_str(), res.ok ? "OK" : "ABGELEHNT", res.ok ? "" : vehicle::errName(res.err));
}

void loop() {
    netUpdate();
    mqttUpdate();
    // Konsole lesen
    static String consoleBuf;
    while (Serial.available() > 0) {
      char ch = (char)Serial.read();
      if (ch == '\n' || ch == '\r') {
        if (consoleBuf.length() > 0) { Serial.print("\r\n"); handleConsoleLine(consoleBuf); consoleBuf = ""; }   // CR und LF zusammen ergeben nur eine Zeile
      } else if (ch == 8 || ch == 127) {                          // Rueckschritt
        if (consoleBuf.length() > 0) { consoleBuf.remove(consoleBuf.length() - 1); Serial.print("\b \b"); }
      } else if (ch == 27 || ch == 3) {                           // Esc oder Strg+C: Eingabe verwerfen
        consoleBuf = ""; Serial.print("\r\n");
      } else if (ch >= 32 && consoleBuf.length() < 120) {
        consoleBuf += ch;
        // Echo, damit man sieht, was man tippt. Nach "wifi " und "mqtt " (Passwoerter) nur Sternchen.
        bool secret = consoleBuf.length() > 5 && (strncasecmp(consoleBuf.c_str(), "wifi ", 5) == 0 || strncasecmp(consoleBuf.c_str(), "mqtt ", 5) == 0);
        Serial.print(secret ? '*' : ch);
      }
    }
    // Maschinenlesbare Fernsteuer-Zeile alle 100 ms (fuer firmware/TESTS/rc_test/rc_test.py):
    //   RC,ms,signal,qualitaet,frames_pro_s,max_pause_ms,motor_frei,kanal1..kanal10 (roh)
    //   danach Flag «Frame verloren» und Flag «Failsafe» des letzten Frames (0/1)
    static uint32_t tFastMs = 0;
    static uint32_t tSlowMs = 0;
    {   // Tempo-Filter alle 200 ms nachfuehren (GPS + Ruhe der IMU + Gasbefehl)
      static uint32_t tSpeedMs = 0;
      if (millis() - tSpeedMs >= 200) {
        tSpeedMs = millis();
        float gyro = sqrtf(imu.getGyroX() * imu.getGyroX() + imu.getGyroY() * imu.getGyroY() + imu.getGyroZ() * imu.getGyroZ());
        float acc = sqrtf(imu.getAccelX() * imu.getAccelX() + imu.getAccelY() * imu.getAccelY() + imu.getAccelZ() * imu.getAccelZ());
        speedFilter.update(millis(), gps.hasFix(), gps.getSpeedKmh(), gps.getSats(), gps.getHdop(), (float)throttleView, gyro, acc);
      }
    }
    if (streamActive(rcStreamUntil) && millis() - tFastMs >= 100) {
      tFastMs = millis();
      Serial.printf("RC,%lu,%d,%.0f,%.0f,%u,%d,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%d,%d\r\n", (unsigned long)millis(), rc.hasSignal() ? 1 : 0, rc.getLinkQuality(), rc.getFrameRate(),
                    rc.getMaxGapMs(), motorReleasedView ? 1 : 0, rc.getRaw(0), rc.getRaw(1), rc.getRaw(2), rc.getRaw(3), rc.getRaw(4), rc.getRaw(5), rc.getRaw(6),
                    rc.getRaw(7), rc.getRaw(8), rc.getRaw(9), rc.isFrameLost() ? 1 : 0, rc.isFailsafe() ? 1 : 0);
    }
    // Der Rest (Anzeige aller Sensoren, Pumpe, Lichter) nur einmal pro Sekunde
    if (millis() - tSlowMs < 1000) {
      delay(10);
      return;
    }
    tSlowMs = millis();
    if (!streamActive(watchUntil) && !sensorsOnce) return;     // Standard: still
    sensorsOnce = false;

    Serial.printf("  Throttle: %.1f %%\r\n", rc.getChannel(ThrottleChannel));
    Serial.printf("  Rudder:   %.1f %%\r\n", rc.getChannel(RudderChannel));
    Serial.printf("  Signal: %d %%\r\n", rc.hasSignal());
    Serial.printf("  Funk: Qualitaet %.0f %%, %.0f Frames/s, laengste Pause %u ms\r\n", rc.getLinkQuality(), rc.getFrameRate(), rc.getMaxGapMs());
    // Rohwerte aller 10 Kanaele (SBUS 172 = 0 %, 992 = Mitte, 1811 = 100 %), zum Pruefen der Kanalzuordnung und der Endpunkte am Sender
    Serial.printf("  Kanaele roh: %u %u %u %u %u %u %u %u %u %u\r\n", rc.getRaw(0), rc.getRaw(1), rc.getRaw(2), rc.getRaw(3), rc.getRaw(4),
                  rc.getRaw(5), rc.getRaw(6), rc.getRaw(7), rc.getRaw(8), rc.getRaw(9));
    if (imu.hasHeading()) {
      Serial.printf(" iMU: Roll %.1f °, Pitch %.1f °, Kurs %.1f ° (nur Magnet %.1f °)%s\r\n", imu.getRoll(), imu.getPitch(), imu.getHeading(), imu.getHeadingMag(),
                    imu.isMagDisturbed() ? "  Magnetfeld gestoert" : "");
    } else {
      // Der Kurs startet erst, wenn die Feldstaerke zur Kalibrierung passt (sonst wuerde ein falscher Kurs gehalten).
      Serial.printf(" iMU: Roll %.1f °, Pitch %.1f °, Kurs UNGUELTIG (Magnet allein %.1f °, Feld %.2f G statt %.2f G: Boot weg von Metall, Motor, Stahl)\r\n", imu.getRoll(), imu.getPitch(),
                    imu.getHeadingMag(), sqrtf(imu.getMagX() * imu.getMagX() + imu.getMagY() * imu.getMagY() + imu.getMagZ() * imu.getMagZ()), 0.45f);
    }
    Serial.printf("  Mag: %.3f, %.3f, %.3f\r\n", imu.getMagX(), imu.getMagY(), imu.getMagZ());
    Serial.printf("  Accel: %.3f, %.3f, %.3f\r\n", imu.getAccelX(), imu.getAccelY(), imu.getAccelZ());
    Serial.printf("  Gyro:  %.3f, %.3f, %.3f\r\n", imu.getGyroX(), imu.getGyroY(), imu.getGyroZ());
    // INA226 und BMP280 liegen am Bus 2: nur mit Mutex (der Licht-Task benutzt ihn auch)
    WIRE1_LOCK();
    float batV = batteryV(), curMA = currentMA(), bmpC = tempBmpC(), bmpHpa = bmp.readPressure() / 100.0f;
    WIRE1_UNLOCK();
    Serial.printf("  Akku: %.2f V, %.0f mA (abgeglichen)\r\n", batV, curMA);
    Serial.printf("  Temperatur: NTC %.2f °C, BMP280 %.2f °C, Druck %.1f hPa\r\n", tempNtcC(), bmpC, bmpHpa);
    Serial.printf("  Wasser: %.3f V  %s\r\n", ads.getWaterVoltage(), waterLeak() ? "LECK ERKANNT" : "trocken");
    Serial.printf("  Pumpe: %.0f %%\r\n", (float)pumpTargetPct);

    if (gps.hasFix()) {
        Serial.printf("  GPS: %.6f, %.6f  %.1f km/h roh, %.1f km/h gefiltert%s  %.0f°  Sats %d  HDOP %.1f  (%lu Baud, %.0f Hz)\r\n",
        gps.getLat(), gps.getLon(), gps.getSpeedKmh(), speedFilter.valid() ? speedFilter.kmh() : 0.0f, speedFilter.still() ? " (steht)" : "", gps.getCourse(), gps.getSats(), gps.getHdop(), (unsigned long)gps.getBaud(), gps.getRateHz());
    } else {
        Serial.printf("  GPS: kein Fix (Sats %d)\r\n", gps.getSats());
    }
    
    Serial.println("--------------------------------------------------");

    // Pumpe und Lichter gehoeren NICHT mehr der Fernsteuerung (Entscheidung 30.11.): die Pumpe folgt dem Motor (controllerTask),
    // die Lichter kommen vom Dashboard und sind bis dahin aus.
    Serial.printf("  Modus: %s, scharf: %s, NOT-AUS: %s, Werkstatt: %s, Motor: %s\r\n", vehicle::modeName((vehicle::Mode)modeView), armedView ? "ja" : "nein", estopView ? "JA" : "nein",
                  vehicleCore.workshop() ? "ja" : "nein", motorReleasedView ? "freigegeben" : "gesperrt (Funk und Gashebel unten abwarten)");
}
 
