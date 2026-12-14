// config.h - Central Configuration for TechQuest 2026 Smart IoT Multi-Factor Safe Lock
// Board:   FireBeetle 2 ESP32-E V1.0 (ESP32-WROOM-32E)
// Display: 0.96" I2C OLED (SSD1306, 128x64, addr 0x3C)
// Team:    7mada belganzabeel (Team 20)
#pragma once
#include <Arduino.h>

// ----------------------------- TEAM & NETWORK -----------------------------
#define TEAM_NAME      "7mada belganzabeel"
#define TEAM_ID        "team-20"
#define TEAM_NUMBER    "20"

#define WIFI_SSID      "Giza-Creativa"
#define WIFI_PASS      "Cer@@cce$$44"

#define MQTT_HOST      "broker.hivemq.com"
#define MQTT_PORT      1883                 // Official public competition broker (unencrypted)
#define MQTT_TOPIC     "techquest2026/smartsafe/team-20/status"

// ArduinoOTA (authorized maintenance mode only — never active while unlocked)
#define OTA_HOSTNAME   "smartsafe-team20"
#define OTA_PASSWORD   "team20ota"

// Optional Channel B (HTTPS Fallback): keep 0 unless lab firewall blocks TCP port 1883
#define USE_HTTP_PUSH  0
#define HTTP_URL       "https://techquest-portal-production.up.railway.app/api/telemetry/20"

// ----------------------------- PIN MAP (FireBeetle 2 ESP32-E V1.0) --------
// Shared I2C Bus: 0.96" SSD1306 OLED (0x3C) + MPU6050 (0x68)
constexpr uint8_t PIN_SDA      = 21;        // FireBeetle SDA
constexpr uint8_t PIN_SCL      = 22;        // FireBeetle SCL

// 3 Pushbuttons (diagonal legs to GND, internal INPUT_PULLUP)
constexpr uint8_t NUM_BTNS = 3;
constexpr uint8_t BTN_PINS[NUM_BTNS] = {16, 17, 13};   // FireBeetle D11, D10, D7

// Analog Environmental Factor (ADC1 only — ADC2 conflicts with Wi-Fi)
constexpr uint8_t PIN_ANALOG   = 34;        // FireBeetle A2 (ADC1_CH6, input-only)

// Actuators & Indicators
constexpr uint8_t PIN_SERVO    = 18;        // FireBeetle SCK  (LEDC Timer 0; 5V rail + 470 uF cap)
constexpr uint8_t PIN_BUZZER   = 19;        // FireBeetle MISO (LEDC Timer 1; 3-pin passive buzzer)
constexpr uint8_t PIN_LED      = 2;         // FireBeetle D9   (Onboard LED)

// 4-Pin RGB LED Module (R, G, B + GND or VCC)
constexpr uint8_t PIN_RGB_R    = 25;        // FireBeetle D2
constexpr uint8_t PIN_RGB_G    = 26;        // FireBeetle D3
constexpr uint8_t PIN_RGB_B    = 27;        // FireBeetle D4
#define RGB_COMMON_ANODE       0            // 0 = Common Cathode (4th pin -> GND), 1 = Common Anode (4th pin -> 3.3V)

// ----------------------------- I2C DEVICES --------------------------------
constexpr uint8_t  ADDR_OLED      = 0x3C;
constexpr uint8_t  ADDR_MPU       = 0x68;   // AD0 -> GND
constexpr uint16_t OLED_WIDTH     = 128;
constexpr uint16_t OLED_HEIGHT    = 64;
constexpr uint32_t I2C_CLOCK_HZ   = 400000;
constexpr uint16_t I2C_TIMEOUT_MS = 25;     // Bounded per-transaction timeout (<= 250 ms worst-case cut)

// ----------------------------- AUTHENTICATION -----------------------------
// Button indices: 0 = B1 (GPIO16), 1 = B2 (GPIO17), 2 = B3 (GPIO13)
constexpr uint8_t PIN_LEN = 4;
constexpr uint8_t PIN_CODE[PIN_LEN]   = {0, 1, 2, 0};  // Unlock PIN: 1-2-3-1
constexpr uint8_t ADMIN_CODE[PIN_LEN] = {2, 0, 2, 1};  // Admin Code: 3-1-3-2 (tamper clear & OTA maint)
constexpr uint8_t MAX_ATTEMPTS        = 3;

// Analog Factor Hysteresis (preserve calibrated values; tune via [DIAG] on bench)
constexpr int ANALOG_ON      = 2500;        // Upper threshold (exceed to pass Factor 2)
constexpr int ANALOG_OFF     = 2200;        // Lower threshold (drop below to clear Factor 2)
// Official Line Supervision Bounds (evaluated on raw ADC1 before filtering)
constexpr int ADC_FAULT_LOW  = 10;          // Wire cut (with 100k pull-down) or short to GND
constexpr int ADC_FAULT_HIGH = 4085;        // Short to 3.3V rail

// ----------------------------- SERVO (SG90) -------------------------------
constexpr int      SERVO_LOCKED   = 0;
constexpr int      SERVO_UNLOCKED = 90;
constexpr uint32_t SERVO_STEP_MS  = 8;      // Smooth 1 deg / 8 ms (~720 ms sweep, prevents brownout)

// ----------------------------- TIMING & RELIABILITY (ms) ------------------
constexpr uint32_t DEBOUNCE_MS          = 35;
constexpr uint32_t FAULT_POLL_MS        = 60;     // 2 misses x (60+50 ms) + 25 ms <= ~250 ms (< 500 ms)
constexpr uint8_t  I2C_FAIL_LIMIT       = 2;
constexpr uint32_t PIN_TIMEOUT_MS       = 10000;
constexpr uint32_t SENSOR_TIMEOUT_MS    = 10000;
constexpr uint32_t AUTO_RELOCK_MS       = 30000;  // 30 s open window (supports Jury USB power-cut test)
constexpr uint32_t TAMPER_LOCKOUT_MS    = 30000;  // Mandatory 30 s TAMPER_ALARM lockout (Surprise B)
constexpr uint32_t WRONG_PIN_BANNER_MS  = 1500;
constexpr uint32_t OLED_REFRESH_MS      = 150;
constexpr uint32_t TELEMETRY_MS         = 3000;   // Official 3-5 s periodic heartbeat
constexpr uint32_t DIAG_HEARTBEAT_MS    = 10000;
constexpr uint32_t OTA_MAINT_TIMEOUT_MS = 120000; // Auto-exit maintenance mode after 2 min idle
constexpr uint32_t WDT_TIMEOUT_MS       = 10000;  // Application Task Watchdog (> 3 s network timeout)
constexpr uint8_t  OFFLINE_BUF_CAPACITY = 16;     // Bounded offline event ring buffer

// ----------------------------- MOTION TAMPER (MPU6050) --------------------
// Surprise Challenge B: sharp shock/tilt (> 1.85g total accel on MPU6050)
constexpr float   MOTION_SHOCK_TOTAL_G = 1.85f;   // Official Surprise B shock threshold (|a| > 1.85 g)
constexpr float   MOTION_TILT_DEG      = 30.0f;   // Slow orientation tilt from baseline in degrees
constexpr float   MOTION_GYRO_DPS      = 120.0f;  // Sharp angular rotation in deg/s
constexpr uint8_t MOTION_CONFIRM_COUNT = 2;       // Consecutive polls for tilt/gyro (shock >1.85g is instant)
constexpr uint8_t MPU_STALE_LIMIT      = 25;      // ~1.5 s identical 6-axis data -> invalid sensor
