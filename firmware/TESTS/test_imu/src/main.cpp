/**********************************************************************
 *  test_imu  –  Rohdaten-Stream des LSM9DS1 (9DOF) fuer die Kalibrierung
 *
 *  Der ESP32 rechnet hier BEWUSST nichts: keine Offsets, keine Filter,
 *  keine Achsentausche, kein Heading. Er liest den Chip und schickt die
 *  Werte so, wie der Chip sie liefert. Alles Weitere (Hard-/Soft-Iron,
 *  Achsenlage, Einbaulage, Heading) rechnet der PC im Vergleich mit dem
 *  Referenz-Kompass (TESTS/test_kompass). Die Ergebnisse kommen danach
 *  in die Hauptfirmware.
 *
 *  Zwei Wege zum PC:
 *   1. USB-Serial (921600 Baud), Textzeilen, zum Testen am Kabel.
 *   2. Bluetooth LE (Name "MFOS-IMU"), damit man das Boot frei drehen kann:
 *      Die ESP32-Bridge von test_kompass verbindet sich mit diesem ESP32
 *      UND mit dem Referenzsensor und reicht beides an den PC weiter.
 *
 *  Pins wie include/pins.h der Hauptfirmware: I2C Bus1 = IMU.
 *
 *  Serielle Zeilen:
 *    I,us,ax,ay,az,gx,gy,gz,mx,my,mz,mnew   Messwerte (g, °/s, gauss);
 *                                            mnew = 1, wenn der Magnet-Wert neu ist
 *    T,grad                                  Chip-Temperatur, 1 Hz
 *    H,...                                   Einstellungen (beim Start und auf '?')
 *    # text                                  Meldungen
 *
 *  Bluetooth-Paket (Notify, 20 Byte, 50 Hz):
 *    byte 0     laufende Nummer (u8, wiederholt sich)
 *    byte 1     Flags (Bit 0 = Magnet-Wert neu)
 *    byte 2..19 ax,ay,az,gx,gy,gz,mx,my,mz als int16 little endian = rohe Zaehler des Chips
 *  Die Skalen (Zaehler -> g, °/s, gauss) stehen als Text im Config-Characteristic.
 *
 *  Befehle (ein Zeichen, bei Zahl danach z. B. "r100"), nur seriell:
 *    ?     Einstellungen und Hilfe ausgeben
 *    p     Stream anhalten / fortsetzen
 *    r<n>  Stream-Rate in Hz (5 bis 200, Standard 50)
 *********************************************************************/
#include <Arduino.h>
#include <Wire.h>
#include <SparkFunLSM9DS1.h>
#include <NimBLEDevice.h>

#define BUS1_SDA     19
#define BUS1_SCL     23
#define ADDR_IMU_AG  0x6B
#define ADDR_IMU_M   0x1E

// Weitere Pins nur fuer den sicheren Zustand in setup() (wie include/pins.h der Hauptfirmware)
#define PCA_OE_PIN    5     // PCA9685 Output-Enable, active LOW (10k Pull-up nach 3V3): HIGH = Licht und Pumpe aus
#define SERVO_PIN    18     // Ruder-Servo
#define ESC_PIN      25     // Fahrtregler / Motor

// Einstellungen des Chips (hier ändern, dann neu hochladen). Die Auswertung liest sie aus der H-Zeile.
static const uint16_t GYRO_SCALE_DPS  = 500;   // 245, 500, 2000
static const uint8_t  GYRO_ODR_CODE   = 3;     // 1=14.9, 2=59.5, 3=119, 4=238, 5=476, 6=952 Hz
static const uint8_t  ACCEL_SCALE_G   = 4;     // 2, 4, 8, 16
static const uint8_t  ACCEL_ODR_CODE  = 3;     // 1=10, 2=50, 3=119, 4=238, 5=476, 6=952 Hz
static const uint8_t  MAG_SCALE_GAUSS = 4;     // 4, 8, 12, 16
static const uint8_t  MAG_ODR_CODE    = 7;     // 6=40 Hz, 7=80 Hz

// ---- Bluetooth LE (Peripheral) ----
static const char* BLE_NAME = "MFOS-IMU";                                   // danach sucht die Bridge
static NimBLEUUID SVC_UUID ("7e1f0001-5a3b-4c6d-9e10-6d6f73696d75");
static NimBLEUUID DATA_UUID("7e1f0002-5a3b-4c6d-9e10-6d6f73696d75");        // Notify: Messwerte
static NimBLEUUID CFG_UUID ("7e1f0003-5a3b-4c6d-9e10-6d6f73696d75");        // Read: Skalen als Text
static NimBLECharacteristic* chData   = nullptr;
static NimBLEServer*         bleServer = nullptr;
static uint8_t               bleSeq    = 0;

class BleCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* s, ble_gap_conn_desc* desc) {
    s->updateConnParams(desc->conn_handle, 12, 24, 0, 400);                 // 15 bis 30 ms Intervall
    Serial.println("# BLE: verbunden");
  }
  void onDisconnect(NimBLEServer*) {
    Serial.println("# BLE: getrennt, werbe wieder");
    NimBLEDevice::startAdvertising();
  }
};
static BleCallbacks bleCb;

static void bleBegin() {
  NimBLEDevice::init(BLE_NAME);
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  bleServer = NimBLEDevice::createServer();
  bleServer->setCallbacks(&bleCb);
  NimBLEService* svc = bleServer->createService(SVC_UUID);
  chData = svc->createCharacteristic(DATA_UUID, NIMBLE_PROPERTY::NOTIFY);
  NimBLECharacteristic* chCfg = svc->createCharacteristic(CFG_UUID, NIMBLE_PROPERTY::READ);
  char cfg[96];
  snprintf(cfg, sizeof(cfg), "gyro_dps=%u,accel_g=%u,mag_gauss=%u,hz=%u", GYRO_SCALE_DPS, ACCEL_SCALE_G, MAG_SCALE_GAUSS, 50);
  chCfg->setValue(cfg);
  svc->start();
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(SVC_UUID);
  adv->setScanResponse(true);
  adv->start();
  Serial.printf("# BLE: werbe als \"%s\"\n", BLE_NAME);
}

LSM9DS1  imu;
bool     imuOk     = false;
bool     streaming = true;
uint16_t streamHz  = 50;
uint32_t nextTick  = 0;
uint32_t nextTemp  = 0;
int16_t  lastMx = 0, lastMy = 0, lastMz = 0;      // rohe Zaehler des Magnetometers

static void printSettings() {
  Serial.printf("H,imu=%s,gyro_dps=%u,gyro_odr=%u,accel_g=%u,accel_odr=%u,mag_gauss=%u,mag_odr=%u,stream_hz=%u\n",
                imuOk ? "ok" : "FEHLT", GYRO_SCALE_DPS, GYRO_ODR_CODE, ACCEL_SCALE_G, ACCEL_ODR_CODE,
                MAG_SCALE_GAUSS, MAG_ODR_CODE, streamHz);
}

static void handleSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '?') {
      printSettings();
      Serial.println("# Befehle: ? Einstellungen | p Pause | r<Hz> Stream-Rate (5..200)");
    } else if (c == 'p') {
      streaming = !streaming;
      Serial.printf("# Stream %s\n", streaming ? "laeuft" : "angehalten");
    } else if (c == 'r') {
      long hz = Serial.parseInt();
      if (hz >= 5 && hz <= 200) { streamHz = (uint16_t)hz; printSettings(); }
      else Serial.println("# Rate muss 5..200 Hz sein");
    }
  }
}

