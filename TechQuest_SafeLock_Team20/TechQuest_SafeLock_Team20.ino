// TechQuest_SafeLock_Team20.ino - TechQuest 2026 Smart IoT Multi-Factor Safe Lock
// Team:  7mada belganzabeel (Team 20)
// Board: FireBeetle 2 ESP32-E V1.0 (ESP32-WROOM-32E) | Display: 0.96" SSD1306 I2C OLED
//
// FreeRTOS Dual-Core Architecture:
//   - Core 1 (security_fsm, priority 2, TWDT monitored): FSM, buttons, shared I2C watchdog
//     (OLED + MPU6050), ADC1 dual-path, SG90 servo, passive buzzer, RGB LED, OLED HMI,
//     Hour 4 Surprise A & B (Preferences.h NVS power-loss recovery & 30 s anti-bypass TAMPER_ALARM).
//   - Core 0 (net_ota, priority 1, TWDT monitored): Wi-Fi backoff, HiveMQ MQTT (5-field JSON),
//     offline event ring buffer, authorized maintenance-only ArduinoOTA, optional HTTPS.
#include <Wire.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include "config.h"
#include "buttons.h"
#include "sensors.h"
#include "actuators.h"
#include "oled_ui.h"
#include "iot_ota.h"
#include "surprise.h"

enum class SafeState : uint8_t {
  LOCKED,
  PIN_ENTRY,
  SENSOR_CHECK,
  UNLOCKED,
  LOCKOUT,
  TAMPER_ALARM
};

static SafeState    state              = SafeState::LOCKED;
static uint32_t     stateSinceMs       = 0;
static uint32_t     lastActivityMs     = 0;
static uint32_t     wrongPinUntilMs    = 0;
static bool         wrongPinActive     = false;

static bool         otaMaintActive     = false;
static uint32_t     otaMaintSinceMs    = 0;
static uint32_t     sensorCheckSeq     = 0;

static uint8_t      entered[PIN_LEN];
static uint8_t      enteredLen         = 0;

static uint8_t      failedAttempts     = 0;
static bool         tamperLatched      = false;
static FaultCode    latchedFault       = FaultCode::NONE;
static uint32_t     bootCount          = 0;
static uint32_t     eventSeq           = 0;
static uint32_t     lastFaultLatUs     = 0;

static TaskHandle_t securityTaskHandle = nullptr;

// ---------------------------------------------------------------- helpers
static const char* stateName(SafeState s) {
  switch (s) {
    case SafeState::LOCKED:       return "LOCKED";
    case SafeState::PIN_ENTRY:    return "PIN_ENTRY";
    case SafeState::SENSOR_CHECK: return "SENSOR_CHECK";
    case SafeState::UNLOCKED:     return "UNLOCKED";
    case SafeState::LOCKOUT:      return "LOCKOUT";
    case SafeState::TAMPER_ALARM: return "TAMPER_ALARM";
  }
  return "UNKNOWN";
}

static const char* portalState(SafeState s) {
  if (s == SafeState::LOCKED && wrongPinActive) return "ACCESS_DENIED";
  switch (s) {
    case SafeState::LOCKED:       return "LOCKED";
    case SafeState::PIN_ENTRY:    return "KEY_ENTRY";
    case SafeState::SENSOR_CHECK: return "ANALOG_REQ";
    case SafeState::UNLOCKED:     return "UNLOCKED";
    case SafeState::LOCKOUT:      return "TAMPER_ALARM";
    case SafeState::TAMPER_ALARM: return "TAMPER_ALARM";
  }
  return "LOCKED";
}

static const char* resetReasonStr(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:  return "POWERON";
    case ESP_RST_SW:       return "SW_RESET";
    case ESP_RST_PANIC:    return "PANIC";
    case ESP_RST_INT_WDT:  return "INT_WDT";
    case ESP_RST_TASK_WDT: return "TASK_WDT";
    case ESP_RST_BROWNOUT: return "BROWNOUT";
    default:               return "OTHER";
  }
}

static void clearPin() {
  memset(entered, 0, sizeof(entered));
  enteredLen = 0;
}

static bool appendPin(uint8_t digit) {
  if (digit >= NUM_BTNS || enteredLen >= PIN_LEN) return false;
  entered[enteredLen++] = digit;
  return true;
}

static bool pinEquals(const uint8_t target[PIN_LEN]) {
  if (enteredLen != PIN_LEN) return false;
  for (uint8_t i = 0; i < PIN_LEN; i++) {
    if (entered[i] != target[i]) return false;
  }
  return true;
}

