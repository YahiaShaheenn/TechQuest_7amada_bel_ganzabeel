// surprise.h - Hour 4 Surprise Challenge A & B
// Challenge A: Mid-Operation USB Power-Cut & NVS Flash Recovery (Preferences.h)
//              Persists safe_state, failed_attempts, and tamper_alert; restores UNLOCKED (90 deg) on reboot.
// Challenge B: 3x Brute-Force Lockout, >1.85g Shock/Tilt, Wire-Cut 30s TAMPER_ALARM
//              & Anti-Bypass NVS Persistence (restores TAMPER_ALARM on power cut).
#pragma once
#include <Arduino.h>
#include "sensors.h"

struct PersistedVaultState {
  char      safeState[16];    // "LOCKED" | "UNLOCKED" | "TAMPER_ALARM"
  uint8_t   failedAttempts;   // 0..MAX_ATTEMPTS
  bool      tamperAlert;      // true if TAMPER_ALARM active
  FaultCode faultCode;        // specific fault reason
  uint32_t  bootCount;
  bool      nvsReady;
};

void surpriseBegin(PersistedVaultState& outLoaded);
void surprisePersist(const char* safeState, uint8_t failedAttempts, bool tamperAlert, FaultCode faultCode);
void surpriseUpdate(uint32_t now);
bool surpriseWasUnlockedRecovered();
bool surpriseWasTamperRecovered();
void surpriseClearRecoveryBanner();
