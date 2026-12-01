// MqttLink – MQTT 3.1.1 ueber WebSocket mit TLS (wss), Weg B aus deploy/README.md.
//  Nutzt den MQTT-Client von ESP-IDF (esp-mqtt, im Arduino-Core enthalten, Core 2.x und 3.x).
//  Das Serverzertifikat wird IMMER gegen das feste Wurzelzertifikat (RootCa.h) geprueft, auch der Hostname.
//  Es gibt keinen "unsicher"-Modus (Sicherheitsregel 7). Verbunden wird nur mit gueltiger Uhrzeit (Aufrufer prueft).
//  Nur Arduino, am PC nicht pruefbar, nicht gebaut.
#pragma once
#include <Arduino.h>
#include <string>

struct MqttMessage {
    std::string topic;
    std::string payload;
};

class MqttLink {
public:
    // Startet die Verbindung. uri z. B. "wss://mfos.mfsquare.ch:443/mqtt". Mehrfaches Aufrufen startet neu.
    bool begin(const std::string& uri, const std::string& clientId, const std::string& user, const std::string& password,
               const std::string& statusTopic, const std::string& cmdTopic);
    void stop();
    bool started() const { return client_ != nullptr; }
    bool connected() const { return connected_; }
    uint32_t connectedSinceMs() const { return connectedSinceMs_; }
    // Ergebnis des letzten Fehlers (nur Text, nie Zugangsdaten)
    const char* lastError() const { return lastError_; }
    // gesendete und empfangene Nutzdaten (Themen und Nachrichten), Grundlage des LTE-Datenzaehlers (Schaetzung)
    uint32_t txBytes() const { return txBytes_; }
    uint32_t rxBytes() const { return rxBytes_; }

    bool publish(const std::string& topic, const std::string& payload, int qos = 0, bool retain = false);
    // Holt die naechste empfangene Nachricht (aus der Warteschlange, nicht blockierend). false = keine.
    bool poll(MqttMessage& out);

    // intern (aus dem MQTT-Task)
    void onConnected();
    void onDisconnected();
    void onData(const char* topic, int topicLen, const char* data, int dataLen, int offset, int total);
    void onError(const char* text);

private:
    void* client_ = nullptr;
    volatile bool connected_ = false;
    volatile uint32_t txBytes_ = 0, rxBytes_ = 0;
    volatile uint32_t connectedSinceMs_ = 0;
    char lastError_[48] = {0};
    std::string statusTopic_, cmdTopic_;
    std::string willTopic_, willMsg_, uri_, clientId_, user_, pass_;     // muessen so lange leben wie der Client
    // Warteschlange (Task -> loop), klein: Befehle sind selten
    static const int QN = 8;
    MqttMessage queue_[QN];
    volatile int qHead_ = 0, qTail_ = 0;
    SemaphoreHandle_t mutex_ = nullptr;
    std::string asmTopic_, asmData_;                                    // Zusammensetzen zerstueckelter Nachrichten
    bool asmDrop_ = false;
};
