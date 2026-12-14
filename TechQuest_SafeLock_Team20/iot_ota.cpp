// iot_ota.cpp - Member 3 (IoT, Telemetry & OTA)
// - Official 5-field JSON schema (no undocumented keys)
// - Bounded FIFO ring buffer for offline security events (never replayed as live state)
// - Authorized maintenance-only ArduinoOTA (end() outside maintenance -> blocked while UNLOCKED)
// - Application Task Watchdog subscribed and fed on Core 0
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <PubSubClient.h>
#include <esp_task_wdt.h>
#include "iot_ota.h"
#include "config.h"
#if USE_HTTP_PUSH
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#endif

static WiFiClient    wifiClient;
static PubSubClient  mqtt(wifiClient);
static QueueHandle_t telemetryQueue = nullptr;
static TaskHandle_t  netTaskHandle  = nullptr;

static portMUX_TYPE  statusMux = portMUX_INITIALIZER_UNLOCKED;
static NetStatus     netStatus = {false, false, false, false, 0, 0, 0, 0, 0, 0, 0, "0.0.0.0"};
static bool          otaMaintRequested = false;

// Bounded FIFO ring buffer (overwrite-oldest) for offline security events (no PINs stored)
struct OfflineEvent {
  uint32_t seq;
  uint32_t uptimeMs;
  char     eventType[16];
  char     safeState[16];
  bool     tamper;
  uint8_t  failedAttempts;
  char     faultReason[20];
};
static OfflineEvent offlineRing[OFFLINE_BUF_CAPACITY];
static uint8_t      ringHead = 0; // next write slot
static uint8_t      ringUsed = 0;

static void recordOfflineEvent(const TelemetryPacket& p) {
  portENTER_CRITICAL(&statusMux);
  OfflineEvent& slot = offlineRing[ringHead];
  slot.seq            = p.eventSeq;
  slot.uptimeMs       = millis();
  slot.tamper         = p.tamper;
  slot.failedAttempts = p.failedAttempts;
  strncpy(slot.eventType,   p.eventType,   sizeof(slot.eventType) - 1);
  slot.eventType[sizeof(slot.eventType) - 1] = '\0';
  strncpy(slot.safeState,   p.safeState,   sizeof(slot.safeState) - 1);
  slot.safeState[sizeof(slot.safeState) - 1] = '\0';
  strncpy(slot.faultReason, p.faultReason, sizeof(slot.faultReason) - 1);
  slot.faultReason[sizeof(slot.faultReason) - 1] = '\0';

  ringHead = (ringHead + 1) % OFFLINE_BUF_CAPACITY;
  if (ringUsed < OFFLINE_BUF_CAPACITY) {
    ringUsed++;
  } else if (netStatus.offlineOverflows < 65535) {
    netStatus.offlineOverflows++;
  }
  if (netStatus.offlineTotal < 65535) netStatus.offlineTotal++;
  netStatus.offlineUsed = ringUsed;
  portEXIT_CRITICAL(&statusMux);
}

// Strict official 5-field JSON payload (topic belongs in MQTT publish, not JSON body)
static void buildOfficialJson(char* out, size_t n, const TelemetryPacket& p) {
  uint8_t fails   = (p.failedAttempts > MAX_ATTEMPTS) ? MAX_ATTEMPTS : p.failedAttempts;
  int     ambient = constrain(p.ambient, 0, 4095);
  int     servo   = (p.servoAngle >= 45) ? SERVO_UNLOCKED : SERVO_LOCKED;
  snprintf(out, n,
    "{\"safe_state\":\"%s\",\"tamper_alert\":%s,\"failed_attempts\":%u,"
    "\"ambient_sensor_value\":%d,\"servo_angle\":%d}",
    p.safeState, p.tamper ? "true" : "false", fails, ambient, servo);
}

