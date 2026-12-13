#include <Arduino.h>
#include "app_config.h"
#include "wifi_manager.h"
#include "mqtt_manager.h"

// ============================================================================
// System State Machine
// ============================================================================
enum class SystemState {
    STANDBY,
    SCANNING,
    WAITING_BIN,
    RESULT_OK,
    RESULT_WRONG
};

// ============================================================================
// Reusable Non-Blocking Debounced Digital Input
// ============================================================================
struct DebouncedInput {
    uint8_t pin;
    bool activeLow;
    uint32_t debounceMs;

    bool lastRawState = false;
    bool stableState = false;
    bool prevStableState = false;
    uint32_t lastChangeMs = 0;

    void begin(uint8_t inputPin, uint8_t pinModeType, bool isActiveLow, uint32_t debounceDurationMs) {
        pin = inputPin;
        activeLow = isActiveLow;
        debounceMs = debounceDurationMs;
        pinMode(pin, pinModeType);

        bool initial = readActive();
        lastRawState = initial;
        stableState = initial;
        prevStableState = initial;
        lastChangeMs = millis();
    }

    bool readActive() const {
        int raw = digitalRead(pin);
        return activeLow ? (raw == LOW) : (raw == HIGH);
    }

    void update(uint32_t nowMs) {
        prevStableState = stableState;
        bool currentRaw = readActive();

        if (currentRaw != lastRawState) {
            lastRawState = currentRaw;
            lastChangeMs = nowMs;
        }

        if ((nowMs - lastChangeMs) >= debounceMs) {
            stableState = currentRaw;
        }
    }

    bool isActive() const {
        return stableState;
    }

    bool justActivated() const {
        return stableState && !prevStableState;
    }

    bool justDeactivated() const {
        return !stableState && prevStableState;
    }
};

// ============================================================================
// Global Managers & Hardware Instances
// ============================================================================
static WifiManager wifiManager;
static MqttManager mqttManager;

static DebouncedInput pushButton;
static DebouncedInput irOrganic;
static DebouncedInput irInorganic;

// ============================================================================
// State Machine Runtime Variables
// ============================================================================
static SystemState currentState = SystemState::STANDBY;
static uint32_t stateEnteredMs = 0;
static uint32_t lastHeartbeatMs = 0;
static uint32_t lastBlinkToggleMs = 0;
static bool scanningYellowOn = true;

static uint32_t scanSequence = 0;
static String activeRequestId = "";
static String detectedType = "";
static String detectedLabel = "";
static float detectedConfidence = 0.0f;

static bool buzzerState = false;
static const char* currentLedLabel = "YELLOW";

// ============================================================================
// Helper Functions
// ============================================================================
static const char* stateToString(SystemState state) {
    switch (state) {
        case SystemState::STANDBY:      return "STANDBY";
        case SystemState::SCANNING:     return "SCANNING";
        case SystemState::WAITING_BIN:  return "WAITING_BIN";
        case SystemState::RESULT_OK:    return "RESULT_OK";
        case SystemState::RESULT_WRONG: return "RESULT_WRONG";
        default:                        return "UNKNOWN";
    }
}

static void writeOutputPin(uint8_t pin, bool active, bool activeHigh) {
    digitalWrite(pin, (active == activeHigh) ? HIGH : LOW);
}

static void setTrafficLights(bool redOn, bool yellowOn, bool greenOn) {
    writeOutputPin(PIN_LED_RED, redOn, LED_ACTIVE_HIGH);
    writeOutputPin(PIN_LED_YELLOW, yellowOn, LED_ACTIVE_HIGH);
    writeOutputPin(PIN_LED_GREEN, greenOn, LED_ACTIVE_HIGH);

    if (redOn) {
        currentLedLabel = "RED";
    } else if (greenOn) {
        currentLedLabel = "GREEN";
    } else if (yellowOn) {
        currentLedLabel = (currentState == SystemState::SCANNING) ? "YELLOW_BLINK" : "YELLOW";
    } else {
        currentLedLabel = (currentState == SystemState::SCANNING) ? "YELLOW_BLINK" : "OFF";
    }
}

static void setBuzzer(bool active) {
    buzzerState = active;
    writeOutputPin(PIN_BUZZER, active, BUZZER_ACTIVE_HIGH);
}

static void publishStatusNow() {
    mqttManager.publishHeartbeat(
        stateToString(currentState),
        currentLedLabel,
        buzzerState,
        detectedType.c_str(),
        wifiManager.rssi(),
        millis()
    );
    lastHeartbeatMs = millis();
}

