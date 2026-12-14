// sensors.h - Member 2 (Hardware & Faults)
// Live wire-cut watchdog (OLED 0x3C + MPU6050 0x68 I2C + ADC1 GPIO34) & MPU6050 motion tamper
#pragma once
#include <Arduino.h>

enum class FaultCode : uint8_t {
  NONE = 0,
  OLED_I2C_CUT,
  MPU_I2C_CUT,
  MPU_INVALID_DATA,
  ADC_LINE_LOW,
  ADC_LINE_HIGH,
  MOTION_SHOCK,
  MOTION_TILT,
  MOTION_GYRO,
  BRUTE_FORCE_3X,
  PERSISTED_TAMPER
};

bool        sensorsBegin();              // startup self-test & baseline calibration
void        sensorsUpdate(uint32_t now); // non-blocking periodic watchdog & sensing

bool        wireFault();
bool        motionDetected();
void        sensorsClearMotion();        // non-blocking motion clear + baseline re-anchor
FaultCode   activeFaultCode();
const char* faultCodeToStr(FaultCode c);
const char* faultReason();

int         ambientValue();              // EMA-filtered ADC1 value (auth & telemetry)
int         ambientRawValue();           // Raw ADC1 value (instant line supervision)
bool        analogPass();                // Hysteresis-filtered Factor 2 status
bool        oledOnline();
bool        mpuOnline();
uint32_t    sensorsSampleSeq();          // Increments every poll (prevents stale Factor 2 unlock)
uint32_t    lastFaultDetectUs();