#if USE_HTTP_PUSH
// ISRG Root X1 CA certificate (verified HTTPS for Railway portal)
static const char* ISRG_ROOT_X1_CA =
"-----BEGIN CERTIFICATE-----\n"
"MIIFazCCA1OgAwIBAgIRAIIQz7DSQONZRGPgu2OCiwAwDQYJKoZIhvcNAQELBQAw\n"
"TzELMAkGA1UEBhMCVVMxKTAnBgNVBAoTIEludGVybmV0IFNlY3VyaXR5IFJlc2Vh\n"
"cmNoIEdyb3VwMRUwEwYDVQQDEwxJU1JHIFJvb3QgWDEwHhcNMTUwNjA0MTEwNDM4\n"
"WhcNMzUwNjA0MTEwNDM4WjBPMQswCQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJu\n"
"ZXQgU2VjdXJpdHkgUmVzZWFyY2ggR3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBY\n"
"MTCCAiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBAK3oJHP0FDfzm54rVygc\n"
"h77ct984kIxuPOZXoHj3dcKi/vVqbvYATyjb3miGbESTtrFj/RQSa78f0uoxmyF+\n"
"0TM8ukj13Xnfs7j/EvEhmkvBioZxaUpmZmyPfjxwv60pIgbz5MDmgK7iS4+3mX6U\n"
"A5/TR5d8mUgjU+g4rk8Kb4Mu0UlXjIB0ttov0DiNewNwIRt18jA8+o+u3dpjq+sW\n"
"T8KOEUt+zwvo/7V3LvSye0rgTBIlDHCNAymg4VMk7BPZ7hm/ELNKjD+Jo2FR3qyH\n"
"B5T0Y3HsLuJvW5iB4YlcNHlsdu87kGJ55tukmi8mxdAQ4Q7e2RCOFvu396j3x+UC\n"
"B5iPNgiV5+I3lg02dZ77DnKxHZu8A/lJBdiB3QW0KtZB6awBdpUKD9jf1b0SHzUv\n"
"KBds0pjBqAlkd25HN7rOrFleaJ1/ctaJxQZBKT5ZPt0m9STJEadao0xAH0ahmbWn\n"
"OlFuhjuefXKnEgV4We0+UXgVCwOPjdAvBbI+e0ocS3MFEvzG6uBQE3xDk3SzynTn\n"
"jh8BCNAw1FtxNrQHusEwMFxIt4I7mKZ9YIqioymCzLq9gwQbooMDQaHWBfEbwrbw\n"
"qHyGO0aoSCqI3Haadr8faqU9GY/rOPNk3sgrDQoo//fb4hVC1CLQJ13hef4Y53CI\n"
"rU7m2Ys6xt0nUW7/vGT1M0NPAgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNV\n"
"HRMBAf8EBTADAQH/MB0GA1UdDgQWBBR5tFnme7bl5AFzgAiIyBpY9umbbjANBgkq\n"
"hkiG9w0BAQsFAAOCAgEAVR9YqbyyqFDQDLHYGmkgJykIrGF1XIpu+ILlaS/V9lZL\n"
"ubhzEFnTIZd+50xx+7LSYK05qAvqFyFWhfFQDlnrzuBZ6brJFe+GnY+EgPbk6ZGQ\n"
"3BebYhtF8GaV0nxvwuo77x/Py9auJ/GpsMiu/X1+mvoiBOv/2X/qkSsisRcOj/KK\n"
"NFtY2PwByVS5uCbMiogziUwthDyC3+6WVwW6LLv3xLfHTjuCvjHIInNzktHCgKQ5\n"
"ORAzI4JMPJ+GslWYHb4phowim57iaztXOoJwTdwJx4nLCgdNbOhdjsnvzqvHu7Ur\n"
"TkXWStAmzOVyyghqpZXjFaH3pO3JLF+l+/+sKAIuvtd7u+Nxe5AW0wdeRlN8NwdC\n"
"jNPElpzVmbUq4JUagEiuTDkHzsxHpFKVK7q4+63SM1N95R1NbdWhscdCb+ZAJzVc\n"
"oyi3B43njTOQ5yOf+1CceWxG1bQVs5ZufpsMljq4Ui0/1lvh+wjChP4kqKOJ2qxq\n"
"4RgqsahDYVvTH9w7jXbyLeiNdd8XM2w9U/t7y0Ff/9yi0GE44Za4rF2LN9d11TPA\n"
"mRGunUHBcnWEvgJBQl9nJEiU0Zsnvgc/ubhPgXRR4Xq37Z0j4r7g1SgEEzwxA57d\n"
"emyPxgcYxn/eR44/KJ4EBs+lVDR3veyJm+kXQ99b21/+jh5Xos1AnX5iItreGCc=\n"
"-----END CERTIFICATE-----\n";

