#include "MqttLink.h"
#include "RootCa.h"
#include "mqtt_client.h"
#include "freertos/semphr.h"

static const size_t MAX_MSG = 8192;      // groessere Befehle (zum Beispiel Kurs-Stuecke) werden verworfen, nicht abgeschnitten

static void eventHandler(void* arg, esp_event_base_t, int32_t id, void* ev) {
    MqttLink* self = (MqttLink*)arg;
    esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)ev;
    switch ((esp_mqtt_event_id_t)id) {
        case MQTT_EVENT_CONNECTED:    self->onConnected(); break;
        case MQTT_EVENT_DISCONNECTED: self->onDisconnected(); break;
        case MQTT_EVENT_DATA:         self->onData(e->topic, e->topic_len, e->data, e->data_len, e->current_data_offset, e->total_data_len); break;
        case MQTT_EVENT_ERROR:
            if (e->error_handle && e->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT) {
                self->onError("Transport (Netz oder Zertifikat)");
            } else if (e->error_handle && e->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
                self->onError("Server lehnt ab (Benutzer/Passwort?)");
            } else {
                self->onError("MQTT-Fehler");
            }
            break;
        default: break;
    }
}

bool MqttLink::begin(const std::string& uri, const std::string& clientId, const std::string& user, const std::string& password,
                     const std::string& statusTopic, const std::string& cmdTopic) {
    stop();
    if (!mutex_) mutex_ = xSemaphoreCreateMutex();
    uri_ = uri; clientId_ = clientId; user_ = user; pass_ = password;
    statusTopic_ = statusTopic; cmdTopic_ = cmdTopic;
    willTopic_ = statusTopic;
    willMsg_ = "{\"online\":false}";

    esp_mqtt_client_config_t cfg = {};
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    cfg.broker.address.uri = uri_.c_str();
    cfg.broker.verification.certificate = MFOS_ROOT_CA_PEM;          // Hostname wird geprueft (skip_cert_common_name_check bleibt aus)
    cfg.credentials.client_id = clientId_.c_str();
    cfg.credentials.username = user_.c_str();
    cfg.credentials.authentication.password = pass_.c_str();
    cfg.session.keepalive = 30;
    cfg.session.last_will.topic = willTopic_.c_str();
    cfg.session.last_will.msg = willMsg_.c_str();
    cfg.session.last_will.msg_len = (int)willMsg_.size();
    cfg.session.last_will.qos = 1;
    cfg.session.last_will.retain = 1;
    cfg.network.reconnect_timeout_ms = 10000;
    cfg.buffer.size = 2048;
#else
    cfg.uri = uri_.c_str();
    cfg.cert_pem = MFOS_ROOT_CA_PEM;                                  // Hostname wird geprueft (skip_cert_common_name_check bleibt aus)
    cfg.client_id = clientId_.c_str();
    cfg.username = user_.c_str();
    cfg.password = pass_.c_str();
    cfg.keepalive = 30;
    cfg.lwt_topic = willTopic_.c_str();
    cfg.lwt_msg = willMsg_.c_str();
    cfg.lwt_msg_len = (int)willMsg_.size();
    cfg.lwt_qos = 1;
    cfg.lwt_retain = 1;
    cfg.reconnect_timeout_ms = 10000;
    cfg.buffer_size = 2048;
#endif
    esp_mqtt_client_handle_t c = esp_mqtt_client_init(&cfg);
    if (!c) { onError("init"); return false; }
    esp_mqtt_client_register_event(c, MQTT_EVENT_ANY, eventHandler, this);
    if (esp_mqtt_client_start(c) != ESP_OK) { esp_mqtt_client_destroy(c); onError("start"); return false; }
    client_ = c;
    return true;
}

void MqttLink::stop() {
    if (!client_) return;
    esp_mqtt_client_handle_t c = (esp_mqtt_client_handle_t)client_;
    client_ = nullptr;
    connected_ = false;
    esp_mqtt_client_stop(c);
    esp_mqtt_client_destroy(c);
}

bool MqttLink::publish(const std::string& topic, const std::string& payload, int qos, bool retain) {
    if (!client_ || !connected_) return false;
    txBytes_ += (uint32_t)(topic.size() + payload.size() + 8);
    // enqueue statt publish: blockiert den Aufrufer nie lange
    return esp_mqtt_client_enqueue((esp_mqtt_client_handle_t)client_, topic.c_str(), payload.data(), (int)payload.size(), qos, retain ? 1 : 0, true) >= 0;
}

bool MqttLink::poll(MqttMessage& out) {
    bool got = false;
    xSemaphoreTake(mutex_, portMAX_DELAY);
    if (qTail_ != qHead_) {
        out = queue_[qTail_];
        qTail_ = (qTail_ + 1) % QN;
        got = true;
    }
    xSemaphoreGive(mutex_);
    return got;
}

void MqttLink::onConnected() {
    lastError_[0] = 0;
    connectedSinceMs_ = millis();
    esp_mqtt_client_handle_t c = (esp_mqtt_client_handle_t)client_;
    if (c) {
        esp_mqtt_client_subscribe(c, cmdTopic_.c_str(), 1);
        esp_mqtt_client_publish(c, statusTopic_.c_str(), "{\"online\":true}", 0, 1, 1);
    }
    connected_ = true;
}

void MqttLink::onDisconnected() { connected_ = false; }

void MqttLink::onError(const char* text) {
    strncpy(lastError_, text, sizeof(lastError_) - 1);
    lastError_[sizeof(lastError_) - 1] = 0;
}

void MqttLink::onData(const char* topic, int topicLen, const char* data, int dataLen, int offset, int total) {
    if (offset == 0) {                                                  // erstes Stueck: Thema merken
        asmTopic_.assign(topic ? topic : "", topic ? (size_t)topicLen : 0);
        asmData_.clear();
        asmDrop_ = ((size_t)total > MAX_MSG);
    }
    rxBytes_ += (uint32_t)dataLen + (offset == 0 ? (uint32_t)topicLen + 8 : 0);
    if (asmDrop_) return;
    asmData_.append(data, (size_t)dataLen);
    if ((int)asmData_.size() < total) return;                           // noch nicht komplett
    xSemaphoreTake(mutex_, portMAX_DELAY);
    int next = (qHead_ + 1) % QN;
    if (next != qTail_) {                                               // Warteschlange voll: Nachricht verwerfen (Befehle verfallen ohnehin)
        queue_[qHead_].topic = asmTopic_;
        queue_[qHead_].payload = asmData_;
        qHead_ = next;
    }
    xSemaphoreGive(mutex_);
}
