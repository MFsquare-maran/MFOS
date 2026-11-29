#include <Arduino.h>
// BLE -> USB-Serial Bridge fuer ZWEI Geraete gleichzeitig (BLE-Central mit zwei Verbindungen):
//   1. Referenzsensor WitMotion WT9011DCL-BT50 (BLE-5.0-Protokoll, Name "WT901BLE...")
//   2. Test-Firmware test_imu auf dem ESP32 im Boot (Name "MFOS-IMU", rohe Messwerte des LSM9DS1)
// Bibliothek: NimBLE-Arduino 1.4.x (kann bis zu 3 Verbindungen)
//
// Ausgabe (Serial, 921600 Baud), eine Zeile pro Wert-Satz:
//   D,ms,ax,ay,az,gx,gy,gz,roll,pitch,yaw   Referenz: Beschleunigung [g], Gyro [grad/s], Winkel [grad]  (Sensor streamt, bis 200 Hz)
//   M,mx,my,mz                              Referenz: Magnetfeld (Rohwerte)  (per Abfrage, ca. 17 Hz)
//   Q,q0,q1,q2,q3                           Referenz: Quaternion             (1 Hz)
//   T,temp                                  Referenz: Temperatur [Grad C]    (1 Hz)
//   B,raw                                   Referenz: Akku-Rohwert           (1 Hz)
//   L,ms,seq,flags,ax,ay,az,gx,gy,gz,mx,my,mz   Boot-LSM9DS1: rohe Zaehler (int16) mit Empfangszeit der Bridge,
//                                               seq = Paketnummer (0..255), flags Bit0 = Magnet neu
//   S,wt,boot                               Verbindungsstatus (1 = verbunden), alle 2 s
//   # text                                  Statusmeldungen; "# BOATCFG gyro_dps=..." = Skalen des Boot-Chips
// Eingabe (Serial): "CMD FF AA 03 0A 00\n" -> Hex-Bytes werden an den Referenzsensor geschrieben.
#include <NimBLEDevice.h>

static const char* NAME_PREFIX = "WT901BLE";  // Standardname des Referenzsensors, ggf. anpassen
static const char* BOAT_NAME   = "MFOS-IMU";  // Name der Test-Firmware im Boot
static NimBLEUUID SVC_UUID("0000ffe5-0000-1000-8000-00805f9a34fb");
static NimBLEUUID NOTIFY_UUID("0000ffe4-0000-1000-8000-00805f9a34fb");
static NimBLEUUID WRITE_UUID("0000ffe9-0000-1000-8000-00805f9a34fb");
static NimBLEUUID BOAT_SVC("7e1f0001-5a3b-4c6d-9e10-6d6f73696d75");
static NimBLEUUID BOAT_DATA("7e1f0002-5a3b-4c6d-9e10-6d6f73696d75");
static NimBLEUUID BOAT_CFG("7e1f0003-5a3b-4c6d-9e10-6d6f73696d75");

static NimBLEClient* client = nullptr;       // Referenzsensor
static NimBLEClient* boatClient = nullptr;   // Boot-ESP
static NimBLERemoteCharacteristic* writeCh = nullptr;
static NimBLEAdvertisedDevice target;        // gefundener Referenzsensor
static NimBLEAdvertisedDevice boatTarget;    // gefundenes Boot-ESP
static bool haveWt = false, haveBoat = false;

static uint8_t buf[96];
static size_t blen = 0;

static int16_t s16(const uint8_t* p, int i) { return (int16_t)(p[i] | (p[i + 1] << 8)); }

static void handle61(const uint8_t* p) {  // Beschleunigung, Gyro, Winkel
  static uint32_t n61 = 0;
  if (++n61 % 100 == 1) {  // Diagnose: rohes Paket alle 100 Stueck
    Serial.print("W,");
    for (int i = 0; i < 20; i++) Serial.printf("%02X", p[i]);
    Serial.println();
  }
  const float a = 16.0f / 32768.0f, g = 2000.0f / 32768.0f, ang = 180.0f / 32768.0f;
  Serial.printf("D,%lu,%.4f,%.4f,%.4f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f\n", millis(),
                s16(p, 2) * a, s16(p, 4) * a, s16(p, 6) * a,
                s16(p, 8) * g, s16(p, 10) * g, s16(p, 12) * g,
                s16(p, 14) * ang, s16(p, 16) * ang, s16(p, 18) * ang);
}

