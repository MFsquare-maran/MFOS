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
#include "Navigator.h"
#include "LteLink.h"
#include <time.h>
// ===================================================================
//  KONSOLE: Ausgabe geht an USB UND (auf Wunsch des Dashboards) per MQTT an die Konsole im Dashboard
// ===================================================================
//  Ab hier steht `Serial` fuer diese Klasse: alles, was main.cpp ausgibt, geht an den USB-Anschluss und, solange das Dashboard die Konsole
//  geoeffnet hat (consoleRemoteUntil), zeilenweise in eine kleine Warteschlange, die mqttUpdate() auf mfos/<id>/console sendet.
//  Wichtig fuer LTE: dann ist der USB-Anschluss fuers Modem umgelegt, die Konsole im Dashboard bleibt.
static volatile uint32_t consoleRemoteUntil = 0;
class ConsoleTee : public Print {
 public:
  void begin(unsigned long baud) { ::Serial.begin(baud); }
  void end() { ::Serial.end(); }
  int available() { return ::Serial.available(); }
  int read() { return ::Serial.read(); }
  void flush() { ::Serial.flush(); }
  using Print::write;
  size_t write(uint8_t c) override { ::Serial.write(c); capture(c); return 1; }
  size_t write(const uint8_t* b, size_t n) override { ::Serial.write(b, n); for (size_t i = 0; i < n; i++) capture(b[i]); return n; }
  // naechste mitgeschnittene Zeile holen (false = keine)
  bool pop(char* out, size_t cap) {
    bool got = false;
    portENTER_CRITICAL(&mux_);
    if (qt_ != qh_) { strncpy(out, q_[qt_], cap - 1); out[cap - 1] = 0; qt_ = (qt_ + 1) % QN; got = true; }
    portEXIT_CRITICAL(&mux_);
    return got;
  }
 private:
  static const int QN = 40, LW = 160;
  char q_[QN][LW];
  char cur_[LW];
  int curN_ = 0, qh_ = 0, qt_ = 0;
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
  void capture(uint8_t c) {
    uint32_t u = consoleRemoteUntil;
    if (u == 0 || (int32_t)(u - millis()) <= 0) return;           // das Dashboard hat die Konsole nicht offen
    if (c == '\r') return;
    portENTER_CRITICAL(&mux_);
    if (c == '\n') {
      cur_[curN_] = 0;
      if (curN_ > 0) { strncpy(q_[qh_], cur_, LW - 1); q_[qh_][LW - 1] = 0; qh_ = (qh_ + 1) % QN; if (qh_ == qt_) qt_ = (qt_ + 1) % QN; }   // voll: aelteste Zeile verwerfen
      curN_ = 0;
    } else if (curN_ < LW - 1) {
      cur_[curN_++] = (char)c;
    }
    portEXIT_CRITICAL(&mux_);
  }
};
static ConsoleTee Console;
#define Serial Console
           // Sicherheitsschicht (scharf, NOT-AUS, Modus, Funk, Verbindung)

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

// ===================================================================
//  NAVIGATION  (lib/Nav)  –  Fahrgebiet, Kurs, Return Home. Liefert nur Sollwerte; entscheiden tut die Sicherheitsschicht (Vehicle).
// ===================================================================
//  Alles hier ist auf dem Wasser NICHT erprobt: der P-Regler (Kurs, Tempo) und die 14 km/h bei 100 % Gas sind Annahmen.
static nav::Navigator navi;
static SemaphoreHandle_t navMutex = nullptr;               // schuetzt navi (controllerTask und Befehle aus loop())
#define NAV_LOCK()   xSemaphoreTake(navMutex, portMAX_DELAY)
#define NAV_UNLOCK() xSemaphoreGive(navMutex)
static std::string missionId, missionName;                 // Kurs im Boot (Kennung und Name)
static volatile bool     navOutValid = false;              // letzter Sollwert der Navigation (vom controllerTask gesetzt)
static volatile float    navThr = 0, navRud = 50;
static volatile uint32_t navOutMs = 0;
static volatile int      wpActiveView = 0, wpCountView = 0, fencePointsView = 0, roundView = 1;
static volatile uint8_t  lightModeView = 0, pumpModeView = 0;   // Pumpe: 0 auto, 1 ein, 2 aus
static int               lightPrevMode = 0;
static bool              lightSaved = false;
static float             mahTotal = 0, whTotal = 0;        // Verbrauch (aus INA226 aufsummiert), auf der SD-Karte gesichert
// ---- LTE (nur Arduino-Core 3.x, siehe lib/Lte): nur auf Befehl des Dashboards, nie dauerhaft ----
static LteLink           lte;
static bool              lteSession = false;              // LTE ist gewuenscht (gilt nur bis zum Neustart, danach wieder WLAN und USB-Konsole)
static uint8_t           lteFailCount = 0;
static uint32_t          lteRetryMs = 0;
static float             lteMbReset = 0, lteMbTotal = 0;  // LTE-Datenzaehler in MB (Schaetzung aus den MQTT-Nutzdaten plus Zuschlag)
static void lteSerialEnd() { Serial.end(); }              // UART0 gehoert waehrend LTE dem Modem
static void lteSerialBegin() { Serial.begin(115200); }
static volatile uint32_t lastDashMs = 0;                   // letzter Befehl oder Herzschlag vom Dashboard
static volatile bool     dashEver = false;

static void loadNavState();                                // beim Start (setup)
static void saveActiveIndex();
static bool applyLight(int mode);

static nav::NavParams navParams() {
  nav::NavParams P;
  P.cruiseKmh = (float)params.get("cruiseSpeed");
  P.maxThrottlePct = (float)params.get("maxThrottle");
  P.arriveRadius = (float)params.get("arriveRadius");
  P.loop = params.get("loop") != 0.0;
  P.loopCount = (int)params.get("loopCount");
  return P;
}
static volatile bool mqttUpView = false;      // MQTT steht (fuer die Sicherheitsschicht)

// ---- Kuehlpumpe (Ersatzregel, bis es eine Temperaturregel und das Dashboard gibt) ----
//  Gemessen (Hardware-Test): die Pumpe foerdert erst ab etwa 70 % PWM, darum nur aus oder 100 %.
//  Regel (Modus auto): Temperatur mit Hysterese, Schwellen pumpOn/pumpOff aus den Einstellungen (im Dashboard aenderbar).
//  Ist der Temperaturfuehler ungueltig, laeuft die Pumpe, solange der Motor laeuft, plus PUMP_RUNON_MS danach.
#define PUMP_MOTOR_MIN_PCT   5.0f
#define PUMP_RUNON_MS        15000
// Pumpen-Regler (0 bis 100): 0 = aus, groesser 0 = 70 % PWM, 100 = 100 %, dazwischen linear (die Pumpe foerdert erst ab 70 %, gemessen im Hardware-Test)
static float pumpEffective(double v) { return v <= 0.0 ? 0.0f : 70.0f + 30.0f * (float)(v > 100.0 ? 100.0 : v) / 100.0f; }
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