static bool httpPush(const char* json) {
  esp_task_wdt_reset();
  WiFiClientSecure tls;
  tls.setCACert(ISRG_ROOT_X1_CA);
  HTTPClient http;
  http.setConnectTimeout(3000);
  http.setTimeout(3000);
  if (!http.begin(tls, HTTP_URL)) return false;
  http.addHeader("Content-Type", "application/json");
  int code = http.POST((uint8_t*)json, strlen(json));
  http.end();
  esp_task_wdt_reset();
  Serial.printf("[HTTP] POST -> %d\n", code);
  return (code >= 200 && code < 300);
}
#endif

static void configureOtaCallbacks() {
  ArduinoOTA.setHostname(OTA_HOSTNAME);
  ArduinoOTA.setPassword(OTA_PASSWORD);

  ArduinoOTA.onStart([]() {
    portENTER_CRITICAL(&statusMux);
    netStatus.otaFlashing = true;
    netStatus.otaPercent  = 0;
    portEXIT_CRITICAL(&statusMux);
    esp_task_wdt_reset();
    Serial.println("[OTA] Authorized flash starting (servo locked 0 deg)");
  });
  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    uint8_t pct = (total > 0) ? (uint8_t)((progress * 100U) / total) : 0;
    portENTER_CRITICAL(&statusMux);
    netStatus.otaPercent = pct;
    portEXIT_CRITICAL(&statusMux);
    esp_task_wdt_reset();
  });
  ArduinoOTA.onEnd([]() {
    portENTER_CRITICAL(&statusMux);
    netStatus.otaPercent = 100;
    portEXIT_CRITICAL(&statusMux);
    Serial.println("[OTA] Complete, rebooting into secure state...");
  });
  ArduinoOTA.onError([](ota_error_t err) {
    portENTER_CRITICAL(&statusMux);
    netStatus.otaFlashing = false;
    netStatus.otaPercent  = 0;
    portEXIT_CRITICAL(&statusMux);
    Serial.printf("[OTA] Error %u — safe remains locked\n", (unsigned)err);
  });
}

