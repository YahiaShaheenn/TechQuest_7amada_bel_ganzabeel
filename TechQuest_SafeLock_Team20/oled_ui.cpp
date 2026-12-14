// oled_ui.cpp - Member 3 (IoT & Local HMI)
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "oled_ui.h"
#include "config.h"

static Adafruit_SSD1306 oled(OLED_WIDTH, OLED_HEIGHT, &Wire, -1);

static uint32_t lastDrawMs    = 0;
static bool     wasOnline     = false;
static bool     forceRedraw   = true;

static UiScreen prevScreen    = (UiScreen)255;
static uint8_t  prevPin       = 255;
static uint8_t  prevAttempts  = 255;
static int      prevAmbient   = -9999;
static bool     prevAnalogOk  = false;
static int      prevServo     = -1;
static bool     prevWifi      = false;
static bool     prevMqtt      = false;
static uint32_t prevCountdown = 999999;
static uint8_t  prevOtaPct    = 255;
static char     prevFault[24] = "";
static char     prevIp[16]    = "";

static const char* titleFor(UiScreen s) {
  switch (s) {
    case UiScreen::LOCKED:           return "LOCKED";
    case UiScreen::PIN_ENTRY:        return "PIN ENTRY";
    case UiScreen::VERIFYING_SENSOR: return "SENSOR";
    case UiScreen::ACCESS_GRANTED:   return "UNLOCKED!";
    case UiScreen::WRONG_PIN:        return "WRONG PIN";
    case UiScreen::LOCKOUT:          return "LOCKOUT";
    case UiScreen::TAMPER_ALARM:     return "TAMPER!";
    case UiScreen::OTA_MAINT:        return "OTA MAINT";
    case UiScreen::OTA_UPDATE:       return "OTA FLASH";
  }
  return "SAFE";
}

void oledBegin() {
  wasOnline = oled.begin(SSD1306_SWITCHCAPVCC, ADDR_OLED);
  if (wasOnline) {
    oled.setTextColor(SSD1306_WHITE);
    oled.setTextWrap(false);
    oledShowStartup("Booting...");
  }
}

void oledShowStartup(const char* statusLine) {
  if (!wasOnline) return;
  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print(TEAM_NAME);
  oled.drawFastHLine(0, 10, OLED_WIDTH, SSD1306_WHITE);

  oled.setTextSize(2);
  oled.setCursor(4, 18);
  oled.print("SMART SAFE");

  oled.setTextSize(1);
  oled.setCursor(0, 42);
  oled.print("Team 20 | FreeRTOS+OTA");
  oled.setCursor(0, 54);
  oled.print(statusLine ? statusLine : "Starting...");
  oled.display();
  forceRedraw = true;
}