static void enterState(SystemState nextState) {
    currentState = nextState;
    stateEnteredMs = millis();

    switch (nextState) {
        case SystemState::STANDBY:
            activeRequestId = "";
            detectedType = "";
            detectedLabel = "";
            detectedConfidence = 0.0f;
            setBuzzer(false);
            setTrafficLights(false, true, false);
            Serial.println("[FSM] -> STANDBY (Yellow LED ON, ready for button)");
            break;

        case SystemState::SCANNING:
            scanningYellowOn = true;
            lastBlinkToggleMs = stateEnteredMs;
            setBuzzer(false);
            setTrafficLights(false, true, false);
            Serial.printf("[FSM] -> SCANNING (Request ID: %s)\n", activeRequestId.c_str());
            break;

        case SystemState::WAITING_BIN:
            setBuzzer(false);
            setTrafficLights(false, true, false);
            Serial.printf("[FSM] -> WAITING_BIN (Detected: %s [%s], waiting IR sensor)\n",
                          detectedType.c_str(), detectedLabel.c_str());
            break;

        case SystemState::RESULT_OK:
            setBuzzer(true);
            setTrafficLights(false, false, true);
            Serial.println("[FSM] -> RESULT_OK (Green LED ON, Buzzer short double-beep)");
            break;

        case SystemState::RESULT_WRONG:
            setBuzzer(true);
            setTrafficLights(true, false, false);
            Serial.println("[FSM] -> RESULT_WRONG (Red LED ON, Buzzer ON!)");
            break;
    }

    publishStatusNow();
}

static void handleScanResult(const ScanResultMessage& msg) {
    bool isRemoteTrigger = msg.requestId.startsWith("dash_") || msg.requestId.startsWith("local_");

    if (currentState == SystemState::STANDBY && isRemoteTrigger &&
        msg.status == "ok" && (msg.category == "ORGANIK" || msg.category == "ANORGANIK")) {
        activeRequestId = msg.requestId;
        detectedType = msg.category;
        detectedLabel = msg.detectedLabel;
        detectedConfidence = msg.confidence;
        enterState(SystemState::WAITING_BIN);
        return;
    }

    if (currentState != SystemState::SCANNING) {
        Serial.printf("[MQTT] Ignoring scan result in state %s\n", stateToString(currentState));
        return;
    }

    if (!msg.requestId.isEmpty() && msg.requestId != activeRequestId) {
        Serial.printf("[MQTT] Mismatched request_id (got %s, expected %s)\n",
                      msg.requestId.c_str(), activeRequestId.c_str());
        return;
    }

    if (msg.status == "ok" && (msg.category == "ORGANIK" || msg.category == "ANORGANIK")) {
        detectedType = msg.category;
        detectedLabel = msg.detectedLabel;
        detectedConfidence = msg.confidence;
        enterState(SystemState::WAITING_BIN);
    } else {
        Serial.printf("[FSM] Scan failed or no trash recognized (status=%s, category=%s). Returning to STANDBY.\n",
                      msg.status.c_str(), msg.category.c_str());
        enterState(SystemState::STANDBY);
    }
}

static void handleDisposalDetected(const char* binUsed) {
    bool isMatch = (detectedType == binUsed);
    const char* complianceStatus = isMatch ? "SESUAI" : "TIDAK_SESUAI";

    Serial.printf("[DISPOSAL] Detected=%s | Bin=%s | Status=%s\n",
                  detectedType.c_str(), binUsed, complianceStatus);

    mqttManager.publishDisposalEvent(
        activeRequestId,
        detectedType,
        detectedLabel,
        detectedConfidence,
        binUsed,
        complianceStatus,
        millis()
    );

    enterState(isMatch ? SystemState::RESULT_OK : SystemState::RESULT_WRONG);
}

