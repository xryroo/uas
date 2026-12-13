#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <AsyncMqttClient.h>
#include <functional>

struct ScanResultMessage {
    bool valid = false;
    String requestId;
    String status;
    String category;
    String detectedLabel;
    float confidence = 0.0f;
};

class MqttManager {
public:
    using ScanResultCallback = std::function<void(const ScanResultMessage&)>;
    using ConnectionCallback = std::function<void()>;

    void begin();
    void loop(bool wifiConnected);

    void notifyWifiConnected();
    void notifyWifiDisconnected();

    bool isConnected() const;

    bool publishScanRequest(const String& requestId, uint32_t timestampMs);
    bool publishHeartbeat(const char* stateName,
                          const char* ledName,
                          bool buzzerActive,
                          const char* detectedType,
                          int8_t wifiRssi,
                          uint32_t uptimeMs);
    bool publishDisposalEvent(const String& requestId,
                              const String& detectedType,
                              const String& detectedLabel,
                              float confidence,
                              const char* binUsed,
                              const char* complianceStatus,
                              uint32_t uptimeMs);

    void onScanResult(ScanResultCallback cb);
    void onConnected(ConnectionCallback cb);

private:
    AsyncMqttClient _client;
    portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;

    volatile bool _connected = false;
    volatile bool _justConnected = false;
    volatile bool _shouldReconnect = false;
    uint32_t _lastReconnectAttemptMs = 0;

    bool _hasPendingScanResult = false;
    ScanResultMessage _pendingScanResult;

    // Buffer for fragmented MQTT messages across TCP packets
    String _rxTopic;
    String _rxBuffer;

    ScanResultCallback _onScanResultCb;
    ConnectionCallback _onConnectedCb;

    void handleMqttConnect(bool sessionPresent);
    void handleMqttDisconnect(AsyncMqttClientDisconnectReason reason);
    void handleMqttMessage(char* topic,
                           char* payload,
                           AsyncMqttClientMessageProperties properties,
                           size_t len,
                           size_t index,
                           size_t total);
    void processScanResultPayload(const String& payload);
    bool publishJson(const char* topic, const JsonDocument& doc, uint8_t qos = 1, bool retain = false);
};