void oledUpdate(uint32_t now, const UiView& v, bool online) {
  if (!online) { wasOnline = false; return; }
  if (!wasOnline) {
    wasOnline = oled.begin(SSD1306_SWITCHCAPVCC, ADDR_OLED);
    if (!wasOnline) return;
    oled.setTextColor(SSD1306_WHITE);
    oled.setTextWrap(false);
    forceRedraw = true;
  }

  if ((now - lastDrawMs) < OLED_REFRESH_MS) return;
  lastDrawMs = now;

  const char* fTxt  = v.faultText ? v.faultText : "OK";
  const char* ipTxt = v.ipText    ? v.ipText    : "0.0.0.0";
  bool changed = forceRedraw ||
                 (v.screen != prevScreen) || (v.pinEntered != prevPin) ||
                 (v.failedAttempts != prevAttempts) || (abs(v.ambient - prevAmbient) >= 4) ||
                 (v.analogOk != prevAnalogOk) || (v.servoCmd != prevServo) ||
                 (v.wifiUp != prevWifi) || (v.mqttUp != prevMqtt) ||
                 (v.countdownS != prevCountdown) || (v.otaPercent != prevOtaPct) ||
                 (strncmp(prevFault, fTxt, sizeof(prevFault) - 1) != 0) ||
                 (strncmp(prevIp, ipTxt, sizeof(prevIp) - 1) != 0);
  if (!changed) return;

  oled.clearDisplay();

  // Permanent header: 7mada belganzabeel (18 chars = 108 px) + W (114) + M (122)
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print(TEAM_NAME);
  oled.setCursor(114, 0);
  oled.print(v.wifiUp ? "W" : "-");
  oled.setCursor(122, 0);
  oled.print(v.mqttUp ? "M" : "-");
  oled.drawFastHLine(0, 10, OLED_WIDTH, SSD1306_WHITE);

  // Main state title (max 9 chars * 12 px = 108 px <= 128 px)
  oled.setTextSize(2);
  oled.setCursor(0, 14);
  oled.print(titleFor(v.screen));

  // Middle region
  oled.setCursor(0, 34);
  if (v.screen == UiScreen::OTA_UPDATE) {
    oled.printf("%u%%", (unsigned)v.otaPercent);
  } else if (v.screen == UiScreen::OTA_MAINT) {
    oled.setTextSize(1);
    oled.printf("IP: %.16s", ipTxt);
    oled.setCursor(0, 44);
    oled.printf("Key=Exit  T:%lus", (unsigned long)v.countdownS);
  } else if (v.screen == UiScreen::TAMPER_ALARM) {
    // Surprise B: keypad buttons ignored during mandatory 30s lockout -> show countdown
    if (v.countdownS > 0) oled.printf("LOCK %lus", (unsigned long)v.countdownS);
    else                  oled.print("FIX WIRE!");
  } else if (v.screen == UiScreen::LOCKED || v.screen == UiScreen::PIN_ENTRY) {
    for (uint8_t i = 0; i < PIN_LEN; i++) oled.print(i < v.pinEntered ? "* " : "_ ");
  } else if (v.screen == UiScreen::VERIFYING_SENSOR) {
    oled.setTextSize(1);
    oled.printf("LDR: %4d  %s", v.ambient, v.analogOk ? "PASS" : "WAIT");
    oled.setCursor(0, 44);
    oled.print("Trigger light now");
  } else if (v.countdownS > 0) {
    oled.printf("%lus", (unsigned long)v.countdownS);
  } else if (v.screen == UiScreen::WRONG_PIN) {
    oled.setTextSize(1);
    oled.printf("Attempts: %u/%u", v.failedAttempts, MAX_ATTEMPTS);
  }

  // Footer
  oled.setTextSize(1);
  oled.setCursor(0, 55);
  if (v.screen == UiScreen::TAMPER_ALARM) {
    oled.printf("! %.19s", fTxt);
  } else if (v.screen == UiScreen::ACCESS_GRANTED && strcmp(fTxt, "NVS RECOVERED") == 0) {
    oled.print("NVS POWER-CUT OK!");
  } else if (v.screen == UiScreen::OTA_MAINT || v.screen == UiScreen::OTA_UPDATE) {
    oled.print("SAFE LOCKED (0 deg)");
  } else {
    oled.printf("F:%u/%u ADC:%4d S:%d", v.failedAttempts, MAX_ATTEMPTS, v.ambient, v.servoCmd);
  }

  oled.display();

  forceRedraw   = false;
  prevScreen    = v.screen;
  prevPin       = v.pinEntered;
  prevAttempts  = v.failedAttempts;
  prevAmbient   = v.ambient;
  prevAnalogOk  = v.analogOk;
  prevServo     = v.servoCmd;
  prevWifi      = v.wifiUp;
  prevMqtt      = v.mqttUp;
  prevCountdown = v.countdownS;
  prevOtaPct    = v.otaPercent;
  strncpy(prevFault, fTxt, sizeof(prevFault) - 1);
  prevFault[sizeof(prevFault) - 1] = '\0';
  strncpy(prevIp, ipTxt, sizeof(prevIp) - 1);
  prevIp[sizeof(prevIp) - 1] = '\0';
}