static const char* currentFaultStr() {
  if (state == SafeState::UNLOCKED && surpriseWasUnlockedRecovered()) {
    return "NVS RECOVERED";
  }
  if (state == SafeState::TAMPER_ALARM) {
    FaultCode live = activeFaultCode();
    return (live != FaultCode::NONE) ? faultCodeToStr(live) : faultCodeToStr(latchedFault);
  }
  return faultReason();
}

static TelemetryPacket makePacket(bool urgent, const char* evType) {
  if (urgent) eventSeq++;
  TelemetryPacket pkt;
  strncpy(pkt.safeState,   portalState(state), sizeof(pkt.safeState) - 1);
  pkt.safeState[sizeof(pkt.safeState) - 1] = '\0';
  strncpy(pkt.eventType,   evType ? evType : "TICK", sizeof(pkt.eventType) - 1);
  pkt.eventType[sizeof(pkt.eventType) - 1] = '\0';
  strncpy(pkt.faultReason, currentFaultStr(), sizeof(pkt.faultReason) - 1);
  pkt.faultReason[sizeof(pkt.faultReason) - 1] = '\0';
  pkt.tamper         = (state == SafeState::TAMPER_ALARM);
  pkt.failedAttempts = failedAttempts;
  pkt.ambient        = ambientValue();
  pkt.servoAngle     = servoTargetAngle(); // Official 0 or 90 commanded target
  pkt.eventSeq       = eventSeq;
  return pkt;
}

static void exitMaintenanceMode() {
  if (otaMaintActive) {
    otaMaintActive = false;
    iotOtaSetMaintenanceMode(false);
    Serial.println("[OTA] Exited maintenance mode");
  }
}

static void enter(SafeState next, uint32_t now, const char* evType) {
  Serial.printf("[FSM] %s -> %s (%s)\n", stateName(state), stateName(next), evType ? evType : "");
  if (next != SafeState::LOCKED) exitMaintenanceMode();

  state          = next;
  stateSinceMs   = now;
  lastActivityMs = now;

  switch (next) {
    case SafeState::LOCKED:
      clearPin();
      tamperLatched = false;
      latchedFault  = FaultCode::NONE;
      surpriseClearRecoveryBanner();
      servoMoveTo(SERVO_LOCKED);
      buzzAlarm(false);
      surprisePersist("LOCKED", failedAttempts, false, FaultCode::NONE);
      break;

    case SafeState::PIN_ENTRY:
      clearPin();
      wrongPinActive = false;
      break;

    case SafeState::SENSOR_CHECK:
      clearPin();
      wrongPinActive = false;
      sensorCheckSeq = sensorsSampleSeq(); // Require fresh ADC1 sample after PIN passes
      buzz(Tone::PIN_OK);
      break;

    case SafeState::UNLOCKED:
      clearPin();
      wrongPinActive = false;
      tamperLatched  = false;
      failedAttempts = 0;
      servoMoveTo(SERVO_UNLOCKED);         // Command 90 deg (including NVS power-cut restore)
      buzzAlarm(false);
      buzz(Tone::SUCCESS);
      // Surprise Challenge A: persist UNLOCKED state in NVS immediately
      surprisePersist("UNLOCKED", 0, false, FaultCode::NONE);
      break;

    case SafeState::LOCKOUT:
    case SafeState::TAMPER_ALARM:
      state = SafeState::TAMPER_ALARM;
      clearPin();
      wrongPinActive = false;
      tamperLatched  = true;
      servoSlamLocked();                   // Fail-secure 0 deg immediately
      buzzAlarm(true);                     // Pulsed alternating siren tones
      if (latchedFault == FaultCode::NONE) {
        FaultCode live = activeFaultCode();
        latchedFault = (live != FaultCode::NONE) ? live : FaultCode::PERSISTED_TAMPER;
      }
      // Surprise Challenge B: persist TAMPER_ALARM + tamper_alert=true in NVS (anti-bypass)
      surprisePersist("TAMPER_ALARM", failedAttempts, true, latchedFault);
      if (lastFaultDetectUs() != 0) {
        lastFaultLatUs = micros() - lastFaultDetectUs();
        Serial.printf("[FAULT] %s | lock latency=%lu us\n",
                      faultCodeToStr(latchedFault), (unsigned long)lastFaultLatUs);
      }
      break;
  }

  iotOtaSendSnapshot(makePacket(true, evType));
}

