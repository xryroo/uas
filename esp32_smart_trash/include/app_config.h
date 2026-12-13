#pragma once

#include <Arduino.h>

// ============================================================================
// Wi-Fi Configuration (Update with your local network credentials)
// ============================================================================
#define WIFI_SSID               "Kost Arie"
#define WIFI_PASSWORD           "anakpiak"
#define WIFI_RECONNECT_MS       5000UL

// ============================================================================
// MQTT Broker Configuration (Centralized local Mosquitto host & port)
// ============================================================================
#define MQTT_HOST               "broker.emqx.io"
#define MQTT_PORT               1883
#define MQTT_CLIENT_ID          "esp32_smart_trash_bin"
#define MQTT_USERNAME           ""      // Leave empty if broker allows anonymous
#define MQTT_PASSWORD           ""      // Leave empty if broker allows anonymous
#define MQTT_TOPIC_PREFIX       "smart_trash"
#define MQTT_RECONNECT_MS       5000UL
#define MQTT_KEEPALIVE_SEC      15

// ============================================================================
// MQTT Topics (Derived from MQTT_TOPIC_PREFIX)
// ============================================================================
#define TOPIC_AVAIL_ESP32       MQTT_TOPIC_PREFIX "/availability/esp32"
#define TOPIC_ESP32_STATUS      MQTT_TOPIC_PREFIX "/esp32/status"
#define TOPIC_SCAN_REQUEST      MQTT_TOPIC_PREFIX "/scan/request"
#define TOPIC_SCAN_RESULT       MQTT_TOPIC_PREFIX "/scan/result"
#define TOPIC_DISPOSAL_EVENT    MQTT_TOPIC_PREFIX "/disposal/event"

// ============================================================================
// Hardware Pinout (ESP32 DevKit 30/38-pin safe GPIOs)
// ============================================================================
#define PIN_IR_ORGANIC          18      // IR Obstacle Sensor 1 (Organik bin)
#define PIN_IR_INORGANIC        19      // IR Obstacle Sensor 2 (Anorganik bin)
#define PIN_PUSH_BUTTON         23      // Tactile Push Button (to GND, INPUT_PULLUP)

#define PIN_LED_RED             25      // Traffic Light Module - Red (R)
#define PIN_LED_YELLOW          26      // Traffic Light Module - Yellow (Y)
#define PIN_LED_GREEN           27      // Traffic Light Module - Green (G)

#define PIN_BUZZER              32      // Active Buzzer 5V signal pin

// ============================================================================
// Sensor & Actuator Polarity
// ============================================================================
// FC-51 & E18-D80NK modules typically pull output LOW when an obstacle is detected
#define IR_ACTIVE_LOW           true
#define BUTTON_ACTIVE_LOW       true
#define LED_ACTIVE_HIGH         true
#define BUZZER_ACTIVE_HIGH      true

// ============================================================================
// Timing & State Machine Intervals (milliseconds)
// ============================================================================
#define BUTTON_DEBOUNCE_MS      50UL
#define IR_DEBOUNCE_MS          20UL
#define HEARTBEAT_INTERVAL_MS   5000UL
#define SCAN_TIMEOUT_MS         15000UL // Max wait for Python YOLO response
#define WAITING_BIN_TIMEOUT_MS  5000UL  // Max wait (5s) for user to drop trash in bin
#define RESULT_OK_DURATION_MS   3000UL  // Green LED duration on match
#define RESULT_WRONG_DURATION_MS 3500UL // Red LED + continuous Buzzer duration on mismatch
#define BUZZER_OK_BEEP_MS       120UL   // Short beep length for matching disposal ("bip-bip")
#define BUZZER_OK_GAP_MS        100UL   // Pause between the 2 short confirmation beeps
#define BLINK_SCANNING_MS       250UL   // Yellow LED blink period while scanning
