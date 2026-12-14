// iot_ota.h - Member 3 (IoT, Telemetry & OTA)
// FreeRTOS Core 0 Task: Wi-Fi + HiveMQ MQTT + Authorized Maintenance ArduinoOTA + Offline Ring Buffer
// Official 5-field JSON schema; strict thread-safe cross-core synchronization via Queue + portMUX.
#pragma once
#include <Arduino.h>

struct TelemetryPacket {
  char     safeState[16];    // LOCKED | KEY_ENTRY | ANALOG_REQ | UNLOCKED | ACCESS_DENIED | TAMPER_ALARM
  char     eventType[16];    // e.g. BOOT, PIN, WRONG_PIN, UNLOCK, RELOCK, LOCKOUT, TAMPER, RECOVERY
  char     faultReason[20];  // Diagnostic fault reason (kept out of official 5-field JSON)
  bool     tamper;
  uint8_t  failedAttempts;   // 0..3
  int      ambient;          // 0..4095
  int      servoAngle;       // Commanded target: 0 or 90
  uint32_t eventSeq;         // Incremented on urgent events for guaranteed publish / offline log
};

struct NetStatus {
  bool     wifiUp;
  bool     mqttUp;
  bool     otaRunning;       // ArduinoOTA listener active (authorized maintenance only)
  bool     otaFlashing;      // Active flash write in progress
  uint8_t  otaPercent;
  uint16_t wifiReconnects;
  uint16_t mqttReconnects;
  uint16_t offlineTotal;     // Total security events recorded while disconnected
  uint8_t  offlineUsed;      // Current entries in ring buffer (0..OFFLINE_BUF_CAPACITY)
  uint16_t offlineOverflows; // Overwrite-oldest drops when buffer full
  uint32_t netStackHighWater;
  char     ipStr[16];
};

bool iotOtaBegin(const TelemetryPacket& initialPacket);
void iotOtaSendSnapshot(const TelemetryPacket& pkt);
void iotOtaSetMaintenanceMode(bool enable);
void iotOtaGetStatus(NetStatus& out);
void iotOtaDumpOfflineLog();
