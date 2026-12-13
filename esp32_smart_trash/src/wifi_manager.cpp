#include "wifi_manager.h"

void WifiManager::begin(const char* ssid, const char* password, uint32_t reconnectIntervalMs) {
    _ssid = ssid;
    _password = password;
    _reconnectIntervalMs = reconnectIntervalMs;

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);

    WiFi.onEvent([this](WiFiEvent_t event, WiFiEventInfo_t info) {
        (void)info;
        this->handleWiFiEvent(event);
    });

    Serial.printf("[WiFi] Connecting to SSID: %s\n", _ssid);
    WiFi.begin(_ssid, _password);
    _lastReconnectAttemptMs = millis();
}

void WifiManager::handleWiFiEvent(WiFiEvent_t event) {
    switch (event) {
        case ARDUINO_EVENT_WIFI_STA_GOT_IP:
            _connected = true;
            _justConnected = true;
            break;

        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
            if (_connected) {
                _justDisconnected = true;
            }
            _connected = false;
            break;

        default:
            break;
    }
}

void WifiManager::loop() {
    if (_justConnected) {
        _justConnected = false;
        Serial.printf("[WiFi] Connected! IP: %s | RSSI: %d dBm\n",
                      WiFi.localIP().toString().c_str(), WiFi.RSSI());
        if (_onConnectedCb) {
            _onConnectedCb();
        }
    }

    if (_justDisconnected) {
        _justDisconnected = false;
        Serial.println("[WiFi] Disconnected from AP");
        if (_onDisconnectedCb) {
            _onDisconnectedCb();
        }
    }

    if (!_connected && (millis() - _lastReconnectAttemptMs >= _reconnectIntervalMs)) {
        _lastReconnectAttemptMs = millis();
        Serial.println("[WiFi] Attempting non-blocking reconnect...");
        WiFi.disconnect(false);
        WiFi.begin(_ssid, _password);
    }
}

bool WifiManager::isConnected() const {
    return _connected && (WiFi.status() == WL_CONNECTED);
}

int8_t WifiManager::rssi() const {
    return isConnected() ? static_cast<int8_t>(WiFi.RSSI()) : 0;
}

String WifiManager::ipAddress() const {
    return isConnected() ? WiFi.localIP().toString() : String("0.0.0.0");
}

void WifiManager::onConnected(ConnectedCallback cb) {
    _onConnectedCb = std::move(cb);
}

void WifiManager::onDisconnected(DisconnectedCallback cb) {
    _onDisconnectedCb = std::move(cb);
}
