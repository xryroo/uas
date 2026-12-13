#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <functional>

class WifiManager {
public:
    using ConnectedCallback = std::function<void()>;
    using DisconnectedCallback = std::function<void()>;

    void begin(const char* ssid, const char* password, uint32_t reconnectIntervalMs = 5000UL);
    void loop();

    bool isConnected() const;
    int8_t rssi() const;
    String ipAddress() const;

    void onConnected(ConnectedCallback cb);
    void onDisconnected(DisconnectedCallback cb);

private:
    const char* _ssid = nullptr;
    const char* _password = nullptr;
    uint32_t _reconnectIntervalMs = 5000UL;
    uint32_t _lastReconnectAttemptMs = 0;

    volatile bool _connected = false;
    volatile bool _justConnected = false;
    volatile bool _justDisconnected = false;

    ConnectedCallback _onConnectedCb;
    DisconnectedCallback _onDisconnectedCb;

    void handleWiFiEvent(WiFiEvent_t event);
};
