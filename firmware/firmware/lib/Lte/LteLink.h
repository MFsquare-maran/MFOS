// LteLink – LTE-Modem A7670E als Netzwerkanschluss (PPP), damit derselbe MQTT-Weg wie ueber WLAN laeuft.
//
//  NUR MIT ARDUINO-CORE 3.x (PlatformIO-Umgebung MFOS_Main_core3, siehe platformio.ini). Mit Core 2.x ist supported() false und start() tut nichts.
//  STAND: NICHT GEBAUT UND NICHT AM BOOT GEPRUEFT (keine SIM-Karte am Entwicklungsrechner). Quellen: Beispiele von LilyGO
//  (LilyGo-Modem-Series, T-A7670, Pins 26 TX, 27 RX, 4 PWRKEY, 12 POWERON) und arduino-esp32 libraries/PPP (v3.1.x).
//
//  Der ESP32 hat nur 3 UARTs (USB, GPS, SBUS). Das Modem bekommt darum UART0: waehrend LTE laeuft, ist die USB-Konsole aus (die Konsole im
//  Dashboard bleibt). Beim Beenden von LTE und nach jedem Neustart ist der USB-Anschluss wieder da.
//
//  Hardware-Hinweise (aus den LilyGO-Unterlagen, am Boot NICHT geprueft):
//   - GPIO12 (POWERON) muss HIGH sein. GPIO4 (PWRKEY) startet das Modem mit einem Puls.
//   - GPIO5 ist auf dem LilyGO-Board die RESET-Leitung des Modems UND bei uns PCA_OE: nur LOW (Ausgaenge frei) laesst das Modem laufen.
//     Diese Klasse fasst GPIO5 nie an.
//   - GPIO25 ist die DTR-Leitung des Modems UND bei uns der ESC (PWM). Der Ruhemodus des Modems ist standardmaessig aus (AT+CSCLK=0).
//   - GPIO33 ist die RING-Leitung des Modems UND bei uns SCL von I2C Bus 2. Pulst RING bei Meldungen, kann der Bus gestoert werden.
#pragma once
#include <Arduino.h>
#include <string>
#include <stdint.h>

class LteLink {
public:
    enum class State : uint8_t { OFF = 0, STARTING, ATTACHING, CONNECTED, FAILED };

    static bool supported();                                  // true nur mit Core 3.x

    void configure(const std::string& apn, const std::string& pin) { apn_ = apn; pin_ = pin; }
    // Wie die USB-Konsole beendet und wieder eingeschaltet wird (UART0 gehoert waehrend LTE dem Modem)
    void setSerialHooks(void (*end)(), void (*begin)()) { serialEnd_ = end; serialBegin_ = begin; }

    // Startet das Modem und PPP in einem eigenen Task (blockiert nicht). false, wenn nicht unterstuetzt, APN fehlt oder es schon laeuft.
    bool start(int powerOnPin, int pwrKeyPin, int txPin, int rxPin);
    void stop();                                              // PPP beenden, USB-Konsole zurueck. Das Modem bleibt eingeschaltet.

    State state() const { return state_; }
    const char* stateText() const;
    const char* error() const { return err_; }
    bool connected() const { return state_ == State::CONNECTED; }
    bool busy() const { return task_ != nullptr; }
    int  rssiDbm() const { return rssiDbm_; }
    const std::string& op() const { return op_; }
    std::string ip() const;

private:
    std::string apn_, pin_, op_;
    void (*serialEnd_)() = nullptr;
    void (*serialBegin_)() = nullptr;
    volatile State state_ = State::OFF;
    char err_[64] = {0};
    int rssiDbm_ = 0;
    int pwr_ = -1, key_ = -1, tx_ = -1, rx_ = -1;
    volatile bool stopReq_ = false;
    void* task_ = nullptr;
    static void taskEntry(void* self);
    void run();
    void fail(const char* text);
};
