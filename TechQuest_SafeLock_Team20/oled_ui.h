// oled_ui.h - Member 3 (IoT & Local HMI)
// 0.96" SSD1306 128x64 I2C OLED display with permanent team header & auto-reconnect
#pragma once
#include <Arduino.h>

enum class UiScreen : uint8_t {
  LOCKED,
  PIN_ENTRY,
  VERIFYING_SENSOR,
  ACCESS_GRANTED,
  WRONG_PIN,
  LOCKOUT,
  TAMPER_ALARM,
  OTA_MAINT,
  OTA_UPDATE
};

struct UiView {
  UiScreen    screen;
  uint8_t     pinEntered;
  uint8_t     failedAttempts;
  int         ambient;
  bool        analogOk;
  int         servoCmd;
  const char* faultText;
  const char* ipText;
  bool        wifiUp;
  bool        mqttUp;
  uint32_t    countdownS;
  uint8_t     otaPercent;
};

void oledBegin();
void oledShowStartup(const char* statusLine);
void oledUpdate(uint32_t now, const UiView& v, bool online);