static void recordFailure(uint32_t now, const char* evType) {
  if (failedAttempts < MAX_ATTEMPTS) failedAttempts++;
  Serial.printf("[AUTH] failed attempt %u/%u\n", failedAttempts, MAX_ATTEMPTS);

  if (failedAttempts >= MAX_ATTEMPTS) {
    // Surprise Challenge B: 3 failed attempts trigger mandatory 30 s TAMPER_ALARM lockout
    latchedFault = FaultCode::BRUTE_FORCE_3X;
    enter(SafeState::TAMPER_ALARM, now, "BRUTE_FORCE_3X");
  } else {
    wrongPinActive  = true;
    wrongPinUntilMs = now + WRONG_PIN_BANNER_MS;
    enter(SafeState::LOCKED, now, evType); // Persists failed_attempts & publishes ACCESS_DENIED
    buzz(Tone::FAIL);                      // Played after enter(LOCKED) so never cancelled
  }
}

static uint32_t remainingSec(uint32_t now, uint32_t startMs, uint32_t durMs) {
  uint32_t elapsed = now - startMs;
  if (elapsed >= durMs) return 0;
  return (durMs - elapsed + 999) / 1000;
}

static UiScreen currentUiScreen(const NetStatus& ns) {
  if (ns.otaFlashing) return UiScreen::OTA_UPDATE;
  if (otaMaintActive) return UiScreen::OTA_MAINT;
  switch (state) {
    case SafeState::LOCKED:       return wrongPinActive ? UiScreen::WRONG_PIN : UiScreen::LOCKED;
    case SafeState::PIN_ENTRY:    return UiScreen::PIN_ENTRY;
    case SafeState::SENSOR_CHECK: return UiScreen::VERIFYING_SENSOR;
    case SafeState::UNLOCKED:     return UiScreen::ACCESS_GRANTED;
    case SafeState::LOCKOUT:
    case SafeState::TAMPER_ALARM: return UiScreen::TAMPER_ALARM;
  }
  return UiScreen::LOCKED;
}

static void configureTaskWatchdog() {
  esp_task_wdt_config_t cfg = {
    .timeout_ms     = WDT_TIMEOUT_MS,
    .idle_core_mask = (1 << 0) | (1 << 1),
    .trigger_panic  = true
  };
  esp_err_t err = esp_task_wdt_reconfigure(&cfg);
  if (err == ESP_ERR_INVALID_STATE) err = esp_task_wdt_init(&cfg);
  Serial.printf("[WDT] Configured %lus (%s)\n",
                (unsigned long)(WDT_TIMEOUT_MS / 1000),
                err == ESP_OK ? "OK" : "WARN");
}