// Navigation im controllerTask (alle 100 ms): Sollwerte rechnen, Ereignisse an die Sicherheitsschicht geben, Licht aus dem Kurs.
static void runNavigation() {
  static uint32_t invalidSinceMs = 0;
  uint8_t mode = modeView;
  bool navMode = (mode == (uint8_t)vehicle::Mode::AUTO || mode == (uint8_t)vehicle::Mode::RTH);

  nav::NavInput in;
  in.posValid = gps.hasFix() && gps.getSats() >= 4 && gps.getHdop() <= 5.0f;
  in.pos.lat = gps.getLat(); in.pos.lon = gps.getLon();
  in.headingValid = imu.hasHeading();
  in.headingDeg = imu.getHeading();
  in.courseDeg = gps.getCourse();
  in.speedKmh = speedFilter.valid() ? speedFilter.kmh() : gps.getSpeedKmh();

  nav::NavEvent evs[6]; int nEv = 0;
  int lightReq;
  NAV_LOCK();
  if (!navMode && navi.mode() != nav::Navigator::Mode::IDLE) navi.stop();      // der Modus ist weg (NOT-AUS, Stopp, Verbindungsverlust)
  nav::NavOutput o = navi.update(millis(), in, navParams());
  for (; nEv < 6;) { nav::NavEvent e = navi.popEvent(); if (e.type == nav::NavEventType::NONE) break; evs[nEv++] = e; }
  lightReq = navi.takeLight();
  wpActiveView = navi.active() + 1;
  roundView = navi.round();
  NAV_UNLOCK();

  navThr = o.throttlePct; navRud = o.rudderPct; navOutValid = o.valid; navOutMs = millis();

  for (int i = 0; i < nEv; i++) {
    VEHICLE_LOCK();
    switch (evs[i].type) {
      case nav::NavEventType::MISSION_DONE:  vehicleCore.autoEnded(vehicle::EventType::MISSION_DONE, "Mission abgeschlossen"); break;
      case nav::NavEventType::HOME_REACHED:  vehicleCore.autoEnded(vehicle::EventType::HOME_REACHED, "Home erreicht"); break;
      case nav::NavEventType::FENCE_EXIT:    vehicleCore.autoEnded(vehicle::EventType::GEOFENCE_EXIT, "Fahrgebiet verlassen"); break;
      case nav::NavEventType::NO_ROUTE:      vehicleCore.autoEnded(vehicle::EventType::STOPPED, "Kein Weg im Fahrgebiet"); break;
      default: break;
    }
    VEHICLE_UNLOCK();
  }
  if (lightReq != -1) {
    if (lightReq >= 0) { if (!lightSaved) { lightPrevMode = lightModeView; lightSaved = true; } applyLight(lightReq); }
    else if (lightSaved) { applyLight(lightPrevMode); lightSaved = false; }
  }
  // Ohne gueltigen Sollwert (kein GPS, kein Kurs) mehr als 3 s in AUTO oder RTH: Stopp
  if (navMode && !o.valid && navi.mode() != nav::Navigator::Mode::IDLE) {
    if (invalidSinceMs == 0) invalidSinceMs = millis();
    if (millis() - invalidSinceMs > 3000) {
      VEHICLE_LOCK(); vehicleCore.autoEnded(vehicle::EventType::STOPPED, "Kein GPS oder kein Kurs"); VEHICLE_UNLOCK();
      NAV_LOCK(); navi.stop(); NAV_UNLOCK();
      invalidSinceMs = 0;
    }
  } else {
    invalidSinceMs = 0;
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
    {   // Verbindung zum Dashboard: MQTT steht UND das Dashboard hat sich innerhalb von linkTimeout gemeldet (Befehl oder Herzschlag `ping`)
      uint32_t to = (uint32_t)(params.get("linkTimeout") * 1000.0);
      vin.linkUp = mqttUpView && dashEver && (uint32_t)(millis() - lastDashMs) < to;
    }
    {   // Navigation alle 100 ms; der letzte Sollwert gilt hoechstens 500 ms
      static uint32_t tNavMs = 0;
      if (millis() - tNavMs >= 100) { tNavMs = millis(); runNavigation(); }
      vin.navValid = navOutValid && (uint32_t)(millis() - navOutMs) < 500;
      vin.navThrottlePct = navThr;
      vin.navRudderPct = navRud;
    }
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
        if (pumpModeView == 1) want = true;            // von Hand ein
        else if (pumpModeView == 2) want = false;      // von Hand aus
        pumpWasOn = want;
        pumpTargetPct = want ? pumpEffective(params.get("pumpSpeed")) : 0.0f;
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
  lte.setSerialHooks(lteSerialEnd, lteSerialBegin);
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
  navMutex = xSemaphoreCreateMutex();

  // SD-Karte: Einstellungen laden (Parameter, Abgleich, WLAN). Ohne Karte gelten die Standardwerte.
  if (sdStore.begin(SD_SCLK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN)) {
    Serial.printf("  SD-Karte : OK (%llu MB)\r\n", (unsigned long long)sdStore.sizeMB());
    if (sdStore.load(settingsIni)) { applySettings(); applyParamsToVehicle(); Serial.println("  Einstell. : aus /mfos.ini geladen"); }
    else { Serial.println("  Einstell. : keine /mfos.ini, Standardwerte (wird beim Speichern angelegt)"); }
  } else {
    Serial.println("  SD-Karte : keine Karte (Standardwerte, Speichern nicht moeglich)");
  }
  // (vehicleMutex wird weiter oben angelegt, vor dem Laden der Einstellungen)
  loadNavState();                           // Home, Fahrgebiet, aktiver Kurs, Zaehler von der SD-Karte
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
// LTE: Modem und PPP laufen im eigenen Task (lib/Lte). Hier nur anstossen, melden und bei Fehlern begrenzt neu versuchen.
static void netUpdateLte() {
  if (!LteLink::supported()) { lteSession = false; Serial.print("# LTE: braucht die Firmware mit Arduino-Core 3.x (Umgebung MFOS_Main_core3)\r\n"); return; }
  if (wifiStarted) { WiFi.disconnect(true); WiFi.mode(WIFI_OFF); wifiStarted = false; wifiWasUp = false; Serial.print("# WLAN aus (LTE aktiv)\r\n"); }
  static LteLink::State last = LteLink::State::OFF;
  LteLink::State st = lte.state();
  if (st != last) {
    last = st;
    if (st == LteLink::State::CONNECTED) {
      Serial.printf("# LTE verbunden: %s, IP %s, Signal %d dBm\r\n", lte.op().c_str(), lte.ip().c_str(), lte.rssiDbm());
      lteFailCount = 0;
      if (!ntpStarted) { configTime(0, 0, "pool.ntp.org", "time.cloudflare.com"); ntpStarted = true; }
    } else if (st == LteLink::State::FAILED) {
      Serial.printf("# LTE Fehler: %s\r\n", lte.error());
      lteFailCount++; lteRetryMs = millis();
    }
  }
  if (lte.busy() || st == LteLink::State::CONNECTED) return;
  if (st == LteLink::State::FAILED) {
    if (lteFailCount >= 3) { lteSession = false; Serial.print("# LTE: 3 Versuche fehlgeschlagen, zurueck auf WLAN\r\n"); return; }
    if (millis() - lteRetryMs < 60000) return;                      // eine Minute Pause zwischen den Versuchen
  }
  std::string apn = settingsIni.get("lte.apn");
  if (apn.empty()) { lteSession = false; Serial.print("# LTE: APN fehlt (lte apn <apn>)\r\n"); return; }
  lte.configure(apn, settingsIni.get("lte.pin"));
  Serial.print("# LTE: starte das Modem. Die USB-Konsole ist ab jetzt aus, bis LTE endet (Konsole im Dashboard bleibt).\r\n");
  lte.start(12, LTE_PWRKEY_PIN, LTE_TX_PIN, LTE_RX_PIN);
}

static void netUpdate() {
  if (lteSession) { netUpdateLte(); return; }                   // LTE gewuenscht: WLAN bleibt aus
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
//  NAVIGATION: Speicher auf der SD-Karte (Fahrgebiet, Kurse, Home, Zaehler) und Licht
// ===================================================================
//  /fence.txt          Fahrgebiet:  "P lat lon" je Eckpunkt, "Z" beginnt eine Sperrflaeche, "z lat lon" ihre Punkte
//  /kurse/<id>.txt     Kurs:        "M id", "N name", dann "W lat lon speed radius hold light home" je Wegpunkt (-1 = nicht gesetzt)
//  /aktiv.txt          aktiver Kurs "id" und Index
//  mfos.ini [home]     lat, lon     [counters] mah, wh
static bool validId(const std::string& id) {
  if (id.empty() || id.size() > 32) return false;
  for (char c : id) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
  return true;
}
static std::string coordText(double v) { char b[24]; snprintf(b, sizeof b, "%.7f", v); return b; }

static bool saveFence() {
  std::string s;
  const nav::Fence& f = navi.fence();
  for (auto& p : f.poly()) s += "P " + coordText(p.lat) + " " + coordText(p.lon) + "\n";
  for (auto& z : f.zones()) {
    s += "Z\n";
    for (auto& p : z.pts) s += "z " + coordText(p.lat) + " " + coordText(p.lon) + "\n";
  }
  return sdStore.writeText("/fence.txt", s);
}

static bool parseFence(const std::string& text, std::vector<nav::LL>& poly, std::vector<nav::Fence::Zone>& zones) {
  poly.clear(); zones.clear();
  size_t pos = 0;
  while (pos < text.size()) {
    size_t e = text.find('\n', pos); if (e == std::string::npos) e = text.size();
    std::string line = text.substr(pos, e - pos); pos = e + 1;
    double la, lo;
    if (line.size() > 2 && line[0] == 'P' && sscanf(line.c_str() + 1, "%lf %lf", &la, &lo) == 2) { nav::LL p; p.lat = la; p.lon = lo; poly.push_back(p); }
    else if (line.size() >= 1 && line[0] == 'Z') { zones.push_back(nav::Fence::Zone()); }
    else if (line.size() > 2 && line[0] == 'z' && !zones.empty() && sscanf(line.c_str() + 1, "%lf %lf", &la, &lo) == 2) { nav::LL p; p.lat = la; p.lon = lo; zones.back().pts.push_back(p); }
  }
  return poly.size() >= 3;
}

static std::string missionPath(const std::string& id) { return "/kurse/" + id + ".txt"; }

// Navi-Zustand -> Datei (Aufrufer haelt NAV_LOCK nicht noetig: nur lesen eines ruhenden Kurses; Kurs aendert sich nur aus loop())
static bool saveMissionFile() {
  if (!validId(missionId)) return false;
  std::string s = "M " + missionId + "\n";
  std::string nm = missionName;
  for (auto& c : nm) if (c == '\n' || c == '\r') c = ' ';
  s += "N " + nm + "\n";
  char b[160];
  for (size_t i = 0; i < navi.count(); i++) {
    const nav::Waypoint& w = navi.wp(i);
    snprintf(b, sizeof b, "W %.7f %.7f %.3f %.3f %.3f %d %d\n", w.p.lat, w.p.lon, w.speed, w.radius, w.hold, w.light, w.home ? 1 : 0);
    s += b;
  }
  sdStore.makeDir("/kurse");
  return sdStore.writeText(missionPath(missionId).c_str(), s);
}

static bool loadMissionFile(const std::string& id) {
  std::string text;
  if (!validId(id) || !sdStore.readText(missionPath(id).c_str(), text, 65536)) return false;
  std::vector<nav::Waypoint> wps;
  std::string name;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t e = text.find('\n', pos); if (e == std::string::npos) e = text.size();
    std::string line = text.substr(pos, e - pos); pos = e + 1;
    if (line.size() > 2 && line[0] == 'N') { name = line.substr(2); continue; }
    if (line.size() > 2 && line[0] == 'W') {
      nav::Waypoint w; double la, lo; float sp, ra, ho; int li, hm;
      if (sscanf(line.c_str() + 1, "%lf %lf %f %f %f %d %d", &la, &lo, &sp, &ra, &ho, &li, &hm) == 7) {
        w.p.lat = la; w.p.lon = lo; w.speed = sp; w.radius = ra; w.hold = ho; w.light = li; w.home = (hm != 0);
        wps.push_back(w);
      }
    }
  }
  if (wps.empty() || wps.size() > nav::Navigator::MAX_WPS) return false;
  NAV_LOCK();
  navi.clearMission();
  for (auto& w : wps) navi.addWaypoint(w);
  navi.setActive(0);
  NAV_UNLOCK();
  missionId = id; missionName = name;
  wpCountView = (int)wps.size();
  VEHICLE_LOCK(); vehicleCore.setMissionLoaded(true); VEHICLE_UNLOCK();
  return true;
}

static void saveActiveIndex() {
  if (missionId.empty()) return;
  char b[96];
  snprintf(b, sizeof b, "%s\n%d\n", missionId.c_str(), navi.active());
  sdStore.writeText("/aktiv.txt", b);
}

static void saveHomeIni() {
  settingsIni.set("home.lat", coordText(navi.home().lat));
  settingsIni.set("home.lon", coordText(navi.home().lon));
  saveSettings();
}

static void saveCounters() {
  settingsIni.setNum("counters.mah", mahTotal);
  settingsIni.setNum("counters.wh", whTotal);
  settingsIni.setNum("lte.mb_total", lteMbTotal);
  settingsIni.setNum("lte.mb_reset", lteMbReset);
  saveSettings();
}

static bool applyLight(int mode) {
  if (mode < 0 || mode > 5) return false;
  WIRE1_LOCK();
  lights.set_mode(mode);
  WIRE1_UNLOCK();
  lightModeView = (uint8_t)mode;
  return true;
}

// Beim Start: Home, Fahrgebiet, aktiver Kurs und Zaehler von der SD-Karte
static void loadNavState() {
  if (settingsIni.has("home.lat") && settingsIni.has("home.lon")) {
    nav::LL h; h.lat = settingsIni.getNum("home.lat", 0); h.lon = settingsIni.getNum("home.lon", 0);
    if (std::fabs(h.lat) <= 90 && std::fabs(h.lon) <= 180 && (h.lat != 0 || h.lon != 0)) { navi.setHome(h); VEHICLE_LOCK(); vehicleCore.setHomeSet(true); VEHICLE_UNLOCK(); }
  }
  mahTotal = (float)settingsIni.getNum("counters.mah", 0);
  lteMbTotal = (float)settingsIni.getNum("lte.mb_total", 0);
  lteMbReset = (float)settingsIni.getNum("lte.mb_reset", 0);
  whTotal = (float)settingsIni.getNum("counters.wh", 0);
  std::string text;
  if (sdStore.readText("/fence.txt", text, 16384)) {
    std::vector<nav::LL> poly; std::vector<nav::Fence::Zone> zones;
    if (parseFence(text, poly, zones)) {
      nav::LL h = navi.home();
      nav::Fence::Err e = navi.fence().set(poly, zones, navi.hasHome() ? &h : nullptr);
      if (e == nav::Fence::Err::OK) {
        fencePointsView = (int)poly.size();
        VEHICLE_LOCK(); vehicleCore.setFenceValid(true); VEHICLE_UNLOCK();
        Serial.printf("  Fahrgebiet: %d Punkte geladen\r\n", (int)poly.size());
      } else {
        Serial.printf("  Fahrgebiet: Datei ungueltig (%s), nicht geladen\r\n", nav::Fence::errText(e));
      }
    }
  }
  if (sdStore.readText("/aktiv.txt", text, 256)) {
    char id[40] = {0}; int idx = 0;
    if (sscanf(text.c_str(), "%39s %d", id, &idx) >= 1 && loadMissionFile(id)) {
      NAV_LOCK(); navi.setActive(idx); NAV_UNLOCK();
      Serial.printf("  Kurs      : %s (%d Punkte, ab Punkt %d)\r\n", missionName.c_str(), (int)navi.count(), idx + 1);
    }
  }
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
  if (wpCountView > 0) { d["wp_active"] = (int)wpActiveView; d["mission_id"] = missionId; d["mission_name"] = missionName; d["round"] = (int)roundView; }
  d["fence"] = (int)fencePointsView;
  d["rc_signal"] = rc.hasSignal();                          // Fernsteuerung (SBUS): Signal da, Qualitaet in Prozent
  d["rc_quality"] = (int)(rc.getLinkQuality() + 0.5f);
  { static const char* PM[3] = {"auto", "on", "off"}; d["pump_mode"] = PM[pumpModeView > 2 ? 0 : pumpModeView]; }
  d["pump_speed"] = (int)params.get("pumpSpeed");
  d["light_mode"] = (int)lightModeView;
  d["bat_mah"] = mahTotal;
  d["bat_wh"] = whTotal;
  d["pump_on"] = pumpTargetPct > 0.0f;
  d["link"] = lte.connected() ? "lte" : "wifi";
  if (slow) {
    d["pressure"] = bmpHpa;
    d["sats"] = gps.getSats();
    d["hdop"] = gps.getHdop();
    if (lte.connected()) {
      d["lte_dbm"] = lte.rssiDbm();
      d["lte_operator"] = lte.op();
      d["lte_tech"] = "LTE";
    } else {
      d["wifi_ssid"] = settingsIni.get("wifi.ssid");
      d["wifi_rssi"] = (int)WiFi.RSSI();
      d["wifi_ip"] = WiFi.localIP().toString();
    }
    d["data_lte_mb_reset"] = lteMbReset;
    d["data_lte_mb_total"] = lteMbTotal;
    d["uptime_s"] = (uint32_t)(millis() / 1000);
    d["fw"] = "1.0.0";
    if (navi.hasHome()) { d["home_lat"] = navi.home().lat; d["home_lon"] = navi.home().lon; }
    d["sd"] = sdStore.ready();
  }
  sendJson("telemetry", d, 0);
}

static void handleConsoleLine(String s);                  // weiter unten (Konsole am Boot)

// Welche Konsolenzeilen das Dashboard schicken darf: nur Anzeigen und harmlose Einstellungen. Nichts, was Zugangsdaten setzt
// (wifi/mqtt mit Argumenten) oder das Boot fahren laesst (arm, manual, release: dafuer gibt es die Befehle mit Verfall).
static bool remoteLineAllowed(std::string l) {
  while (!l.empty() && isspace((unsigned char)l.front())) l.erase(0, 1);
  while (!l.empty() && isspace((unsigned char)l.back())) l.pop_back();
  if (l.empty() || l.size() > 100) return false;
  for (char c : l) if ((unsigned char)c < 32) return false;
  size_t sp = l.find(' ');
  std::string w = l.substr(0, sp), rest = (sp == std::string::npos) ? "" : l.substr(sp + 1);
  for (auto& c : w) c = (char)tolower((unsigned char)c);
  static const char* PLAIN[] = {"help", "?", "status", "sensors", "watch", "rc", "quiet", "params", "set", "save", "stop", "estop", "disarm"};
  for (const char* p : PLAIN) if (w == p) return true;
  if (w == "net") return rest.empty() || rest == "auto" || rest == "wifi";
  if (w == "wifi" || w == "mqtt" || w == "lte") return rest.empty();             // nur Anzeige, nie Zugangsdaten setzen
  if (w == "reset") return armedView == 0;
  return false;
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

  lastDashMs = millis(); dashEver = true;                    // jeder gueltige Befehl (auch ping) ist ein Lebenszeichen des Dashboards
  bool vehicleCmd = safeCmd || !strcmp(cmd, "manual") || !strcmp(cmd, "release") || !strcmp(cmd, "arm") || !strcmp(cmd, "soft") || !strcmp(cmd, "setSoftSpeed");   // alles hier geht durch die Sicherheitsschicht (Regeln und Fehlercodes dort)
  if (vehicleCmd) {
    vehicle::Command c;
    c.name = cmd; c.tsMs = ts; c.ttlMs = ttl; c.local = false;
    c.value = (float)(args["kmh"] | 0.0);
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
    if (!strcmp(mode, "lte")) {                                  // LTE kostet Geld: nur auf ausdruecklichen Befehl, nie gespeichert (nach dem Neustart wieder WLAN)
      if (!LteLink::supported()) { sendAck(id, false, "unsupported", "LTE braucht die Firmware mit Arduino-Core 3.x"); return; }
      if (settingsIni.get("lte.apn").empty()) { sendAck(id, false, "invalid_arg", "APN fehlt (im Dashboard unter Verbindung eintragen)"); return; }
      lteSession = true; lteFailCount = 0;
      sendAck(id, true, nullptr, "LTE startet, die Verbindung bricht kurz ab. Das Modem braucht bis zu 2 Minuten.");
      return;
    }
    if (strcmp(mode, "auto") != 0 && strcmp(mode, "wifi") != 0) { sendAck(id, false, "invalid_arg"); return; }
    if (lteSession) { sendAck(id, true, nullptr, "zurueck auf WLAN, die Verbindung bricht kurz ab"); lteSession = false; lte.stop(); }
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

  if (!strcmp(cmd, "console")) {                              // Konsole im Dashboard: Zeile ausfuehren und/oder Ausgabe mitschneiden
    int on = args["on"] | 0;
    std::string line = (const char*)(args["line"] | "");
    if (on < 0) on = 0;
    if (on > 600) on = 600;
    if (on > 0 || !line.empty()) { uint32_t until = millis() + (uint32_t)(on > 0 ? on : 30) * 1000UL; consoleRemoteUntil = until ? until : 1; }
    if (!line.empty()) {
      if (!remoteLineAllowed(line)) { sendAck(id, false, "unsupported", "Dieser Konsolenbefehl geht nur am Boot (USB)"); return; }
      handleConsoleLine(String(line.c_str()));
    }
    sendAck(id, true);
    return;
  }

  // ---- Fahrgebiet, Home, Kurs, Fahren, Licht, Pumpe, Zaehler ----
  if (!strcmp(cmd, "setFence")) {
    if (navi.mode() != nav::Navigator::Mode::IDLE) { sendAck(id, false, "busy", "Waehrend der Fahrt nicht aenderbar"); return; }
    JsonArray pa = args["poly"].as<JsonArray>();
    if (pa.isNull() || (int)pa.size() > nav::Fence::MAX_POLY) { sendAck(id, false, "invalid_arg", "poly fehlt oder zu gross"); return; }
    std::vector<nav::LL> poly; std::vector<nav::Fence::Zone> zones;
    for (JsonVariant v : pa) {
      if (!v["lat"].is<double>() || !v["lon"].is<double>()) { sendAck(id, false, "invalid_arg", "Punkt ohne lat/lon"); return; }
      nav::LL p; p.lat = v["lat"].as<double>(); p.lon = v["lon"].as<double>(); poly.push_back(p);
    }
    JsonArray za = args["zones"].as<JsonArray>();
    if (!za.isNull()) {
      if ((int)za.size() > nav::Fence::MAX_ZONES) { sendAck(id, false, "invalid_arg", "Zu viele Sperrflaechen"); return; }
      for (JsonVariant zv : za) {
        JsonArray zp = zv.as<JsonArray>();
        if (zp.isNull() || (int)zp.size() > nav::Fence::MAX_ZONE_PTS) { sendAck(id, false, "invalid_arg", "Sperrflaeche ungueltig"); return; }
        nav::Fence::Zone z;
        for (JsonVariant v : zp) {
          if (!v["lat"].is<double>() || !v["lon"].is<double>()) { sendAck(id, false, "invalid_arg", "Punkt ohne lat/lon"); return; }
          nav::LL p; p.lat = v["lat"].as<double>(); p.lon = v["lon"].as<double>(); z.pts.push_back(p);
        }
        zones.push_back(z);
      }
    }
    nav::Fence::Err fe;
    NAV_LOCK();
    nav::LL h = navi.home();
    fe = navi.fence().set(poly, zones, navi.hasHome() ? &h : nullptr);
    NAV_UNLOCK();
    if (fe != nav::Fence::Err::OK) { sendAck(id, false, "invalid_arg", nav::Fence::errText(fe)); return; }
    fencePointsView = (int)poly.size();
    VEHICLE_LOCK(); vehicleCore.setFenceValid(true); VEHICLE_UNLOCK();
    bool saved = saveFence();
    sendAck(id, true, nullptr, saved ? nullptr : "nicht auf SD-Karte gespeichert, gilt bis zum Neustart", saved ? 1 : 0);
    sendEvent("info", "fence_set", "Fahrgebiet gesetzt");
    return;
  }

  if (!strcmp(cmd, "getFence")) {
    JsonDocument r;
    r["id"] = id; r["ok"] = true;
    JsonArray pa = r["poly"].to<JsonArray>();
    for (auto& p : navi.fence().poly()) { JsonObject o = pa.add<JsonObject>(); o["lat"] = p.lat; o["lon"] = p.lon; }
    JsonArray za = r["zones"].to<JsonArray>();
    for (auto& z : navi.fence().zones()) {
      JsonArray zp = za.add<JsonArray>();
      for (auto& p : z.pts) { JsonObject o = zp.add<JsonObject>(); o["lat"] = p.lat; o["lon"] = p.lon; }
    }
    sendJson("ack", r, 1);
    return;
  }

  if (!strcmp(cmd, "setHome")) {
    if (!args["lat"].is<double>() || !args["lon"].is<double>()) { sendAck(id, false, "invalid_arg"); return; }
    nav::LL h; h.lat = args["lat"].as<double>(); h.lon = args["lon"].as<double>();
    if (std::fabs(h.lat) > 90 || std::fabs(h.lon) > 180) { sendAck(id, false, "invalid_arg", "Koordinaten ausserhalb"); return; }
    if (navi.mode() != nav::Navigator::Mode::IDLE) { sendAck(id, false, "busy"); return; }
    if (navi.fence().isSet() && !navi.fence().inside(h)) { sendAck(id, false, "invalid_arg", "Home liegt nicht im Fahrgebiet"); return; }
    NAV_LOCK(); navi.setHome(h); NAV_UNLOCK();
    VEHICLE_LOCK(); vehicleCore.setHomeSet(true); VEHICLE_UNLOCK();
    saveHomeIni();
    sendAck(id, true);
    return;
  }

  if (!strcmp(cmd, "setMission")) {
    static std::vector<nav::Waypoint> stage;
    static std::string stageId, stageName;
    static int stageParts = 1, stageNext = 1;
    std::string mid = (const char*)(args["id"] | "");
    if (!validId(mid)) { sendAck(id, false, "invalid_arg", "Kurs-Kennung ungueltig (a-z, 0-9, - und _, bis 32 Zeichen)"); return; }
    int part = args["part"] | 1, parts = args["parts"] | 1;
    if (part < 1 || parts < 1 || part > parts) { sendAck(id, false, "invalid_arg", "part/parts ungueltig"); return; }
    if (part == 1) { stage.clear(); stageId = mid; stageName = (const char*)(args["name"] | ""); stageParts = parts; stageNext = 1; }
    else if (mid != stageId || part != stageNext || parts != stageParts) { sendAck(id, false, "invalid_arg", "Teile in falscher Reihenfolge"); return; }
    JsonArray wa = args["wps"].as<JsonArray>();
    if (wa.isNull()) { sendAck(id, false, "invalid_arg", "wps fehlt"); return; }
    for (JsonVariant v : wa) {
      nav::Waypoint w;
      w.home = v["home"] | false;
      if (!w.home) {
        if (!v["lat"].is<double>() || !v["lon"].is<double>()) { sendAck(id, false, "invalid_arg", "Wegpunkt ohne lat/lon"); return; }
        w.p.lat = v["lat"].as<double>(); w.p.lon = v["lon"].as<double>();
        if (std::fabs(w.p.lat) > 90 || std::fabs(w.p.lon) > 180) { sendAck(id, false, "invalid_arg", "Koordinaten ausserhalb"); return; }
      }
      w.speed = v["speed"] | -1.0f; w.radius = v["radius"] | -1.0f; w.hold = v["hold"] | -1.0f; w.light = v["light"] | -1;
      if (w.hold > 3600) w.hold = 3600;
      if (w.light > 5) w.light = -1;
      if (stage.size() >= nav::Navigator::MAX_WPS) { sendAck(id, false, "invalid_arg", "Hoechstens 500 Wegpunkte"); return; }
      stage.push_back(w);
    }
    stageNext++;
    if (part < parts) { sendAck(id, true, nullptr, "Teil angenommen"); return; }
    // letzter Teil: pruefen und uebernehmen
    if (stage.empty()) { sendAck(id, false, "invalid_arg", "Kein Wegpunkt"); return; }
    if (navi.mode() != nav::Navigator::Mode::IDLE) { sendAck(id, false, "busy", "Waehrend der Fahrt nicht aenderbar"); return; }
    if (navi.fence().isSet()) {
      for (size_t i = 0; i < stage.size(); i++)
        if (!stage[i].home && !navi.fence().inside(stage[i].p)) { char m[48]; snprintf(m, sizeof m, "Wegpunkt %u liegt ausserhalb des Fahrgebiets", (unsigned)i + 1); sendAck(id, false, "outside_fence", m); return; }
    }
    NAV_LOCK();
    navi.clearMission();
    for (auto& w : stage) navi.addWaypoint(w);
    navi.setActive(0);
    NAV_UNLOCK();
    missionId = stageId; missionName = stageName; wpCountView = (int)stage.size();
    stage.clear(); stage.shrink_to_fit();
    VEHICLE_LOCK(); vehicleCore.setMissionLoaded(true); VEHICLE_UNLOCK();
    bool saved = saveMissionFile();
    saveActiveIndex();
    sendAck(id, true, nullptr, saved ? nullptr : "nicht auf SD-Karte gespeichert, gilt bis zum Neustart", saved ? 1 : 0);
    return;
  }

  if (!strcmp(cmd, "getMission")) {
    JsonDocument r;
    r["id"] = id; r["ok"] = true;
    r["mission_id"] = missionId; r["name"] = missionName; r["count"] = (int)navi.count(); r["active"] = navi.active();
    sendJson("ack", r, 1);
    return;
  }

  if (!strcmp(cmd, "setActive") || !strcmp(cmd, "skip")) {
    int idx;
    NAV_LOCK();
    if (!strcmp(cmd, "skip")) idx = navi.count() ? (int)((navi.active() + 1) % navi.count()) : -1;
    else idx = args["index"] | -1;
    bool ok = navi.setActive(idx);
    NAV_UNLOCK();
    if (!ok) { sendAck(id, false, navi.count() ? "invalid_arg" : "no_run", navi.count() ? "Index ausserhalb" : "Kein Kurs geladen"); return; }
    saveActiveIndex();
    sendAck(id, true);
    return;
  }

  if (!strcmp(cmd, "start") || !strcmp(cmd, "rth")) {
    bool rth = (cmd[0] == 'r');
    vehicle::Command c; c.name = cmd; c.tsMs = ts; c.ttlMs = ttl; c.local = false;
    vehicle::Inputs vin2; vin2.nowMs = millis(); vin2.utcMs = utcMsNow();
    VEHICLE_LOCK(); vehicle::CmdResult res = vehicleCore.command(c, vin2); VEHICLE_UNLOCK();
    if (!res.ok) { sendAck(id, false, vehicle::errName(res.err)); return; }
    // Die Sicherheitsschicht hat zugestimmt (scharf, Fahrgebiet, Kurs/Home). Jetzt die Navigation starten: Position muss im Gebiet liegen.
    bool posOk = gps.hasFix() && gps.getSats() >= 4 && gps.getHdop() <= 5.0f;
    nav::LL pos; pos.lat = gps.getLat(); pos.lon = gps.getLon();
    nav::StartErr se;
    NAV_LOCK();
    se = !posOk ? nav::StartErr::NO_POS : (rth ? navi.startRth(pos) : navi.startMission(pos, navParams()));
    NAV_UNLOCK();
    if (se != nav::StartErr::OK) {
      vehicle::Command st; st.name = "stop"; st.local = true;
      VEHICLE_LOCK(); vehicleCore.command(st, vin2); VEHICLE_UNLOCK();
      const char* er = "no_run"; const char* mg = "";
      switch (se) {
        case nav::StartErr::NO_MISSION: mg = "Kein Kurs geladen"; break;
        case nav::StartErr::NO_FENCE: er = "no_fence"; break;
        case nav::StartErr::NO_POS: mg = "Kein GPS-Fix (mindestens 4 Satelliten, HDOP 5 oder besser)"; break;
        case nav::StartErr::OUTSIDE_FENCE: er = "outside_fence"; mg = "Das Boot liegt nicht im Fahrgebiet"; break;
        case nav::StartErr::NO_HOME: mg = "Kein Home-Punkt gesetzt"; break;
        case nav::StartErr::NO_ROUTE: er = "no_route"; mg = "Kein Weg im Fahrgebiet nach Home"; break;
        default: break;
      }
      sendAck(id, false, er, mg);
      return;
    }
    sendAck(id, true);
    return;
  }

  if (!strcmp(cmd, "setLight")) {
    int m = args["mode"] | -1;
    if (!applyLight(m)) { sendAck(id, false, "invalid_arg", "Lichtmodus 0 bis 5"); return; }
    lightSaved = false;                                           // von Hand gesetzt: der Kurs stellt es nicht mehr zurueck
    sendAck(id, true);
    return;
  }

  if (!strcmp(cmd, "setPumpMode")) {
    const char* m = args["mode"] | "";
    if (!strcmp(m, "auto")) pumpModeView = 0; else if (!strcmp(m, "on")) pumpModeView = 1; else if (!strcmp(m, "off")) pumpModeView = 2;
    else { sendAck(id, false, "invalid_arg", "auto, on oder off"); return; }
    sendAck(id, true);
    return;
  }

  if (!strcmp(cmd, "setPumpSpeed")) {
    double pc = args["percent"] | -1.0;
    if (!params.set("pumpSpeed", pc)) { sendAck(id, false, "invalid_arg", "Pumpen-Regler 0 bis 100 (0 = aus, darueber 70 bis 100 % Leistung)"); return; }
    bool saved = saveSettings();
    sendAck(id, true, nullptr, saved ? nullptr : "nicht auf SD-Karte gespeichert", saved ? 1 : 0);
    return;
  }

  if (!strcmp(cmd, "setLte")) {                               // APN und PIN der SIM-Karte (die PIN wird nie angezeigt oder zurueckgesendet)
    std::string apn = (const char*)(args["apn"] | ""), pin = (const char*)(args["pin"] | "");
    bool apnOk = !apn.empty() && apn.size() <= 64;
    for (char c : apn) if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_' || c == ':')) apnOk = false;
    bool pinOk = pin.empty() || (pin.size() >= 4 && pin.size() <= 8);
    for (char c : pin) if (!isdigit((unsigned char)c)) pinOk = false;
    if (!apnOk || !pinOk) { sendAck(id, false, "invalid_arg", "APN: Buchstaben, Ziffern . - _ :, PIN: 4 bis 8 Ziffern oder leer"); return; }
    if (lteSession) { sendAck(id, false, "busy", "Erst LTE beenden"); return; }
    settingsIni.set("lte.apn", apn);
    settingsIni.set("lte.pin", pin);
    bool saved = saveSettings();
    sendAck(id, true, nullptr, saved ? nullptr : "nicht auf SD-Karte gespeichert", saved ? 1 : 0);
    return;
  }

  if (!strcmp(cmd, "resetLteData")) {
    lteMbReset = 0;
    saveCounters();
    sendEvent("info", "counter_reset", "LTE-Datenzaehler zurueckgesetzt", "which", false, "lte");
    sendAck(id, true);
    return;
  }

  if (!strcmp(cmd, "resetConsumption")) {
    mahTotal = 0; whTotal = 0;
    saveCounters();
    sendEvent("info", "counter_reset", "Verbrauchszaehler zurueckgesetzt", "which", false, "consumption");
    sendAck(id, true);
    return;
  }

  if (!strcmp(cmd, "listMissions")) {
    std::vector<std::string> names;
    JsonDocument r;
    r["id"] = id; r["ok"] = true;
    JsonArray ma = r["missions"].to<JsonArray>();
    if (sdStore.listDir("/kurse", names, 60)) {
      for (auto& n : names) { size_t d = n.rfind(".txt"); if (d != std::string::npos) ma.add(n.substr(0, d)); }
    }
    r["current"] = missionId;
    sendJson("ack", r, 1);
    return;
  }

  if (!strcmp(cmd, "loadMission")) {
    std::string mid = (const char*)(args["id"] | "");
    if (navi.mode() != nav::Navigator::Mode::IDLE) { sendAck(id, false, "busy"); return; }
    if (!loadMissionFile(mid)) { sendAck(id, false, "invalid_arg", "Kurs nicht gefunden"); return; }
    saveActiveIndex();
    sendAck(id, true);
    return;
  }

  if (!strcmp(cmd, "deleteMission")) {
    std::string mid = (const char*)(args["id"] | "");
    if (!validId(mid) || !sdStore.removeFile(missionPath(mid).c_str())) { sendAck(id, false, "invalid_arg", "Kurs nicht gefunden"); return; }
    sendAck(id, true);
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
  bool wantUp = configured && (wifiWasUp || lte.connected()) && timeValid();
  if (!wantUp) {
    mqttUpView = false;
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
  mqttUpView = up;
  if (up && !mqttWasUp) {
    Serial.print("# MQTT verbunden\r\n");
    sendEvent("info", "net_switch", lte.connected() ? "Verbindung: LTE" : "Verbindung: WLAN", "link", false, lte.connected() ? "lte" : "wifi");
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
  {   // mitgeschnittene Konsolenzeilen ans Dashboard (hoechstens 12 je Durchgang, damit die Schleife nicht stockt)
    char ln[160];
    for (int i = 0; i < 12 && Console.pop(ln, sizeof ln); i++) {
      JsonDocument d;
      d["l"] = ln;
      sendJson("console", d, 0);
    }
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

// LTE-Einstellungen an der Konsole: "lte" zeigt den Stand, "lte apn <apn>", "lte pin <pin>", "lte pin clear", "lte on", "lte off".
// "lte on" startet LTE (die USB-Konsole ist dann aus!). Die PIN wird nie angezeigt.
static void handleLteLine(const char* p) {
  p += 3;
  while (*p == ' ') p++;
  if (*p == 0) {
    Serial.printf("# LTE: %s, Sitzung %s, Zustand %s%s%s\r\n", LteLink::supported() ? "unterstuetzt (Core 3.x)" : "nicht unterstuetzt (Core 2.x)", lteSession ? "an" : "aus", lte.stateText(),
                  lte.error()[0] ? ", Fehler: " : "", lte.error());
    Serial.printf("# LTE: APN %s, PIN %s, Betreiber %s, Signal %d dBm, IP %s\r\n", settingsIni.get("lte.apn", "(nicht gesetzt)").c_str(), settingsIni.get("lte.pin").empty() ? "nicht gesetzt" : "gesetzt",
                  lte.op().empty() ? "-" : lte.op().c_str(), lte.rssiDbm(), lte.ip().empty() ? "-" : lte.ip().c_str());
    Serial.printf("# LTE: Daten seit Reset %.1f MB, gesamt %.1f MB (Schaetzung)\r\n", lteMbReset, lteMbTotal);
    return;
  }
  if (strncmp(p, "apn ", 4) == 0) {
    std::string apn = p + 4;
    bool ok = !apn.empty() && apn.size() <= 64;
    for (char c : apn) if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_' || c == ':')) ok = false;
    if (!ok) { Serial.print("# lte apn ABGELEHNT: Buchstaben, Ziffern . - _ :\r\n"); return; }
    settingsIni.set("lte.apn", apn);
    Serial.printf("# LTE-APN %s: %s\r\n", apn.c_str(), saveSettings() ? "auf SD-Karte gespeichert" : "FEHLER beim Speichern");
    return;
  }
  if (strcmp(p, "pin clear") == 0) { settingsIni.set("lte.pin", ""); Serial.printf("# LTE-PIN geloescht: %s\r\n", saveSettings() ? "gespeichert" : "FEHLER"); return; }
  if (strncmp(p, "pin ", 4) == 0) {
    std::string pin = p + 4;
    bool ok = pin.size() >= 4 && pin.size() <= 8;
    for (char c : pin) if (!isdigit((unsigned char)c)) ok = false;
    if (!ok) { Serial.print("# lte pin ABGELEHNT: 4 bis 8 Ziffern\r\n"); return; }
    settingsIni.set("lte.pin", pin);
    Serial.printf("# LTE-PIN gesetzt: %s\r\n", saveSettings() ? "auf SD-Karte gespeichert" : "FEHLER beim Speichern");
    return;
  }
  if (strcmp(p, "on") == 0) { lteSession = true; lteFailCount = 0; Serial.print("# LTE: wird gestartet (USB-Konsole danach aus)\r\n"); return; }
  if (strcmp(p, "off") == 0) { lteSession = false; lte.stop(); Serial.print("# LTE: beendet, zurueck auf WLAN\r\n"); return; }
  Serial.print("# lte: apn <apn> | pin <pin> | pin clear | on | off\r\n");
}

static void handleConsoleLine(String s) {
  s.trim();
  if (strncasecmp(s.c_str(), "lte", 3) == 0 && (s.c_str()[3] == 0 || s.c_str()[3] == ' ')) { handleLteLine(s.c_str()); return; }
  if (strncasecmp(s.c_str(), "mqtt", 4) == 0 && (s.c_str()[4] == 0 || s.c_str()[4] == ' ')) { handleMqttLine(s.c_str()); return; }
  if (strncasecmp(s.c_str(), "wifi", 4) == 0 && (s.c_str()[4] == 0 || s.c_str()[4] == ' ')) { handleWifiLine(s.c_str()); return; }   // vor dem Kleinschreiben: Passwort ist gross/klein-empfindlich
  s.toLowerCase();
  if (s.length() == 0) return;
  if (s == "help" || s == "?") {
    Serial.println("# Fahren: reset (Neustart) | status | stop | estop | release | disarm | manual | arm");
    Serial.println("# Daten (sonst ist die Ausgabe still): sensors | watch <s> | rc <s> | quiet");
    Serial.println("# Einstellungen: params | set <name> <wert> | save | wifi | wifi <name> <passwort> | wifi clear");
    Serial.println("# Server und Netz: mqtt | mqtt <host> <port> <benutzer> <passwort> | boat <kennung> | net (Status) | net auto|wifi");
    Serial.println("# LTE: lte | lte apn <apn> | lte pin <pin> | lte on | lte off");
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
    {   // Verbrauch (mAh, Wh) aus dem INA226 aufsummieren; alle 5 Minuten auf die SD-Karte sichern
      static uint32_t tCnt = 0, tSave = 0; static float lastSavedMah = 0;
      if (tCnt == 0) { tCnt = millis(); tSave = millis(); }
      if (millis() - tCnt >= 1000) {
        float dt = (millis() - tCnt) / 1000.0f; tCnt = millis();
        WIRE1_LOCK(); float v = batteryV(), a = currentMA(); WIRE1_UNLOCK();
        if (a > 0 && v > 0) { mahTotal += a * dt / 3600.0f; whTotal += v * (a / 1000.0f) * dt / 3600.0f; }
        if (lte.connected()) {                         // LTE-Daten: MQTT-Nutzdaten mit 25 % Zuschlag fuer TLS und Protokoll (Schaetzung, verbindlich ist die Anzeige des SIM-Anbieters)
          static uint32_t lastB = 0;
          uint32_t tb = mqtt.txBytes() + mqtt.rxBytes();
          if (tb >= lastB) { float mb = (tb - lastB) * 1.25f / 1.0e6f; lteMbTotal += mb; lteMbReset += mb; }
          lastB = tb;
        }
      }
      if (millis() - tSave >= 300000) { tSave = millis(); if (fabsf(mahTotal - lastSavedMah) > 0.5f) { lastSavedMah = mahTotal; saveCounters(); } }
    }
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
        bool secret = consoleBuf.length() > 5 && (strncasecmp(consoleBuf.c_str(), "wifi ", 5) == 0 || strncasecmp(consoleBuf.c_str(), "mqtt ", 5) == 0 || strncasecmp(consoleBuf.c_str(), "lte pin", 7) == 0);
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
 
