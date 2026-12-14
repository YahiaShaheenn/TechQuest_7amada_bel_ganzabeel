// surprise.cpp - Hour 4 Surprise Challenge A & B Implementation (Preferences.h NVS Persistence)
// Only writes NVS keys when values actually change to minimize flash wear.
#include <Preferences.h>
#include "surprise.h"
#include "config.h"

static Preferences prefs;
static bool        nvsOk              = false;
static bool        unlockedRecovered  = false;
static bool        tamperRecovered    = false;

// Last-written cache to avoid redundant NVS flash writes
static char        cachedState[16]    = "";
static uint8_t     cachedFails        = 255;
static bool        cachedTamper       = false;
static uint8_t     cachedFault        = 255;
static bool        cacheValid         = false;

void surpriseBegin(PersistedVaultState& out) {
  strncpy(out.safeState, "LOCKED", sizeof(out.safeState) - 1);
  out.safeState[sizeof(out.safeState) - 1] = '\0';
  out.failedAttempts = 0;
  out.tamperAlert    = false;
  out.faultCode      = FaultCode::NONE;
  out.bootCount      = 0;
  out.nvsReady       = false;

  nvsOk = prefs.begin("safelock20", false);
  out.nvsReady = nvsOk;
  if (!nvsOk) {
    Serial.println("[SURPRISE-NVS] ERROR: Preferences.begin() failed — using fail-secure defaults");
    return;
  }

  String savedState  = prefs.getString("safe_state", "LOCKED");
  uint8_t savedFails = min<uint8_t>(prefs.getUChar("failed_attempts", 0), MAX_ATTEMPTS);
  bool savedTamper   = prefs.getBool("tamper_alert", false);
  uint8_t savedCode  = prefs.getUChar("fault_code", (uint8_t)FaultCode::NONE);
  uint32_t boots     = prefs.getUInt("boots", 0) + 1;
  prefs.putUInt("boots", boots);

  strncpy(out.safeState, savedState.c_str(), sizeof(out.safeState) - 1);
  out.safeState[sizeof(out.safeState) - 1] = '\0';
  out.failedAttempts = savedFails;
  out.tamperAlert    = savedTamper;
  out.faultCode      = (FaultCode)savedCode;
  out.bootCount      = boots;

  // Prime write-cache with loaded values
  strncpy(cachedState, out.safeState, sizeof(cachedState) - 1);
  cachedState[sizeof(cachedState) - 1] = '\0';
  cachedFails  = savedFails;
  cachedTamper = savedTamper;
  cachedFault  = savedCode;
  cacheValid   = true;

  // Detect Challenge A (UNLOCKED power-cut recovery) or Challenge B (TAMPER_ALARM anti-bypass)
  if (savedTamper || strcmp(out.safeState, "TAMPER_ALARM") == 0 || savedFails >= MAX_ATTEMPTS) {
    tamperRecovered = true;
    if (out.faultCode == FaultCode::NONE) out.faultCode = FaultCode::PERSISTED_TAMPER;
    Serial.printf("[SURPRISE-B] Anti-bypass NVS restore: TAMPER_ALARM (fails=%u, fault=%s, boot #%lu)\n",
                  savedFails, faultCodeToStr(out.faultCode), (unsigned long)boots);
  } else if (strcmp(out.safeState, "UNLOCKED") == 0) {
    unlockedRecovered = true;
    Serial.printf("[SURPRISE-A] Power-loss NVS restore: UNLOCKED (servo->90 deg, boot #%lu)\n",
                  (unsigned long)boots);
  } else {
    Serial.printf("[SURPRISE-NVS] Boot #%lu | state=%s | fails=%u/%u | tamper=false\n",
                  (unsigned long)boots, out.safeState, savedFails, MAX_ATTEMPTS);
  }
}

void surprisePersist(const char* safeState, uint8_t failedAttempts, bool tamperAlert, FaultCode faultCode) {
  if (!nvsOk || !safeState) return;

  uint8_t clampedFails = min<uint8_t>(failedAttempts, MAX_ATTEMPTS);
  uint8_t fCode        = (uint8_t)faultCode;

  if (!cacheValid || strncmp(cachedState, safeState, sizeof(cachedState) - 1) != 0) {
    if (prefs.putString("safe_state", safeState) == 0) {
      Serial.println("[SURPRISE-NVS] ERROR writing safe_state");
    } else {
      strncpy(cachedState, safeState, sizeof(cachedState) - 1);
      cachedState[sizeof(cachedState) - 1] = '\0';
    }
  }
  if (!cacheValid || cachedFails != clampedFails) {
    if (prefs.putUChar("failed_attempts", clampedFails) == 0) {
      Serial.println("[SURPRISE-NVS] ERROR writing failed_attempts");
    } else {
      cachedFails = clampedFails;
    }
  }
  if (!cacheValid || cachedTamper != tamperAlert) {
    if (prefs.putBool("tamper_alert", tamperAlert) == 0) {
      Serial.println("[SURPRISE-NVS] ERROR writing tamper_alert");
    } else {
      cachedTamper = tamperAlert;
    }
  }
  if (!cacheValid || cachedFault != fCode) {
    prefs.putUChar("fault_code", fCode);
    cachedFault = fCode;
  }
  cacheValid = true;
}

void surpriseUpdate(uint32_t now) {
  (void)now;
}

bool surpriseWasUnlockedRecovered() { return unlockedRecovered; }
bool surpriseWasTamperRecovered()   { return tamperRecovered; }
void surpriseClearRecoveryBanner()  { unlockedRecovered = false; tamperRecovered = false; }