static void handle71(const uint8_t* p) {  // Antwort auf Register-Abfrage
  uint16_t reg = p[2] | (p[3] << 8);
  switch (reg) {
    case 0x3A: Serial.printf("M,%d,%d,%d\n", s16(p, 4), s16(p, 6), s16(p, 8)); break;
    case 0x51: Serial.printf("Q,%.5f,%.5f,%.5f,%.5f\n", s16(p, 4) / 32768.0f, s16(p, 6) / 32768.0f,
                             s16(p, 8) / 32768.0f, s16(p, 10) / 32768.0f); break;
    case 0x40: Serial.printf("T,%.2f\n", s16(p, 4) / 100.0f); break;
    case 0x64: Serial.printf("B,%d\n", s16(p, 4)); break;
    default:  // beliebiges Register: R,reg,v0..v7 (8 aufeinanderfolgende Register, rohe int16)
      Serial.printf("R,%u", (unsigned)reg);
      for (int i = 0; i < 8; i++) Serial.printf(",%d", s16(p, 4 + 2 * i));
      Serial.println();
      break;
  }
}

static bool validHeader() { return buf[0] == 0x55 && (buf[1] == 0x61 || buf[1] == 0x71); }

static void onNotify(NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
  for (size_t i = 0; i < len; i++) {
    if (blen < sizeof(buf)) buf[blen++] = data[i];
  }
  for (;;) {
    while (blen >= 2 && !validHeader()) memmove(buf, buf + 1, --blen);
    if (blen == 1 && buf[0] != 0x55) blen = 0;
    if (blen < 20) break;
    if (buf[1] == 0x61) handle61(buf); else handle71(buf);
    memmove(buf, buf + 20, blen - 20);
    blen -= 20;
  }
}

// Paket vom Boot-ESP: seq, flags, 9 x int16
static void onBoatNotify(NimBLERemoteCharacteristic*, uint8_t* d, size_t len, bool) {
  if (len != 20) return;
  Serial.printf("L,%lu,%u,%u,%d,%d,%d,%d,%d,%d,%d,%d,%d\n", millis(), d[0], d[1],
                s16(d, 2), s16(d, 4), s16(d, 6), s16(d, 8), s16(d, 10), s16(d, 12), s16(d, 14), s16(d, 16), s16(d, 18));
}

// Suchen: findet Referenzsensor und/oder Boot-ESP (je nachdem, was noch fehlt)
static void scanForDevices(bool needWt, bool needBoat) {
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);
  NimBLEScanResults res = scan->start(3, false);
  for (int i = 0; i < res.getCount(); i++) {
    NimBLEAdvertisedDevice d = res.getDevice(i);
    if (needWt && !haveWt && d.getName().rfind(NAME_PREFIX, 0) == 0) {
      target = d; haveWt = true;
      Serial.printf("# gefunden: %s (%s)\n", d.getName().c_str(), d.getAddress().toString().c_str());
    } else if (needBoat && !haveBoat && (d.getName() == BOAT_NAME || d.isAdvertisingService(BOAT_SVC))) {
      boatTarget = d; haveBoat = true;
      Serial.printf("# gefunden: Boot-ESP %s (%s)\n", BOAT_NAME, d.getAddress().toString().c_str());
    }
  }
  scan->clearResults();
}

static bool connectAndSubscribe() {
  if (!client) client = NimBLEDevice::createClient();
  client->setConnectionParams(6, 12, 0, 200);  // 7,5-15 ms Intervall: noetig fuer hohe Datenraten
  if (!client->connect(&target)) return false;
  NimBLERemoteService* svc = client->getService(SVC_UUID);
  if (!svc) { client->disconnect(); return false; }
  writeCh = svc->getCharacteristic(WRITE_UUID);
  if (!writeCh) Serial.println("# kein Schreib-Characteristic ffe9 (Befehle nicht moeglich)");
  NimBLERemoteCharacteristic* ch = svc->getCharacteristic(NOTIFY_UUID);
  if (!ch || !ch->canNotify() || !ch->subscribe(true, onNotify)) { client->disconnect(); return false; }
  blen = 0;
  Serial.println("# verbunden, Daten laufen");
  return true;
}

