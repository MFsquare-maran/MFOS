#pragma once

#include <Arduino.h>

// SBUS-Empfänger für den Radiolink R10DS (laut Handbuch: rote LED = SBUS und PWM gleichzeitig, 10 Kanäle; nicht am Gerät geprüft).
//
// Liest das invertierte SBUS-Signal über eine Hardware-UART ein und liefert
// pro Kanal einen Wert von 0..100 %. SBUS ist invertiertes Serial mit
// 100000 Baud, 8E2, 25-Byte-Frames und 16 Kanälen à 11 Bit (0..2047).
//
// Die Invertierung übernimmt die ESP32-UART selbst (invert = true), es wird
// kein externer Inverter benötigt.
class RcReceiver {
public:
    // Im Konstruktor wird nur der RX-Pin übergeben.
    // Standardmässig wird UART1 (Serial1) verwendet: UART2 ist beim GPS,
    // UART0 am USB-Debug belegt.
    explicit RcReceiver(uint8_t rxPin, HardwareSerial& serial = Serial1);

    // UART starten (im setup() aufrufen). Aktiviert die Hardware-Invertierung.
    void begin();

    // Liest alle verfügbaren Bytes und dekodiert vollständige SBUS-Frames.
    // In jedem Loop-/Task-Durchlauf aufrufen.
    void update();

    // Kanalwert 0..100 % (geklemmt). channel ist 0-basiert (0 = Kanal 1).
    float getChannel(uint8_t channel);

    // Wertebereich eines Kanals aus der Messung am Sender (Rohwerte): Anschlag unten, Mitte, Anschlag oben.
    // Unten wird 0 %, die Mitte 50 %, oben 100 %. Ohne Aufruf gilt 172 / 991 / 1811 (SBUS-Standard).
    void setChannelRange(uint8_t channel, uint16_t minRaw, uint16_t midRaw, uint16_t maxRaw);

    // Roher SBUS-Wert 0..2047 (für Debug und Kalibrierung).
    uint16_t getRaw(uint8_t channel);

    // true, wenn kürzlich ein gültiger Frame kam und kein Failsafe aktiv ist.
    bool hasSignal();

    // Failsafe-Flag aus dem letzten Frame (Sender aus / ausser Reichweite).
    bool isFailsafe();

    // Frame-Lost-Flag aus dem letzten Frame (einzelner Frame verloren).
    bool isFrameLost();

    // ---- Funkqualität aus den SBUS-Frames (alle Werte beziehen sich auf die letzte volle Sekunde) ----
    // Der Empfänger gibt KEINE Signalstärke (RSSI in dBm) aus, nur diese Flags. Aus dem Anteil der
    // Frames ohne «Frame verloren» und ohne Failsafe ergibt sich ein Mass für den Paketverlust der Funkstrecke.
    float    getLinkQuality();     // 0..100 %, 100 = kein Paket verloren, 0 = keine Frames
    float    getFrameRate();       // gültige Frames pro Sekunde (Zeichen für Kabel-/UART-Probleme, wenn tiefer als normal)
    uint16_t getMaxGapMs();        // längste Pause zwischen zwei Frames [ms]
    uint32_t getFramesTotal();     // alle gültigen Frames seit dem Start

private:
    HardwareSerial& _serial;
    uint8_t         _rxPin;

    // SBUS-Konstanten
    static constexpr uint8_t  NUM_CHANNELS    = 16;
    static constexpr uint32_t SBUS_BAUD       = 100000;
    static constexpr uint8_t  SBUS_FRAME_SIZE = 25;
    static constexpr uint8_t  SBUS_HEADER     = 0x0F;
    static constexpr uint8_t  SBUS_FOOTER     = 0x00;

    // Wertebereich für die 0..100 %-Umrechnung.
    // 172 = untere Grenze (0 %), 1811 = obere Grenze (100 %).
    static constexpr uint16_t SBUS_MIN = 172;
    static constexpr uint16_t SBUS_MAX = 1811;

    // Nach dieser Zeit ohne gültigen Frame gilt das Signal als verloren.
    static constexpr uint32_t SIGNAL_TIMEOUT_MS = 100;

    // Funkverlust aus dem Anteil verlorener Frames (gleitender Mittelwert): ab LOST_ENTER gilt das Signal als weg, unter LOST_EXIT ist es wieder da.
    static constexpr float LOST_EMA_ALPHA = 0.15f;
    static constexpr float LOST_ENTER = 0.60f;
    static constexpr float LOST_EXIT  = 0.30f;

    // Empfangspuffer und Parser-Status
    uint8_t  _frame[SBUS_FRAME_SIZE];
    uint8_t  _index;
    uint16_t _channels[NUM_CHANNELS];
    bool     _failsafe;
    bool     _frameLost;
    uint32_t _lastFrameMs;
    float    _lostEma;          // Anteil verlorener Frames, 0..1
    bool     _linkBad;          // Funkverlust erkannt

    // Zähler für die Funkqualität (Fenster von 1 s)
    static constexpr uint32_t LINK_WINDOW_MS = 1000;
    uint32_t _winStartMs;
    uint16_t _winFrames;      // gültige Frames im Fenster
    uint16_t _winGood;        // davon ohne «Frame verloren» und ohne Failsafe
    uint16_t _winMaxGapMs;
    float    _lq;
    float    _rate;
    uint16_t _maxGap;
    uint32_t _framesTotal;

    // Zerlegt einen vollständigen, gültigen Frame in die 16 Kanäle.
    void decodeFrame();

    // Bereich je Kanal (siehe setChannelRange)
    uint16_t _rMin[NUM_CHANNELS];
    uint16_t _rMid[NUM_CHANNELS];
    uint16_t _rMax[NUM_CHANNELS];

    // Rechnet einen rohen SBUS-Wert des Kanals in 0..100 % um.
    float rawToPercent(uint8_t channel, uint16_t raw);
};