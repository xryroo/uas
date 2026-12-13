#include "mqtt_manager.h"
#include "app_config.h"

namespace {
String mqttHostToString(const IPAddress& ip) {
    return ip.toString();
}

String mqttHostToString(const char* host) {
    return String(host);
}
}  // namespace

void MqttManager::begin() {
    _client.setServer(MQTT_HOST, MQTT_PORT);
    _client.setClientId(MQTT_CLIENT_ID);
    _client.setKeepAlive(MQTT_KEEPALIVE_SEC);

    if (strlen(MQTT_USERNAME) > 0) {
        _client.setCredentials(MQTT_USERNAME, MQTT_PASSWORD);
    }

    // Configure Last Will and Testament (LWT) so Node-RED knows immediately if ESP32 drops
    _client.setWill(TOPIC_AVAIL_ESP32, 1, true, "offline");

    _client.onConnect([this](bool sessionPresent) {
        this->handleMqttConnect(sessionPresent);
    });

    _client.onDisconnect([this](AsyncMqttClientDisconnectReason reason) {
        this->handleMqttDisconnect(reason);
    });

    _client.onMessage([this](char* topic,
                             char* payload,
                             AsyncMqttClientMessageProperties properties,
                             size_t len,
                             size_t index,
                             size_t total) {
        this->handleMqttMessage(topic, payload, properties, len, index, total);
    });
}

void MqttManager::notifyWifiConnected() {
    _shouldReconnect = true;
    _lastReconnectAttemptMs = 0; // Connect promptly
}

void MqttManager::notifyWifiDisconnected() {
    _connected = false;
    _shouldReconnect = false;
}

bool MqttManager::isConnected() const {
    return _connected && _client.connected();
}

void MqttManager::loop(bool wifiConnected) {
    if (_justConnected) {
        _justConnected = false;
        Serial.println("[MQTT] Connected to broker, subscribing & announcing online.");
        _client.publish(TOPIC_AVAIL_ESP32, 1, true, "online");
        _client.subscribe(TOPIC_SCAN_RESULT, 1);

        if (_onConnectedCb) {
            _onConnectedCb();
        }
    }

    // Deliver any scan result safely on the Arduino main loop thread
    ScanResultMessage msgCopy;
    bool deliver = false;
    portENTER_CRITICAL(&_mux);
    if (_hasPendingScanResult) {
        msgCopy = _pendingScanResult;
        _hasPendingScanResult = false;
        deliver = true;
    }
    portEXIT_CRITICAL(&_mux);

    if (deliver && _onScanResultCb) {
        _onScanResultCb(msgCopy);
    }

    if (wifiConnected && !_connected && _shouldReconnect) {
        uint32_t now = millis();
        if (now - _lastReconnectAttemptMs >= MQTT_RECONNECT_MS) {
            _lastReconnectAttemptMs = now;
            Serial.printf("[MQTT] Connecting to %s:%u...\n",
                          mqttHostToString(MQTT_HOST).c_str(), MQTT_PORT);
            _client.connect();
        }
    }
}

void MqttManager::handleMqttConnect(bool sessionPresent) {
    (void)sessionPresent;
    _connected = true;
    _shouldReconnect = false;
    _justConnected = true;
}

void MqttManager::handleMqttDisconnect(AsyncMqttClientDisconnectReason reason) {
    (void)reason;
    _connected = false;
    _shouldReconnect = true;
    Serial.println("[MQTT] Disconnected from broker.");
}

void MqttManager::handleMqttMessage(char* topic,
                                    char* payload,
                                    AsyncMqttClientMessageProperties properties,
                                    size_t len,
                                    size_t index,
                                    size_t total) {
    (void)properties;

    if (index == 0) {
        _rxTopic = String(topic);
        _rxBuffer = "";
        _rxBuffer.reserve(total);
    }

    for (size_t i = 0; i < len; ++i) {
        _rxBuffer += payload[i];
    }

    if (index + len == total) {
        if (_rxTopic == TOPIC_SCAN_RESULT) {
            processScanResultPayload(_rxBuffer);
        }
        _rxBuffer = "";
    }
}

void MqttManager::processScanResultPayload(const String& payload) {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, payload);
    if (err) {
        Serial.printf("[MQTT] JSON parse error on scan/result: %s\n", err.c_str());
        return;
    }

    ScanResultMessage parsed;
    parsed.valid = true;
    parsed.requestId = doc["request_id"] | "";
    parsed.status = doc["status"] | "error";
    parsed.category = doc["category"] | "UNKNOWN";
    parsed.detectedLabel = doc["detected_label"] | "";
    parsed.confidence = doc["confidence"] | 0.0f;

    parsed.status.toLowerCase();
    parsed.category.toUpperCase();

    portENTER_CRITICAL(&_mux);
    _pendingScanResult = parsed;
    _hasPendingScanResult = true;
    portEXIT_CRITICAL(&_mux);
}

bool MqttManager::publishJson(const char* topic, const JsonDocument& doc, uint8_t qos, bool retain) {
    if (!isConnected()) {
        return false;
    }
    String output;
    serializeJson(doc, output);
    uint16_t packetId = _client.publish(topic, qos, retain, output.c_str(), output.length());
    return packetId != 0 || qos == 0;
}

bool MqttManager::publishScanRequest(const String& requestId, uint32_t timestampMs) {
    JsonDocument doc;
    doc["event"] = "scan_request";
    doc["request_id"] = requestId;
    doc["timestamp_ms"] = timestampMs;
    return publishJson(TOPIC_SCAN_REQUEST, doc, 1, false);
}

bool MqttManager::publishHeartbeat(const char* stateName,
                                   const char* ledName,
                                   bool buzzerActive,
                                   const char* detectedType,
                                   int8_t wifiRssi,
                                   uint32_t uptimeMs) {
    JsonDocument doc;
    doc["device"] = "esp32";
    doc["status"] = "online";
    doc["state"] = stateName;
    doc["led"] = ledName;
    doc["buzzer"] = buzzerActive;
    doc["detected_type"] = detectedType;
    doc["wifi_rssi"] = wifiRssi;
    doc["uptime_ms"] = uptimeMs;
    return publishJson(TOPIC_ESP32_STATUS, doc, 0, true);
}

bool MqttManager::publishDisposalEvent(const String& requestId,
                                       const String& detectedType,
                                       const String& detectedLabel,
                                       float confidence,
                                       const char* binUsed,
                                       const char* complianceStatus,
                                       uint32_t uptimeMs) {
    JsonDocument doc;
    doc["request_id"] = requestId;
    doc["detected_type"] = detectedType;
    doc["detected_label"] = detectedLabel;
    doc["confidence"] = confidence;
    doc["bin_used"] = binUsed;
    doc["compliance_status"] = complianceStatus;
    doc["uptime_ms"] = uptimeMs;
    return publishJson(TOPIC_DISPOSAL_EVENT, doc, 1, false);
}

void MqttManager::onScanResult(ScanResultCallback cb) {
    _onScanResultCb = std::move(cb);
}

void MqttManager::onConnected(ConnectionCallback cb) {
    _onConnectedCb = std::move(cb);
}