static bool connectBoat() {
  if (!boatClient) boatClient = NimBLEDevice::createClient();
  boatClient->setConnectionParams(12, 24, 0, 400);  // 15-30 ms Intervall (zwei Verbindungen teilen sich die Funkzeit)
  if (!boatClient->connect(&boatTarget)) return false;
  NimBLERemoteService* svc = boatClient->getService(BOAT_SVC);
  if (!svc) { boatClient->disconnect(); return false; }
  NimBLERemoteCharacteristic* cfg = svc->getCharacteristic(BOAT_CFG);
  if (cfg && cfg->canRead()) Serial.printf("# BOATCFG %s\n", cfg->readValue().c_str());
  NimBLERemoteCharacteristic* ch = svc->getCharacteristic(BOAT_DATA);
  if (!ch || !ch->canNotify() || !ch->subscribe(true, onBoatNotify)) { boatClient->disconnect(); return false; }
  Serial.println("# Boot-ESP verbunden, Daten laufen");
  return true;
}

// ---- Befehle vom PC ----
static char line[96];
static size_t llen = 0;

static void runLine(char* s) {
  if (strncmp(s, "CMD ", 4) != 0) return;
  uint8_t out[16];
  size_t n = 0;
  for (char* tok = strtok(s + 4, " "); tok && n < sizeof(out); tok = strtok(nullptr, " "))
    out[n++] = (uint8_t)strtol(tok, nullptr, 16);
  if (n && writeCh && client && client->isConnected() && writeCh->writeValue(out, n, false))
    Serial.printf("# Befehl gesendet (%u Byte)\n", (unsigned)n);
  else
    Serial.println("# Befehl fehlgeschlagen (nicht verbunden?)");
}

static void pollSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (llen) { line[llen] = 0; runLine(line); llen = 0; }
    } else if (llen < sizeof(line) - 1) {
      line[llen++] = c;
    }
  }
}

// ---- Abfrage von Magnetfeld, Quaternion, Temperatur, Akku (Referenzsensor) ----
static void sendRead(uint8_t reg) {
  uint8_t c[5] = {0xFF, 0xAA, 0x27, reg, 0x00};
  if (writeCh) writeCh->writeValue(c, 5, false);
}

static uint32_t lastPoll = 0, lastScan = 0, lastStatus = 0;
static uint8_t tick = 0;
static bool wasWt = false, wasBoat = false;

void setup() {
  Serial.begin(921600);
  delay(500);
  Serial.println("# ESP32 BLE-Bridge startet (Referenzsensor + Boot-ESP)");
  NimBLEDevice::init("");
}

void loop() {
  pollSerial();
  bool wtOk = client && client->isConnected();
  bool boatOk = boatClient && boatClient->isConnected();

  if (wasWt && !wtOk) { Serial.println("# Referenzsensor getrennt"); haveWt = false; writeCh = nullptr; }
  if (wasBoat && !boatOk) { Serial.println("# Boot-ESP getrennt"); haveBoat = false; }
  wasWt = wtOk; wasBoat = boatOk;

  if (wtOk && millis() - lastPoll >= 50) {
    lastPoll = millis();
    tick = (tick + 1) % 20;  // 1 s Zyklus
    if (tick == 4) sendRead(0x51);        // Quaternion
    else if (tick == 9) sendRead(0x40);   // Temperatur
    else if (tick == 14) sendRead(0x64);  // Akku
    else sendRead(0x3A);                  // Magnetfeld
  }

  if (millis() - lastStatus >= 2000) {
    lastStatus = millis();
    Serial.printf("S,%d,%d\n", wtOk ? 1 : 0, boatOk ? 1 : 0);
  }

  // Fehlt eines der beiden Geraete: alle paar Sekunden suchen und verbinden (stoert die laufende Verbindung kurz)
  if ((!wtOk || !boatOk) && millis() - lastScan >= 4000) {
    lastScan = millis();
    Serial.printf("# suche %s%s%s ...\n", !wtOk ? "Referenzsensor" : "", (!wtOk && !boatOk) ? " und " : "", !boatOk ? "Boot-ESP" : "");
    scanForDevices(!wtOk, !boatOk);
    if (!wtOk && haveWt && !connectAndSubscribe()) haveWt = false;
    if (!boatOk && haveBoat && !connectBoat()) haveBoat = false;
  }
  delay(2);
}
