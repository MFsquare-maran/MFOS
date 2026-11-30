// ===================================================================
//  Hardware-Test: Ruder-Servo, Motor (ESC), Spannung/Strom, Temperaturen, LEDs, Pumpe, GPS
//  Umgebung: MFOS_hwtest   (python firmware/TESTS/hw_test/hw_test.py fuehrt durch)
//
//  SCHRAUBE AB. Diese Firmware ist nur zum Pruefen gedacht. Der PC-Test fuehrt durch alles.
//
//  Sicherer Zustand nach dem Einschalten: PCA9685-Ausgaenge gesperrt (Licht, Pumpe aus), ESC und Servo ohne Signal.
//  Befehle (eine Zeile, Enter):
//    attach                 PWM fuer ESC und Servo einrichten (Motor Ruhewert, Ruder Mitte)
//    servo <0..100>         Ruder in Prozent (0 = links, 50 = Mitte, 100 = rechts)
//    unlock motor           Motor freigeben (nach "attach"); hoechstens MOTOR_MAX_RUN_MS am Stueck
//    motor <0..100>         Gas, begrenzt auf MOTOR_TEST_MAX_PCT, Totmann MOTOR_DEADMAN_MS
//    stop                   Motor Ruhewert, Ruder Mitte, Motor gesperrt, Pumpe und Lichter aus
//    pca on | pca off       PCA9685-Ausgaenge (Licht, Pumpe) freigeben / sperren
//    light <0..5>           Lichtmodus der Hauptfirmware (0 aus, 1 alle an, 2 Position, 3 Position + Doppelblitz, 4 Doppelblitz, 5 Blinken)
//    led <red|green|w1|w2> <0..100>   einzelne LED in Prozent (PWM)
//    pump <0..100>          Pumpe in Prozent (PWM); Totmann PUMP_DEADMAN_MS, hoechstens PUMP_MAX_RUN_MS am Stueck
//    gps rate <1..10>       Messrate des M8N (UBX-CFG-RATE), nicht gespeichert
//    gps baud <9600..115200>  UART des M8N (UBX-CFG-PRT), nicht gespeichert; die Firmware schaltet mit
//    gps nmea min | full   nur GGA + RMC senden (wenig Last, reicht fuer TinyGPS) / alle Saetze (GLL, GSA, GSV, VTG wieder an)
//    gps model sea | portable   Fahrzeugmodell des Empfaengers (UBX-CFG-NAV5): See (weniger Rauschen im Stand) / Standard
//    gps reset              9600 Baud, 1 Hz, alle Saetze, Modell Standard (Auslieferungszustand)
//    status
//  Ausgabe: HW (Servo/Motor, 10 Hz), SN (Sensoren, 2 Hz), ST (Licht/Pumpe, 2 Hz), GP (GPS, 1 Hz); Zeilen mit # sind Meldungen.
// ===================================================================
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_BMP280.h>
#include <TinyGPSPlus.h>

#include "pins.h"
#include "Actuators.h"
#include "PCA9685Driver.h"
#include "Pump.h"
#include "Lights.h"
#include "ADS1115.h"
#include "INA226.h"

// ---- Grenzen (im Boot durchgesetzt, nicht im PC-Skript) ----
static const float    MOTOR_TEST_MAX_PCT = 15.0f;    // hoechstes Gas im Test [%]
static const uint32_t MOTOR_DEADMAN_MS   = 600;
static const uint32_t MOTOR_MAX_RUN_MS   = 10000;
static const uint32_t PUMP_DEADMAN_MS    = 1000;
static const uint32_t PUMP_MAX_RUN_MS    = 30000;    // Pumpe hoechstens 30 s am Stueck (Schnittstelle 9)
static const uint32_t COMMS_TIMEOUT_MS   = 3000;     // PC schweigt: Motor und Pumpe aus

#define PCA_ADDR 0x40
Actuators       actuators(ESC_PIN, SERVO_PIN);
INA226          INA(0x45, &Wire1);
PCA9685Driver   pca(Wire1, PCA_ADDR, PCA_OE_PIN, 1000);
Pump            pump(pca);
Lights          lights(pca);
ADS1115         ads(Wire1, 0x48);
Adafruit_BMP280 bmp(&Wire1);
TinyGPSPlus     gpsParser;

