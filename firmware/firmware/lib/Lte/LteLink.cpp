#include "LteLink.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if ESP_ARDUINO_VERSION_MAJOR >= 3
#include <PPP.h>
#endif

bool LteLink::supported() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    return true;
#else
    return false;
#endif
}

const char* LteLink::stateText() const {
    switch (state_) {
        case State::OFF: return "aus";
        case State::STARTING: return "Modem startet";
        case State::ATTACHING: return "sucht Netz";
        case State::CONNECTED: return "verbunden";
        case State::FAILED: return "Fehler";
    }
    return "?";
}

void LteLink::fail(const char* text) {
    strncpy(err_, text, sizeof(err_) - 1);
    err_[sizeof(err_) - 1] = 0;
    state_ = State::FAILED;
}

#if ESP_ARDUINO_VERSION_MAJOR >= 3

std::string LteLink::ip() const { return connected() ? std::string(PPP.localIP().toString().c_str()) : std::string(); }

bool LteLink::start(int powerOnPin, int pwrKeyPin, int txPin, int rxPin) {
    if (task_ || apn_.empty()) return false;
    pwr_ = powerOnPin; key_ = pwrKeyPin; tx_ = txPin; rx_ = rxPin;
    err_[0] = 0;
    stopReq_ = false;
    state_ = State::STARTING;
    TaskHandle_t h = nullptr;
    if (xTaskCreate(&LteLink::taskEntry, "lte", 8192, this, 1, &h) != pdPASS) { fail("Task konnte nicht starten"); return false; }
    task_ = h;
    return true;
}

void LteLink::taskEntry(void* self) {
    static_cast<LteLink*>(self)->run();
    static_cast<LteLink*>(self)->task_ = nullptr;
    vTaskDelete(nullptr);
}

void LteLink::run() {
    // 1. Modem einschalten (LilyGO: GPIO12 HIGH, dann PWRKEY-Puls). Ein 100-ms-Puls schaltet ein laufendes Modem nicht aus.
    pinMode(pwr_, OUTPUT);
    digitalWrite(pwr_, HIGH);
    pinMode(key_, OUTPUT);
    digitalWrite(key_, LOW);  vTaskDelay(pdMS_TO_TICKS(100));
    digitalWrite(key_, HIGH); vTaskDelay(pdMS_TO_TICKS(100));
    digitalWrite(key_, LOW);  vTaskDelay(pdMS_TO_TICKS(2500));        // das Modem braucht einige Sekunden, bis es auf AT antwortet

    // 2. UART0 fuers Modem frei machen (USB-Konsole aus)
    if (serialEnd_) serialEnd_();
    vTaskDelay(pdMS_TO_TICKS(100));

    // 3. PPP: APN, optional PIN, Pins. Der Reset-Pin wird NICHT gesetzt (GPIO5 ist bei uns PCA_OE).
    PPP.setApn(apn_.c_str());
    if (!pin_.empty()) PPP.setPin(pin_.c_str());
    PPP.setPins(tx_, rx_, -1, -1, ESP_MODEM_FLOW_CONTROL_NONE);
    state_ = State::STARTING;
    bool ok = PPP.begin(PPP_MODEM_SIM7600, 0, 115200);                 // A76xx spricht den AT-Befehlssatz der SIM7600; UART0, 115200 Baud
    if (!ok) { PPP.end(); if (serialBegin_) serialBegin_(); fail("Modem antwortet nicht (SIM, Antenne, Strom?)"); return; }

    // 4. Im Netz anmelden (bis 90 s)
    state_ = State::ATTACHING;
    for (int i = 0; i < 900 && !PPP.attached() && !stopReq_; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (stopReq_) { PPP.end(); if (serialBegin_) serialBegin_(); state_ = State::OFF; return; }
    if (!PPP.attached()) { PPP.end(); if (serialBegin_) serialBegin_(); fail("Kein Netz (SIM, PIN, APN, Empfang?)"); return; }
    int q = PPP.RSSI();
    rssiDbm_ = (q >= 0 && q <= 31) ? (-113 + 2 * q) : q;               // je nach Version Anzeigewert 0..31 oder dBm
    op_ = PPP.operatorName().c_str();

    // 5. Datenmodus (PPP), bis 30 s auf eine IP warten
    PPP.mode(ESP_MODEM_MODE_CMUX);
    for (int i = 0; i < 300 && !PPP.connected() && !stopReq_; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (stopReq_) { PPP.end(); if (serialBegin_) serialBegin_(); state_ = State::OFF; return; }
    if (!PPP.connected()) { PPP.end(); if (serialBegin_) serialBegin_(); fail("Keine IP-Adresse vom Netz (APN?)"); return; }
    state_ = State::CONNECTED;

    // 6. Laufen lassen, bis gestoppt wird oder die Verbindung verloren geht
    while (!stopReq_ && PPP.connected()) vTaskDelay(pdMS_TO_TICKS(500));
    PPP.end();
    if (serialBegin_) serialBegin_();
    if (stopReq_) state_ = State::OFF; else fail("Verbindung verloren");
}

void LteLink::stop() {
    stopReq_ = true;
    for (int i = 0; i < 100 && task_; i++) delay(100);                // Task beenden lassen (bis 10 s)
    if (state_ != State::FAILED) state_ = State::OFF;
}

#else   // Arduino-Core 2.x: kein PPP

std::string LteLink::ip() const { return std::string(); }
bool LteLink::start(int, int, int, int) { fail("LTE braucht Arduino-Core 3.x (Umgebung MFOS_Main_core3)"); return false; }
void LteLink::taskEntry(void*) {}
void LteLink::run() {}
void LteLink::stop() { state_ = State::OFF; }

#endif