// ---------------------------------------------------------------- Core 1 FreeRTOS Task
static void securityTask(void*) {
  esp_task_wdt_add(NULL);

  uint32_t lastSnapMs = 0;
  uint32_t lastDiagMs = 0;

  for (;;) {
    esp_task_wdt_reset();
    uint32_t now = millis();

    NetStatus ns;
    iotOtaGetStatus(ns);

    // 1. Active OTA flash write (maintenance mode only, servo locked at 0 deg)
    if (ns.otaFlashing) {
      servoSlamLocked();
      buzzAlarm(false);
      rgbSet(RgbColor::PURPLE);
      UiView otaView = {
        UiScreen::OTA_UPDATE, 0, failedAttempts, ambientValue(), false,
        servoTargetAngle(), "OTA", ns.ipStr, ns.wifiUp, ns.mqttUp, 0, ns.otaPercent
      };
      oledUpdate(now, otaView, oledOnline());
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }

    sensorsUpdate(now);
    int key = buttonsPoll(now);
    actuatorsUpdate(now);

    // 2. Global tamper priority (wire cut / I2C NACK / ADC fault / >1.85g shock / tilt)
    if ((wireFault() || motionDetected()) && state != SafeState::TAMPER_ALARM) {
      latchedFault = activeFaultCode();
      enter(SafeState::TAMPER_ALARM, now, "TAMPER");
    }

    // 3. Expire WRONG_PIN banner & restore live portal state to LOCKED
    if (wrongPinActive && (int32_t)(now - wrongPinUntilMs) >= 0) {
      wrongPinActive = false;
      iotOtaSendSnapshot(makePacket(true, "LOCKED"));
    }

    // 4. Authorized OTA Maintenance Mode (from healthy LOCKED via ADMIN_CODE)
    if (otaMaintActive) {
      servoSlamLocked();
      if (key >= 0 || (now - otaMaintSinceMs) >= OTA_MAINT_TIMEOUT_MS) {
        exitMaintenanceMode();
        buzz(Tone::CLICK);
      }
    } else {
      // 5. Security FSM
      switch (state) {
        case SafeState::LOCKED:
          if (key >= 0) {
            enter(SafeState::PIN_ENTRY, now, "KEY_ENTRY");
            appendPin((uint8_t)key);
            buzz(Tone::CLICK);
          }
          break;

        case SafeState::PIN_ENTRY:
          if (key >= 0 && appendPin((uint8_t)key)) {
            lastActivityMs = now;
            buzz(Tone::CLICK);
          }
          if (enteredLen >= PIN_LEN) {
            if (pinEquals(PIN_CODE)) {
              enter(SafeState::SENSOR_CHECK, now, "PIN_OK");
            } else if (pinEquals(ADMIN_CODE) && !wireFault() && !tamperLatched && failedAttempts < MAX_ATTEMPTS) {
              clearPin();
              servoSlamLocked();
              enter(SafeState::LOCKED, now, "OTA_MAINT");
              otaMaintActive  = true;
              otaMaintSinceMs = now;
              iotOtaSetMaintenanceMode(true);
              buzz(Tone::PIN_OK);
              Serial.println("[OTA] Authorized maintenance mode entered");
            } else {
              recordFailure(now, "WRONG_PIN");
            }
          } else if ((now - lastActivityMs) >= PIN_TIMEOUT_MS) {
            enter(SafeState::LOCKED, now, "PIN_TIMEOUT");
          }
          break;

        case SafeState::SENSOR_CHECK:
          if (sensorsSampleSeq() != sensorCheckSeq && analogPass()) {
            enter(SafeState::UNLOCKED, now, "UNLOCK");
          } else if ((now - stateSinceMs) >= SENSOR_TIMEOUT_MS) {
            recordFailure(now, "SENSOR_TIMEOUT");
          }
          break;

        case SafeState::UNLOCKED:
          if (key >= 0) {
            enter(SafeState::LOCKED, now, "MANUAL_RELOCK");
          } else if ((now - stateSinceMs) >= AUTO_RELOCK_MS) {
            enter(SafeState::LOCKED, now, "AUTO_RELOCK");
          }
          break;

        case SafeState::LOCKOUT:
        case SafeState::TAMPER_ALARM:
          // Surprise Challenge B:
          // - Immediately locked at 0 deg, alternating siren active, ALL keypad buttons IGNORED
          // - Mandatory 30-second lockout; auto-clears only after 30 s AND all wires are healthy
          (void)key;
          if ((now - stateSinceMs) >= TAMPER_LOCKOUT_MS && !wireFault()) {
            Serial.println("[TAMPER] 30 s lockout complete & sensors healthy -> LOCKED");
            sensorsClearMotion();
            failedAttempts = 0;
            enter(SafeState::LOCKED, now, "TAMPER_EXPIRED");
          }
          break;
      }

      surpriseUpdate(now);
    }

    // 6. Update OLED HMI & RGB LED module
    uint32_t cd = 0;
    if (otaMaintActive)                        cd = remainingSec(now, otaMaintSinceMs, OTA_MAINT_TIMEOUT_MS);
    else if (state == SafeState::TAMPER_ALARM) cd = remainingSec(now, stateSinceMs, TAMPER_LOCKOUT_MS);
    else if (state == SafeState::UNLOCKED)     cd = remainingSec(now, stateSinceMs, AUTO_RELOCK_MS);

    UiScreen uiScr = currentUiScreen(ns);
    UiView view = {
      uiScr, enteredLen, failedAttempts, ambientValue(), analogPass(),
      servoTargetAngle(), currentFaultStr(), ns.ipStr, ns.wifiUp, ns.mqttUp, cd, ns.otaPercent
    };
    oledUpdate(now, view, oledOnline());
    digitalWrite(PIN_LED, state == SafeState::UNLOCKED ? HIGH : LOW);

    switch (uiScr) {
      case UiScreen::LOCKED:
      case UiScreen::PIN_ENTRY:        rgbSet(RgbColor::BLUE);      break;
      case UiScreen::VERIFYING_SENSOR: rgbSet(RgbColor::YELLOW);    break;
      case UiScreen::ACCESS_GRANTED:   rgbSet(RgbColor::GREEN);     break;
      case UiScreen::WRONG_PIN:
      case UiScreen::LOCKOUT:          rgbSet(RgbColor::RED);       break;
      case UiScreen::TAMPER_ALARM:     rgbSet(RgbColor::RED_BLINK); break;
      case UiScreen::OTA_MAINT:
      case UiScreen::OTA_UPDATE:       rgbSet(RgbColor::PURPLE);    break;
    }

    // 7. Periodic snapshot refresh to Core 0
    if ((now - lastSnapMs) >= 250) {
      lastSnapMs = now;
      iotOtaSendSnapshot(makePacket(false, "TICK"));
    }

    // 8. Concise Serial diagnostics (every 10 s; never prints PINs or passwords)
    if ((now - lastDiagMs) >= DIAG_HEARTBEAT_MS) {
      lastDiagMs = now;
      uint32_t secHw = uxTaskGetStackHighWaterMark(NULL);
      Serial.printf(
        "[DIAG] boot=%lu up=%lus heap=%lu stk=%lu/%lu st=%s fails=%u/%u adc=%d/%d oled=%s mpu=%s "
        "wifi=%d(rc=%u) mqtt=%d(rc=%u) off=%u(buf=%u/%u,ovf=%u) fault=%s lat=%luus ota=%s\n",
        (unsigned long)bootCount, (unsigned long)(now / 1000), (unsigned long)ESP.getFreeHeap(),
        (unsigned long)secHw, (unsigned long)ns.netStackHighWater,
        stateName(state), failedAttempts, MAX_ATTEMPTS,
        ambientRawValue(), ambientValue(), oledOnline() ? "OK" : "ERR", mpuOnline() ? "OK" : "ERR",
        ns.wifiUp ? 1 : 0, (unsigned)ns.wifiReconnects, ns.mqttUp ? 1 : 0, (unsigned)ns.mqttReconnects,
        (unsigned)ns.offlineTotal, (unsigned)ns.offlineUsed, (unsigned)OFFLINE_BUF_CAPACITY,
        (unsigned)ns.offlineOverflows, currentFaultStr(), (unsigned long)lastFaultLatUs,
        ns.otaFlashing ? "FLASH" : (ns.otaRunning ? "MAINT" : "OFF"));
    }

    vTaskDelay(pdMS_TO_TICKS(5)); // 200 Hz non-blocking tick
  }
}