static bool inaOk = false, bmpOk = false, adsOk = false;

static bool     attached = false, motorUnlocked = false;
static float    servoPct = 50.0f, motorPct = 0.0f;
static uint32_t motorCmdMs = 0, motorRunSince = 0;
static uint32_t lastRxMs = 0;

static bool     pcaOn = false, lightsDirect = false;
static uint8_t  lightMode = 0;
static float    pumpPct = 0.0f, ledPct = 0.0f;
static uint32_t pumpCmdMs = 0, pumpRunSince = 0;
static bool     pumpLocked = false;

static uint32_t gpsBaud = 9600;
static float    gpsRateHz = 1.0f;

static uint32_t pulseUs(float pct) { return 1000 + (uint32_t)(pct / 100.0f * 1000.0f); }

static void motorStop(const char* why) {
  if (motorPct != 0.0f || motorRunSince != 0) Serial.printf("# Motor aus (%s)\n", why);
  motorPct = 0.0f;
  motorRunSince = 0;
  if (attached) actuators.setThrottle(0.0f);
}

static void pumpStop(const char* why) {
  if (pumpPct != 0.0f || pumpRunSince != 0) Serial.printf("# Pumpe aus (%s)\n", why);
  pumpPct = 0.0f;
  pumpRunSince = 0;
  if (pcaOn) pump.off();
}

static void safePins() {
  pinMode(PCA_OE_PIN, OUTPUT);  digitalWrite(PCA_OE_PIN, HIGH);   // PCA9685 gesperrt
  pinMode(ESC_PIN, OUTPUT);     digitalWrite(ESC_PIN, LOW);       // kein Signal
  pinMode(SERVO_PIN, OUTPUT);   digitalWrite(SERVO_PIN, LOW);
}

// ---- UBX fuer den M8N ----
static void ubxSend(uint8_t cls, uint8_t id, const uint8_t* payload, uint16_t len) {
  uint8_t head[6] = {0xB5, 0x62, cls, id, (uint8_t)(len & 0xFF), (uint8_t)(len >> 8)};
  uint8_t ckA = 0, ckB = 0;
  for (int i = 2; i < 6; i++) { ckA += head[i]; ckB += ckA; }
  for (uint16_t i = 0; i < len; i++) { ckA += payload[i]; ckB += ckA; }
  Serial2.write(head, 6);
  Serial2.write(payload, len);
  Serial2.write(ckA);
  Serial2.write(ckB);
  Serial2.flush();
}

static void gpsSetRate(float hz) {
  if (hz < 1.0f) hz = 1.0f;
  if (hz > 10.0f) hz = 10.0f;
  uint16_t ms = (uint16_t)(1000.0f / hz + 0.5f);
  uint8_t p[6] = {(uint8_t)(ms & 0xFF), (uint8_t)(ms >> 8), 1, 0, 1, 0};   // measRate, navRate = 1, timeRef = GPS
  ubxSend(0x06, 0x08, p, 6);
  gpsRateHz = hz;
}