void setup() {
  // Sicherer Zustand der Peripherie (das ESP32 sitzt im Boot mit allem verbunden), noch vor allem anderen.
  // Licht und Pumpe (PCA9685): Ausgaenge sperren. Motor-ESC und Ruder-Servo: Pin fest auf LOW = kein Signal.
  // Nicht angefasst: LTE-Modem (PWRKEY), GPS, SBUS, Bus2. Diese Firmware steuert nichts.
  pinMode(PCA_OE_PIN, OUTPUT);  digitalWrite(PCA_OE_PIN, HIGH);
  pinMode(ESC_PIN, OUTPUT);     digitalWrite(ESC_PIN, LOW);
  pinMode(SERVO_PIN, OUTPUT);   digitalWrite(SERVO_PIN, LOW);

  Serial.begin(921600);
  delay(400);
  Serial.println("\n# test_imu: LSM9DS1 Rohdaten-Stream");

  Wire.begin(BUS1_SDA, BUS1_SCL);
  Wire.setClock(400000);

  imu.settings.device.commInterface = IMU_MODE_I2C;
  imu.settings.device.agAddress     = ADDR_IMU_AG;
  imu.settings.device.mAddress      = ADDR_IMU_M;

  imu.settings.gyro.enabled    = true;
  imu.settings.gyro.scale      = GYRO_SCALE_DPS;
  imu.settings.gyro.sampleRate = GYRO_ODR_CODE;
  imu.settings.accel.enabled    = true;
  imu.settings.accel.scale      = ACCEL_SCALE_G;
  imu.settings.accel.sampleRate = ACCEL_ODR_CODE;
  imu.settings.mag.enabled     = true;
  imu.settings.mag.scale       = MAG_SCALE_GAUSS;
  imu.settings.mag.sampleRate  = MAG_ODR_CODE;
  imu.settings.mag.XYPerformance = 3;        // Ultra-High
  imu.settings.mag.ZPerformance  = 3;
  imu.settings.mag.operatingMode = 0;        // dauernd messen
  imu.settings.mag.tempCompensationEnable = true;

  imuOk = (imu.begin(ADDR_IMU_AG, ADDR_IMU_M, Wire) != 0);
  if (imuOk) {
    // begin() ruft intern init() auf und setzt damit ALLE Einstellungen oben auf die Standardwerte der Bibliothek
    // (Beschleunigung 2 g, Gyro 245 dps). Darum Skalen und Raten erst jetzt mit den Setzern schreiben.
    imu.setGyroScale(GYRO_SCALE_DPS);
    imu.setAccelScale(ACCEL_SCALE_G);
    imu.setMagScale(MAG_SCALE_GAUSS);
    imu.setGyroODR(GYRO_ODR_CODE);
    imu.setAccelODR(ACCEL_ODR_CODE);
    imu.setMagODR(MAG_ODR_CODE);
    // Chip-Offsets des Magnetometers auf 0: wir wollen echte Rohwerte
    imu.magOffset(0, 0); imu.magOffset(1, 0); imu.magOffset(2, 0);
  }

  printSettings();
  if (!imuOk) Serial.println("# FEHLER: LSM9DS1 antwortet nicht (Verdrahtung, Adresse 0x6B/0x1E, Bus1 = GPIO19 SDA / GPIO23 SCL)");
  bleBegin();
  nextTick = micros();
}

void loop() {
  handleSerial();
  if (!imuOk) { delay(500); printSettings(); return; }

  uint32_t now = micros();
  if (streaming && (int32_t)(now - nextTick) >= 0) {
    nextTick += 1000000UL / streamHz;
    if ((int32_t)(now - nextTick) > 0) nextTick = now + 1000000UL / streamHz;   // nach einer Pause neu aufsetzen

    imu.readAccel();
    imu.readGyro();
    bool mnew = false;
    if (imu.magAvailable()) { imu.readMag(); lastMx = imu.mx; lastMy = imu.my; lastMz = imu.mz; mnew = true; }

    Serial.printf("I,%lu,%.5f,%.5f,%.5f,%.3f,%.3f,%.3f,%.5f,%.5f,%.5f,%d\n",
                  (unsigned long)now,
                  imu.calcAccel(imu.ax), imu.calcAccel(imu.ay), imu.calcAccel(imu.az),
                  imu.calcGyro(imu.gx),  imu.calcGyro(imu.gy),  imu.calcGyro(imu.gz),
                  imu.calcMag(lastMx),   imu.calcMag(lastMy),   imu.calcMag(lastMz),
                  mnew ? 1 : 0);

    // Bluetooth: gleiche Werte als rohe Zaehler, 20 Byte
    if (chData && bleServer && bleServer->getConnectedCount() > 0) {
      uint8_t pkt[20];
      pkt[0] = bleSeq++;
      pkt[1] = mnew ? 1 : 0;
      const int16_t v[9] = {imu.ax, imu.ay, imu.az, imu.gx, imu.gy, imu.gz, lastMx, lastMy, lastMz};
      for (int i = 0; i < 9; i++) {
        pkt[2 + 2 * i] = (uint8_t)(v[i] & 0xFF);
        pkt[3 + 2 * i] = (uint8_t)((v[i] >> 8) & 0xFF);
      }
      chData->setValue(pkt, sizeof(pkt));
      chData->notify();
    }
  }

  if ((int32_t)(millis() - nextTemp) >= 0) {
    nextTemp = millis() + 1000;
    imu.readTemp();
    Serial.printf("T,%.2f\n", 25.0f + (float)imu.temperature / 16.0f);     // laut Datenblatt 16 LSB/°C um 25 °C
  }
}