// ============================================================================
// Arduino Setup & Main Loop (Fully Non-Blocking)
// ============================================================================
void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println("\n=== Smart Trash Bin ESP32 Controller Starting ===");

    // Initialize outputs safely before entering standby
    pinMode(PIN_LED_RED, OUTPUT);
    pinMode(PIN_LED_YELLOW, OUTPUT);
    pinMode(PIN_LED_GREEN, OUTPUT);
    pinMode(PIN_BUZZER, OUTPUT);

    // Initialize debounced inputs
    pushButton.begin(PIN_PUSH_BUTTON, INPUT_PULLUP, BUTTON_ACTIVE_LOW, BUTTON_DEBOUNCE_MS);
    irOrganic.begin(PIN_IR_ORGANIC, INPUT_PULLUP, IR_ACTIVE_LOW, IR_DEBOUNCE_MS);
    irInorganic.begin(PIN_IR_INORGANIC, INPUT_PULLUP, IR_ACTIVE_LOW, IR_DEBOUNCE_MS);
    Serial.printf("[IR] Initial state -> ORGANIK(GPIO%d)=%s | ANORGANIK(GPIO%d)=%s\n",
                  PIN_IR_ORGANIC, irOrganic.isActive() ? "AKTIF" : "CLEAR",
                  PIN_IR_INORGANIC, irInorganic.isActive() ? "AKTIF" : "CLEAR");

    enterState(SystemState::STANDBY);

    // Configure networking callbacks
    mqttManager.begin();
    mqttManager.onConnected([]() {
        publishStatusNow();
    });
    mqttManager.onScanResult([](const ScanResultMessage& msg) {
        handleScanResult(msg);
    });

    wifiManager.onConnected([]() {
        mqttManager.notifyWifiConnected();
    });
    wifiManager.onDisconnected([]() {
        mqttManager.notifyWifiDisconnected();
    });
    wifiManager.begin(WIFI_SSID, WIFI_PASSWORD, WIFI_RECONNECT_MS);
}

void loop() {
    uint32_t now = millis();

    // Update network tasks & inputs
    wifiManager.loop();
    mqttManager.loop(wifiManager.isConnected());

    pushButton.update(now);
    irOrganic.update(now);
    irInorganic.update(now);

    if (irOrganic.justActivated()) {
        Serial.println("[IR] Sensor 1 ORGANIK (GPIO 18) -> AKTIF");
    } else if (irOrganic.justDeactivated()) {
        Serial.println("[IR] Sensor 1 ORGANIK (GPIO 18) -> CLEAR");
    }

    if (irInorganic.justActivated()) {
        Serial.println("[IR] Sensor 2 ANORGANIK (GPIO 19) -> AKTIF");
    } else if (irInorganic.justDeactivated()) {
        Serial.println("[IR] Sensor 2 ANORGANIK (GPIO 19) -> CLEAR");
    }

    // Refresh timestamp after network/MQTT callbacks so stateEnteredMs is never ahead of now
    now = millis();

    // State machine transitions
    switch (currentState) {
        case SystemState::STANDBY:
            if (pushButton.justActivated()) {
                if (!mqttManager.isConnected()) {
                    Serial.println("[FSM] Button pressed, but MQTT is disconnected. Ignoring.");
                    break;
                }
                scanSequence++;
                activeRequestId = String("req_") + String(now) + "_" + String(scanSequence);
                if (mqttManager.publishScanRequest(activeRequestId, now)) {
                    enterState(SystemState::SCANNING);
                } else {
                    Serial.println("[FSM] Failed to publish scan_request.");
                }
            }
            break;

        case SystemState::SCANNING:
            if (now - lastBlinkToggleMs >= BLINK_SCANNING_MS) {
                lastBlinkToggleMs = now;
                scanningYellowOn = !scanningYellowOn;
                setTrafficLights(false, scanningYellowOn, false);
            }
            if (now - stateEnteredMs >= SCAN_TIMEOUT_MS) {
                Serial.println("[FSM] Scan timeout waiting for Python YOLO response.");
                enterState(SystemState::STANDBY);
            }
            break;

        case SystemState::WAITING_BIN:
            if (irOrganic.justActivated()) {
                handleDisposalDetected("ORGANIK");
            } else if (irInorganic.justActivated()) {
                handleDisposalDetected("ANORGANIK");
            } else if (now - stateEnteredMs >= WAITING_BIN_TIMEOUT_MS) {
                Serial.println("[FSM] Disposal timeout waiting for IR sensor.");
                enterState(SystemState::STANDBY);
            }
            break;

        case SystemState::RESULT_OK: {
            uint32_t elapsed = now - stateEnteredMs;
            bool shouldBeep = (elapsed < BUZZER_OK_BEEP_MS) ||
                              (elapsed >= (BUZZER_OK_BEEP_MS + BUZZER_OK_GAP_MS) &&
                               elapsed < (2UL * BUZZER_OK_BEEP_MS + BUZZER_OK_GAP_MS));
            if (shouldBeep != buzzerState) {
                setBuzzer(shouldBeep);
            }
            if (elapsed >= RESULT_OK_DURATION_MS) {
                enterState(SystemState::STANDBY);
            }
            break;
        }

        case SystemState::RESULT_WRONG:
            if (now - stateEnteredMs >= RESULT_WRONG_DURATION_MS) {
                enterState(SystemState::STANDBY);
            }
            break;
    }

    // Periodic MQTT heartbeat
    if (mqttManager.isConnected() && (now - lastHeartbeatMs >= HEARTBEAT_INTERVAL_MS)) {
        publishStatusNow();
    }
}