// ---------------------------------------------------------------- setup & loop
void setup() {
  Serial.begin(115200);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);

  // 1. Safe initial servo lock (0 deg) while hardware & NVS initialize
  actuatorsBegin();
  Serial.printf("\n[BOOT] %s (Team %s) | reset=%s\n",
                TEAM_NAME, TEAM_NUMBER, resetReasonStr(esp_reset_reason()));

  // 2. Configure application Task Watchdog (10 s)
  configureTaskWatchdog();

  // 3. Shared I2C bus (25 ms bounded timeout) + OLED + Buttons
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(I2C_CLOCK_HZ);
  Wire.setTimeOut(I2C_TIMEOUT_MS);
  oledBegin();
  buttonsBegin();

  // 4. Hour 4 Surprise A & B: Load persisted NVS state (safe_state, failed_attempts, tamper_alert)
  PersistedVaultState saved;
  surpriseBegin(saved);
  failedAttempts = saved.failedAttempts;
  bootCount      = saved.bootCount;

  // 5. Startup sensor self-test
  bool selfTestOk = sensorsBegin();
  oledShowStartup(selfTestOk ? "Self-test OK" : "Sensor fault!");

  // 6. Restore exact NVS state BEFORE starting Core 0 network task
  uint32_t now = millis();
  if (saved.tamperAlert || strcmp(saved.safeState, "TAMPER_ALARM") == 0 ||
      failedAttempts >= MAX_ATTEMPTS || wireFault()) {
    // Surprise B Anti-Bypass: immediately restore TAMPER_ALARM (30 s lockout, servo 0 deg)
    latchedFault = wireFault() ? activeFaultCode() : saved.faultCode;
    enter(SafeState::TAMPER_ALARM, now, "NVS_TAMPER_RESTORE");
  } else if (strcmp(saved.safeState, "UNLOCKED") == 0) {
    // Surprise A Power-Loss Recovery: automatically restore UNLOCKED (servo 90 deg, OLED UNLOCKED!)
    enter(SafeState::UNLOCKED, now, "NVS_UNLOCKED_RECOVERY");
  } else {
    enter(SafeState::LOCKED, now, "BOOT_OK");
  }

  // 7. Launch FreeRTOS Tasks: Core 0 (Wi-Fi/MQTT/OTA) and Core 1 (Security FSM)
  if (!iotOtaBegin(makePacket(false, "BOOT"))) {
    Serial.println("[BOOT] Network task failed — local security active");
  }

  BaseType_t ok = xTaskCreatePinnedToCore(
      securityTask, "security_fsm", 8192, nullptr, 2, &securityTaskHandle, 1);
  if (ok != pdPASS) {
    Serial.println("[BOOT] FATAL: Failed to create security_fsm task — holding fail-secure lock");
    servoSlamLocked();
  }
}

void loop() {
  vTaskDelay(pdMS_TO_TICKS(1000));
}