static void networkOtaTask(void*) {
  esp_task_wdt_add(NULL); // Register Core 0 network task with application Task Watchdog
  configureOtaCallbacks();

  uint32_t lastWifiTry   = 0;
  uint32_t wifiBackoffMs = 2000;
  uint32_t lastMqttTry   = 0;
  uint32_t mqttBackoffMs = 2000;
  uint32_t lastSendMs    = 0;
  uint32_t lastSentSeq   = 0;
  uint32_t lastLoggedSeq = 0;

  bool wasWifiUp         = false;
  bool everConnectedWifi = false;
  bool wasMqttUp         = false;
  bool everConnectedMqtt = false;
  bool otaRunningLoc     = false;

  char json[192];
  char clientId[48];
  snprintf(clientId, sizeof(clientId), "tq26-%s-%04X",
           TEAM_ID, (uint16_t)(ESP.getEfuseMac() & 0xFFFF));

  for (;;) {
    esp_task_wdt_reset();
    uint32_t now = millis();

    // 1. Non-blocking Wi-Fi management with exponential backoff
    bool curWifi = (WiFi.status() == WL_CONNECTED);
    if (curWifi) {
      wifiBackoffMs = 2000;
      if (!wasWifiUp) {
        String ip = WiFi.localIP().toString();
        portENTER_CRITICAL(&statusMux);
        if (everConnectedWifi && netStatus.wifiReconnects < 65535) netStatus.wifiReconnects++;
        strncpy(netStatus.ipStr, ip.c_str(), sizeof(netStatus.ipStr) - 1);
        netStatus.ipStr[sizeof(netStatus.ipStr) - 1] = '\0';
        portEXIT_CRITICAL(&statusMux);
        everConnectedWifi = true;
        Serial.printf("[WiFi] Connected | IP=%s\n", ip.c_str());
      }
    } else {
      if (wasWifiUp) Serial.println("[WiFi] Disconnected — local security continues");
      if ((now - lastWifiTry) >= wifiBackoffMs) {
        lastWifiTry = now;
        WiFi.disconnect(false, false);
        WiFi.begin(WIFI_SSID, WIFI_PASS);
        Serial.printf("[WiFi] Connecting to %s (backoff %lus)...\n",
                      WIFI_SSID, (unsigned long)(wifiBackoffMs / 1000));
        wifiBackoffMs = min<uint32_t>(wifiBackoffMs * 2, 15000);
      }
    }
    wasWifiUp = curWifi;

    // 2. Authorized Maintenance-Only ArduinoOTA lifecycle
    bool maintReq = false;
    bool flashing = false;
    portENTER_CRITICAL(&statusMux);
    maintReq = otaMaintRequested;
    flashing = netStatus.otaFlashing;
    netStatus.wifiUp = curWifi;
    netStatus.netStackHighWater = uxTaskGetStackHighWaterMark(NULL);
    portEXIT_CRITICAL(&statusMux);

    if (curWifi && maintReq) {
      if (!otaRunningLoc) {
        ArduinoOTA.begin();
        otaRunningLoc = true;
        portENTER_CRITICAL(&statusMux);
        netStatus.otaRunning = true;
        portEXIT_CRITICAL(&statusMux);
        Serial.printf("[OTA] Maintenance enabled: host=%s.local ip=%s\n",
                      OTA_HOSTNAME, WiFi.localIP().toString().c_str());
      }
      ArduinoOTA.handle();
    } else if (otaRunningLoc && !flashing) {
      ArduinoOTA.end();
      otaRunningLoc = false;
      portENTER_CRITICAL(&statusMux);
      netStatus.otaRunning = false;
      portEXIT_CRITICAL(&statusMux);
      Serial.println("[OTA] Maintenance disabled");
    }

    if (flashing) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }

    // 3. MQTT connection with exponential backoff
    if (curWifi && !mqtt.connected() && (now - lastMqttTry) >= mqttBackoffMs) {
      lastMqttTry = now;
      esp_task_wdt_reset();
      bool ok = mqtt.connect(clientId);
      esp_task_wdt_reset();
      Serial.printf("[MQTT] Connect %s -> %s\n", clientId, ok ? "OK" : "FAIL");
      mqttBackoffMs = ok ? 2000 : min<uint32_t>(mqttBackoffMs * 2, 15000);
      if (ok) {
        portENTER_CRITICAL(&statusMux);
        if (everConnectedMqtt && netStatus.mqttReconnects < 65535) netStatus.mqttReconnects++;
        portEXIT_CRITICAL(&statusMux);
        everConnectedMqtt = true;
      }
    }

    bool curMqtt = curWifi && mqtt.connected();
    portENTER_CRITICAL(&statusMux);
    netStatus.mqttUp = curMqtt;
    portEXIT_CRITICAL(&statusMux);

    if (curMqtt) {
      mqtt.loop();
      if (!wasMqttUp) {
        // Force immediate latest-state sync on reconnect (never replay stale UNLOCKED)
        lastSentSeq = 0;
        portENTER_CRITICAL(&statusMux);
        uint16_t offTot = netStatus.offlineTotal;
        portEXIT_CRITICAL(&statusMux);
        if (offTot > 0) {
          Serial.printf("[MQTT] Reconnected — syncing latest state (%u offline events preserved)\n",
                        (unsigned)offTot);
        }
      }
    } else if (wasMqttUp) {
      Serial.println("[MQTT] Disconnected");
    }
    wasMqttUp = curMqtt;

    // 4. Peek latest state from Core 1 Queue & publish official 5-field JSON
    TelemetryPacket pkt;
    if (xQueuePeek(telemetryQueue, &pkt, 0) == pdTRUE) {
      bool urgent      = (pkt.eventSeq != lastSentSeq);
      bool duePeriodic = (now - lastSendMs) >= TELEMETRY_MS;

      if (urgent || duePeriodic) {
        if (curMqtt) {
          buildOfficialJson(json, sizeof(json), pkt);
          if (mqtt.publish(MQTT_TOPIC, json)) {
            lastSendMs  = now;
            lastSentSeq = pkt.eventSeq;
          } else {
            Serial.println("[MQTT] Publish failed");
          }
        }
#if USE_HTTP_PUSH
        else if (curWifi) {
          buildOfficialJson(json, sizeof(json), pkt);
          if (httpPush(json)) {
            lastSendMs  = now;
            lastSentSeq = pkt.eventSeq;
          }
        }
#endif
        else if (urgent && pkt.eventSeq != lastLoggedSeq) {
          lastLoggedSeq = pkt.eventSeq;
          recordOfflineEvent(pkt);
        }
      }
    }

    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

bool iotOtaBegin(const TelemetryPacket& initialPacket) {
  telemetryQueue = xQueueCreate(1, sizeof(TelemetryPacket));
  if (telemetryQueue == nullptr) {
    Serial.println("[RTOS] FATAL: Failed to allocate telemetry queue");
    return false;
  }
  xQueueOverwrite(telemetryQueue, &initialPacket);

  WiFi.mode(WIFI_STA);
  WiFi.setHostname(OTA_HOSTNAME);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(256);
  mqtt.setSocketTimeout(3);

  BaseType_t ok = xTaskCreatePinnedToCore(networkOtaTask, "net_ota", 8192, nullptr, 1, &netTaskHandle, 0);
  if (ok != pdPASS) {
    Serial.println("[RTOS] FATAL: Failed to create Core 0 net_ota task");
    return false;
  }
  return true;
}

void iotOtaSendSnapshot(const TelemetryPacket& pkt) {
  if (telemetryQueue != nullptr) {
    xQueueOverwrite(telemetryQueue, &pkt);
  }
}

void iotOtaSetMaintenanceMode(bool enable) {
  portENTER_CRITICAL(&statusMux);
  otaMaintRequested = enable;
  portEXIT_CRITICAL(&statusMux);
}

void iotOtaGetStatus(NetStatus& out) {
  portENTER_CRITICAL(&statusMux);
  out = netStatus;
  portEXIT_CRITICAL(&statusMux);
}

void iotOtaDumpOfflineLog() {
  portENTER_CRITICAL(&statusMux);
  uint8_t count = ringUsed;
  uint8_t start = (ringHead + OFFLINE_BUF_CAPACITY - count) % OFFLINE_BUF_CAPACITY;
  OfflineEvent copy[OFFLINE_BUF_CAPACITY];
  for (uint8_t i = 0; i < count; i++) {
    copy[i] = offlineRing[(start + i) % OFFLINE_BUF_CAPACITY];
  }
  portEXIT_CRITICAL(&statusMux);

  Serial.printf("[OFFLINE LOG] %u/%u entries:\n", (unsigned)count, (unsigned)OFFLINE_BUF_CAPACITY);
  for (uint8_t i = 0; i < count; i++) {
    Serial.printf("  #%lu t=%lus ev=%s st=%s tamp=%d fails=%u fault=%s\n",
                  (unsigned long)copy[i].seq, (unsigned long)(copy[i].uptimeMs / 1000),
                  copy[i].eventType, copy[i].safeState, copy[i].tamper ? 1 : 0,
                  copy[i].failedAttempts, copy[i].faultReason);
  }
}