static void gpsSetBaud(uint32_t baud) {
  uint8_t p[20] = {0};
  p[0] = 1;                                      // UART1
  p[4] = 0xD0; p[5] = 0x08;                      // 8N1
  p[8] = (uint8_t)(baud & 0xFF); p[9] = (uint8_t)((baud >> 8) & 0xFF); p[10] = (uint8_t)((baud >> 16) & 0xFF); p[11] = (uint8_t)(baud >> 24);
  p[12] = 0x03;                                  // UBX + NMEA rein
  p[14] = 0x03;                                  // UBX + NMEA raus
  ubxSend(0x06, 0x00, p, 20);
  delay(120);
  Serial2.end();
  Serial2.begin(baud, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
  gpsBaud = baud;
}

// NMEA-Saetze ein- oder ausschalten (UBX-CFG-MSG, nur UART1). ids: GGA 0, GLL 1, GSA 2, GSV 3, RMC 4, VTG 5
static void gpsNmea(uint8_t id, bool on) {
  uint8_t p[8] = {0xF0, id, 0, on ? (uint8_t)1 : (uint8_t)0, 0, 0, 0, 0};   // Raten je Port: DDC, UART1, UART2, USB, SPI, reserviert
  ubxSend(0x06, 0x01, p, 8);
}

static void gpsNmeaMin(bool minimal) {
  gpsNmea(0, true);                 // GGA (Position, Satelliten, HDOP)
  gpsNmea(4, true);                 // RMC (Tempo, Kurs, Datum)
  gpsNmea(1, !minimal);             // GLL
  gpsNmea(2, !minimal);             // GSA
  gpsNmea(3, !minimal);             // GSV
  gpsNmea(5, !minimal);             // VTG
}

// Fahrzeugmodell (UBX-CFG-NAV5, nur das Modell ueber die Maske): 0 = Standard, 5 = See
static void gpsModel(uint8_t model) {
  uint8_t p[36] = {0};
  p[0] = 0x01;                      // Maske: dynModel
  p[2] = model;
  ubxSend(0x06, 0x24, p, 36);
}

static void printStatus() {
  Serial.printf("# Zustand: attached=%d motor_frei=%d servo=%.1f%% motor=%.1f%% pca=%d licht=%u direkt=%d pumpe=%.0f%% gps=%lu Baud %.0f Hz\n",
                attached, motorUnlocked, servoPct, motorPct, pcaOn, lightMode, lightsDirect, pumpPct, (unsigned long)gpsBaud, gpsRateHz);
}

static float clampPct(float v, float hi) {
  if (v < 0.0f) return 0.0f;
  if (v > hi) return hi;
  return v;
}

static void handleLine(String s) {
  s.trim();
  if (s.length() == 0) return;
  lastRxMs = millis();
  s.toLowerCase();

  if (s == "help" || s == "?") {
    Serial.println("# Befehle: attach | servo <pct> | unlock motor | motor <pct> | stop | pca on|off | light <0..5> | led <red|green|w1|w2> <pct> | pump <pct> | gps rate|baud <n> | gps reset | status");
  } else if (s == "status") {
    printStatus();
  } else if (s == "attach") {
    if (!attached) { actuators.begin(); attached = true; servoPct = 50.0f; motorPct = 0.0f; }
    Serial.println("# OK attach: PWM laeuft, Motor Ruhewert, Ruder Mitte");
  } else if (s == "stop") {
    motorStop("stop");
    motorUnlocked = false;
    if (attached) { actuators.setRudder(50.0f); servoPct = 50.0f; }
    pumpStop("stop");
    pumpLocked = false;
    if (pcaOn) { lights.allOff(); lights.set_mode(0); lightMode = 0; lightsDirect = false; }
    ledPct = 0.0f;
    Serial.println("# OK stop: Motor Ruhewert, Ruder Mitte, Motor gesperrt, Pumpe und Lichter aus");
  } else if (s.startsWith("servo ")) {
    if (!attached) { Serial.println("# FEHLER: erst 'attach'"); return; }
    servoPct = clampPct(s.substring(6).toFloat(), 100.0f);
    actuators.setRudder(servoPct);
    Serial.printf("# OK servo %.1f %% = %lu us\n", servoPct, (unsigned long)pulseUs(servoPct));
  } else if (s == "unlock motor") {
    if (!attached) { Serial.println("# FEHLER: erst 'attach'"); return; }
    motorUnlocked = true;
    Serial.println("# OK: Motor freigegeben (Schraube ab!). Totmann: 'motor <pct>' alle 600 ms erneuern");
  } else if (s.startsWith("motor ")) {
    if (!attached) { Serial.println("# FEHLER: erst 'attach'"); return; }
    if (!motorUnlocked) { Serial.println("# FEHLER: Motor gesperrt ('unlock motor')"); return; }
    float v = clampPct(s.substring(6).toFloat(), MOTOR_TEST_MAX_PCT);
    if (v > 0.0f && motorRunSince == 0) motorRunSince = millis();
    if (v == 0.0f) motorRunSince = 0;
    motorPct = v;
    motorCmdMs = millis();
    actuators.setThrottle(motorPct);
  } else if (s == "pca on") {
    if (!pcaOn) {
      pcaOn = pca.begin();                 // Chip pruefen, alle Kanaele aus, danach OE LOW
      if (pcaOn) { lights.allOff(); lights.set_mode(0); pump.off(); }
    }
    Serial.printf("# %s pca on: PCA9685 %s\n", pcaOn ? "OK" : "FEHLER", pcaOn ? "freigegeben, alles aus" : "antwortet nicht");
  } else if (s == "pca off") {
    pumpStop("pca off");
    if (pcaOn) { lights.allOff(); }
    pca.enableOutputs(false);
    pcaOn = false;
    ledPct = 0.0f;
    Serial.println("# OK pca off: Ausgaenge gesperrt");
  } else if (s.startsWith("light ")) {
    if (!pcaOn) { Serial.println("# FEHLER: erst 'pca on'"); return; }
    int m = s.substring(6).toInt();
    if (m < 0 || m > 5) { Serial.println("# FEHLER: Modus 0..5"); return; }
    lightsDirect = false;
    lightMode = (uint8_t)m;
    lights.set_mode(lightMode);
    ledPct = 0.0f;
    Serial.printf("# OK light %d\n", m);
  } else if (s.startsWith("led ")) {
    if (!pcaOn) { Serial.println("# FEHLER: erst 'pca on'"); return; }
    String rest = s.substring(4);
    int sp = rest.indexOf(' ');
    if (sp < 0) { Serial.println("# FEHLER: led <red|green|w1|w2> <pct>"); return; }
    String name = rest.substring(0, sp);
    float v = clampPct(rest.substring(sp + 1).toFloat(), 100.0f);
    lightsDirect = true;                   // die Muster der Hauptfirmware ruhen, bis 'light' kommt
    lights.allOff();
    if (name == "red") lights.on_red(v);
    else if (name == "green") lights.on_green(v);
    else if (name == "w1") lights.on_white1(v);
    else if (name == "w2") lights.on_white2(v);
    else { Serial.println("# FEHLER: Name red, green, w1 oder w2"); return; }
    ledPct = v;
    Serial.printf("# OK led %s %.0f %%\n", name.c_str(), v);
  } else if (s.startsWith("pump ")) {
    if (!pcaOn) { Serial.println("# FEHLER: erst 'pca on'"); return; }
    float v = clampPct(s.substring(5).toFloat(), 100.0f);
    if (v == 0.0f) { pumpStop("0 %"); pumpLocked = false; return; }
    if (pumpLocked) { Serial.println("# FEHLER: Pumpe nach der Zeitgrenze gesperrt: erst 'pump 0'"); return; }
    if (pumpRunSince == 0) pumpRunSince = millis();
    pumpPct = v;
    pumpCmdMs = millis();
    pump.setSpeed(pumpPct);
  } else if (s.startsWith("gps rate ")) {
    gpsSetRate(s.substring(9).toFloat());
    Serial.printf("# OK gps rate %.0f Hz (nicht gespeichert)\n", gpsRateHz);
  } else if (s.startsWith("gps baud ")) {
    uint32_t b = (uint32_t)s.substring(9).toInt();
    if (b != 9600 && b != 19200 && b != 38400 && b != 57600 && b != 115200) { Serial.println("# FEHLER: Baud 9600, 19200, 38400, 57600 oder 115200"); return; }
    gpsSetBaud(b);
    Serial.printf("# OK gps baud %lu (nicht gespeichert)\n", (unsigned long)gpsBaud);
  } else if (s == "gps nmea min" || s == "gps nmea full") {
    gpsNmeaMin(s == "gps nmea min");
    Serial.printf("# OK gps nmea %s (nicht gespeichert)\n", s == "gps nmea min" ? "min (GGA, RMC)" : "full");
  } else if (s == "gps model sea" || s == "gps model portable") {
    gpsModel(s == "gps model sea" ? 5 : 0);
    Serial.printf("# OK gps model %s (nicht gespeichert)\n", s == "gps model sea" ? "sea" : "portable");
  } else if (s == "gps reset") {
    gpsNmeaMin(false);
    gpsModel(0);
    gpsSetRate(1.0f);
    gpsSetBaud(9600);
    Serial.println("# OK gps reset: 9600 Baud, 1 Hz");
  } else {
    Serial.println("# unbekannter Befehl (help)");
  }
}

void setup() {
  safePins();                               // als Allererstes
  Serial.begin(115200);
  delay(300);
  Serial.println("\n# MFOS Hardware-Test (Servo, Motor, Sensoren, LEDs, Pumpe, GPS). SCHRAUBE AB.");
  Serial.printf("# Grenzen: Gas hoechstens %.0f %%, Totmann %lu ms, Motor hoechstens %lu ms, Pumpe hoechstens %lu ms am Stueck\n", MOTOR_TEST_MAX_PCT,
                (unsigned long)MOTOR_DEADMAN_MS, (unsigned long)MOTOR_MAX_RUN_MS, (unsigned long)PUMP_MAX_RUN_MS);

  Wire1.begin(BUS2_SDA, BUS2_SCL);
  inaOk = INA.begin();
  if (inaOk) INA.setMaxCurrentShunt(10.0, 0.003);
  bmpOk = bmp.begin(0x76);
  adsOk = ads.begin();
  Serial.printf("# Sensoren: INA226 %s, BMP280 %s, ADS1115 %s\n", inaOk ? "OK" : "FEHLT", bmpOk ? "OK" : "FEHLT", adsOk ? "OK" : "FEHLT");

  Serial2.begin(gpsBaud, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
  Serial.println("# GPS: UART2 mit 9600 Baud geoeffnet");
  Serial.println("# Bereit. 'help' fuer die Befehle. ESC, Servo, Licht, Pumpe haben KEIN Signal, bis sie freigegeben werden.");
  lastRxMs = millis();
}

void loop() {
  // GPS-Bytes dauernd abholen (bei hoeheren Raten sonst Pufferueberlauf)
  while (Serial2.available() > 0) gpsParser.encode((char)Serial2.read());

  // Befehle lesen
  static String buf;
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') { handleLine(buf); buf = ""; }
    else if (buf.length() < 80) buf += c;
  }

  uint32_t now = millis();

  // Lichtmuster der Hauptfirmware: alle 10 ms
  static uint32_t tLight = 0;
  if (pcaOn && !lightsDirect && now - tLight >= 10) { tLight = now; lights.update(10); }

  // Sicherheit: Totmann, Zeit am Stueck, Funkstille vom PC
  bool deadmanOk = true;
  if (motorPct > 0.0f) {
    if (now - motorCmdMs > MOTOR_DEADMAN_MS) { motorStop("Totmann abgelaufen"); deadmanOk = false; }
    else if (motorRunSince != 0 && now - motorRunSince > MOTOR_MAX_RUN_MS) { motorStop("Zeit am Stueck abgelaufen, Motor wieder gesperrt"); motorUnlocked = false; deadmanOk = false; }
    else if (now - lastRxMs > COMMS_TIMEOUT_MS) { motorStop("PC schweigt"); deadmanOk = false; }
  }
  if (pumpPct > 0.0f) {
    if (now - pumpCmdMs > PUMP_DEADMAN_MS) pumpStop("Totmann abgelaufen");
    else if (pumpRunSince != 0 && now - pumpRunSince > PUMP_MAX_RUN_MS) { pumpStop("30 s am Stueck, Pumpe gesperrt bis 'pump 0'"); pumpLocked = true; }
    else if (now - lastRxMs > COMMS_TIMEOUT_MS) pumpStop("PC schweigt");
  }

  // HW: alle 100 ms
  static uint32_t tHw = 0;
  if (now - tHw >= 100) {
    tHw = now;
    float vbus = inaOk ? INA.getBusVoltage() : 0.0f;
    float mA = inaOk ? INA.getCurrent() * 1000.0f : 0.0f;
    Serial.printf("HW,%lu,%d,%.1f,%lu,%.1f,%lu,%d,%d,%.2f,%.0f\n", (unsigned long)now, attached ? 1 : 0, servoPct, (unsigned long)pulseUs(servoPct),
                  motorPct, (unsigned long)pulseUs(motorPct), motorUnlocked ? 1 : 0, deadmanOk ? 1 : 0, vbus, mA);
  }

  // SN und ST: alle 500 ms (die ADS-Wandlung blockiert etwa 16 ms)
  static uint32_t tSn = 0;
  if (now - tSn >= 500) {
    tSn = now;
    if (adsOk) ads.update();
    float vbus = inaOk ? INA.getBusVoltage() : NAN;
    float mA = inaOk ? INA.getCurrent() * 1000.0f : NAN;
    float mW = inaOk ? INA.getPower() * 1000.0f : NAN;
    float bt = bmpOk ? bmp.readTemperature() : NAN;
    float bp = bmpOk ? bmp.readPressure() / 100.0f : NAN;
    Serial.printf("SN,%lu,%.3f,%.1f,%.0f,%.2f,%.2f,%.2f,%.4f,%.0f,%.4f\n", (unsigned long)now, vbus, mA, mW, bt, bp,
                  adsOk ? ads.getTemperature() : NAN, adsOk ? ads.getNtcVoltage() : NAN, adsOk ? ads.getNtcResistance() : NAN, adsOk ? ads.getWaterVoltage() : NAN);
    Serial.printf("ST,%lu,%d,%u,%d,%.0f,%.0f\n", (unsigned long)now, pcaOn ? 1 : 0, lightMode, lightsDirect ? 1 : 0, pumpPct, ledPct);
  }

  // GP: jede Sekunde; dazu Positionen pro Sekunde zaehlen
  static uint32_t tGp = 0, updates = 0, lastSentences = 0, lastTimeVal = 0;
  if (gpsParser.time.isValid()) {
    uint32_t tv = gpsParser.time.value();      // hhmmsscc der Position: aendert sich einmal je Messzyklus
    if (tv != lastTimeVal) { lastTimeVal = tv; updates++; }
  }
  if (now - tGp >= 1000) {
    float dtS = (now - tGp) / 1000.0f;
    tGp = now;
    uint32_t passed = gpsParser.passedChecksum();
    Serial.printf("GP,%lu,%lu,%lu,%lu,%d,%d,%.2f,%.1f,%.1f,%.0f,%lu,%.1f,%lu,%.0f,%02d%02d%02d,%02d%02d%02d\n", (unsigned long)now,
                  (unsigned long)gpsParser.charsProcessed(), (unsigned long)passed, (unsigned long)gpsParser.failedChecksum(),
                  gpsParser.location.isValid() ? 1 : 0, gpsParser.satellites.isValid() ? (int)gpsParser.satellites.value() : -1,
                  gpsParser.hdop.isValid() ? gpsParser.hdop.hdop() : -1.0f, gpsParser.altitude.isValid() ? (float)gpsParser.altitude.meters() : NAN,
                  gpsParser.speed.isValid() ? (float)gpsParser.speed.kmph() : NAN, gpsParser.course.isValid() ? (float)gpsParser.course.deg() : NAN,
                  (unsigned long)(gpsParser.location.isValid() ? gpsParser.location.age() : 0), updates / dtS, (unsigned long)gpsBaud, gpsRateHz,
                  gpsParser.date.isValid() ? gpsParser.date.year() % 100 : 0, gpsParser.date.isValid() ? gpsParser.date.month() : 0, gpsParser.date.isValid() ? gpsParser.date.day() : 0,
                  gpsParser.time.isValid() ? gpsParser.time.hour() : 0, gpsParser.time.isValid() ? gpsParser.time.minute() : 0, gpsParser.time.isValid() ? gpsParser.time.second() : 0);
    updates = 0;
    (void)lastSentences;
  }
  delay(2);
}
