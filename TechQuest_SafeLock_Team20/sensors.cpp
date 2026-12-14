// sensors.cpp - Member 2 (Hardware & Faults)
// Non-blocking runtime recalibration, stale-data detection, smoothed tilt + raw shock/gyro,
// shared I2C watchdog for OLED (0x3C) + MPU6050 (0x68), dual-path ADC1 supervision.
#include <Wire.h>
#include <math.h>
#include "sensors.h"
#include "config.h"

static uint32_t  lastPollMs     = 0;
static uint32_t  sampleSeq      = 0;
static uint8_t   oledMissCount  = 0;
static uint8_t   mpuMissCount   = 0;
static bool      oledOk         = false;
static bool      mpuOk          = false;
static bool      mpuInvalidData = false;
static bool      adcOk          = true;

static int       adcRaw         = 0;
static int       adcFiltered    = 0;
static bool      passLatch      = false;

static bool      motionLatched  = false;
static FaultCode motionCode     = FaultCode::NONE;
static uint8_t   motionConfirm  = 0;
static uint32_t  faultDetectUs  = 0;

// Baseline gravity vector (g), EMA-smoothed accel for slow tilt, gyro bias (deg/s)
static float baseAx = 0.0f, baseAy = 0.0f, baseAz = 1.0f, baseMag = 1.0f;
static float filtAx = 0.0f, filtAy = 0.0f, filtAz = 1.0f;
static float biasGx = 0.0f, biasGy = 0.0f, biasGz = 0.0f;

// Stale/frozen MPU6050 detection
static int16_t prevRaw[6] = {0, 0, 0, 0, 0, 0};
static uint8_t staleCount = 0;

// Non-blocking runtime baseline re-calibration after authorized recovery
static bool    recalActive = false;
static uint8_t recalCount  = 0;
static float   recalSumA[3] = {0, 0, 0};
static float   recalSumG[3] = {0, 0, 0};

static bool i2cProbe(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

static bool mpuWriteReg(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(ADDR_MPU);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

static bool mpuConfigure() {
  if (!mpuWriteReg(0x6B, 0x00)) return false; // Wake up
  if (!mpuWriteReg(0x1A, 0x03)) return false; // DLPF ~44 Hz
  if (!mpuWriteReg(0x1B, 0x00)) return false; // Gyro +/-250 deg/s
  if (!mpuWriteReg(0x1C, 0x00)) return false; // Accel +/-2 g
  return true;
}

static bool mpuReadAll(float &ax, float &ay, float &az,
                       float &gx, float &gy, float &gz,
                       int16_t rawOut[6]) {
  Wire.beginTransmission(ADDR_MPU);
  Wire.write(0x3B);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)ADDR_MPU, 14) != 14) return false;

  rawOut[0] = (int16_t)((Wire.read() << 8) | Wire.read());
  rawOut[1] = (int16_t)((Wire.read() << 8) | Wire.read());
  rawOut[2] = (int16_t)((Wire.read() << 8) | Wire.read());
  (void)Wire.read(); (void)Wire.read();
  rawOut[3] = (int16_t)((Wire.read() << 8) | Wire.read());
  rawOut[4] = (int16_t)((Wire.read() << 8) | Wire.read());
  rawOut[5] = (int16_t)((Wire.read() << 8) | Wire.read());

  if ((rawOut[0] == 0 && rawOut[1] == 0 && rawOut[2] == 0) ||
      (rawOut[0] == -1 && rawOut[1] == -1 && rawOut[2] == -1)) {
    return false;
  }

  ax = rawOut[0] / 16384.0f; ay = rawOut[1] / 16384.0f; az = rawOut[2] / 16384.0f;
  gx = rawOut[3] / 131.0f;   gy = rawOut[4] / 131.0f;   gz = rawOut[5] / 131.0f;
  return true;
}

static bool mpuCalibrateStartup() {
  float sumAx = 0, sumAy = 0, sumAz = 0;
  float sumGx = 0, sumGy = 0, sumGz = 0;
  uint8_t valid = 0;
  int16_t raw[6];

  for (uint8_t i = 0; i < 16; i++) {
    float ax, ay, az, gx, gy, gz;
    if (mpuReadAll(ax, ay, az, gx, gy, gz, raw)) {
      sumAx += ax; sumAy += ay; sumAz += az;
      sumGx += gx; sumGy += gy; sumGz += gz;
      valid++;
    }
    vTaskDelay(pdMS_TO_TICKS(5)); // Setup only
  }
  if (valid < 8) return false;

  baseAx = filtAx = sumAx / valid;
  baseAy = filtAy = sumAy / valid;
  baseAz = filtAz = sumAz / valid;
  baseMag = sqrtf(baseAx * baseAx + baseAy * baseAy + baseAz * baseAz);
  if (baseMag < 0.2f) baseMag = 1.0f;

  biasGx = sumGx / valid;
  biasGy = sumGy / valid;
  biasGz = sumGz / valid;
  return true;
}

bool sensorsBegin() {
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_ANALOG, ADC_11db);

  adcRaw      = analogRead(PIN_ANALOG);
  adcFiltered = adcRaw;
  adcOk       = (adcRaw >= ADC_FAULT_LOW && adcRaw <= ADC_FAULT_HIGH);
  passLatch   = adcOk && (adcFiltered > ANALOG_ON);

  oledOk = i2cProbe(ADDR_OLED);
  Serial.printf("[SELF-TEST] OLED(0x%02X): %s\n", ADDR_OLED, oledOk ? "OK" : "MISSING");

  mpuOk = i2cProbe(ADDR_MPU);
  if (mpuOk) {
    Wire.beginTransmission(ADDR_MPU);
    Wire.write(0x75);
    if (Wire.endTransmission(false) == 0 && Wire.requestFrom((int)ADDR_MPU, 1) == 1) {
      Serial.printf("[SELF-TEST] MPU6050(0x%02X): OK (WHO_AM_I=0x%02X)\n", ADDR_MPU, Wire.read());
    }
    if (mpuConfigure()) {
      vTaskDelay(pdMS_TO_TICKS(30));
      if (!mpuCalibrateStartup()) { mpuInvalidData = true; mpuOk = false; }
    } else {
      mpuOk = false;
    }
  } else {
    Serial.printf("[SELF-TEST] MPU6050(0x%02X): MISSING\n", ADDR_MPU);
  }

  Serial.printf("[SELF-TEST] ADC1(GPIO%u): raw=%d (%s)\n", PIN_ANALOG, adcRaw, adcOk ? "OK" : "FAULT");
  return oledOk && mpuOk && adcOk;
}

void sensorsUpdate(uint32_t now) {
  if ((now - lastPollMs) < FAULT_POLL_MS) return;
  lastPollMs = now;
  sampleSeq++;

  bool prevWireFault = wireFault();

  // 1. ADC1 Dual-Path: Raw for instant line fault, EMA for stable hysteresis
  adcRaw = analogRead(PIN_ANALOG);
  adcOk  = (adcRaw >= ADC_FAULT_LOW && adcRaw <= ADC_FAULT_HIGH);
  if (adcOk) {
    adcFiltered = (adcFiltered * 3 + adcRaw) / 4;
    if (!passLatch && adcFiltered > ANALOG_ON)  passLatch = true;
    if ( passLatch && adcFiltered < ANALOG_OFF) passLatch = false;
  } else {
    passLatch = false;
  }

  // 2. OLED I2C Wire-Cut Watchdog
  if (i2cProbe(ADDR_OLED)) {
    oledMissCount = 0;
    oledOk        = true;
  } else {
    if (oledMissCount < 250) oledMissCount++;
    if (oledMissCount >= I2C_FAIL_LIMIT) oledOk = false;
  }

  // 3. MPU6050 I2C Watchdog + Stale-Data Check + 6-Axis Motion Tamper
  bool ack = i2cProbe(ADDR_MPU);
  float ax = 0, ay = 0, az = 0, gx = 0, gy = 0, gz = 0;
  int16_t raw[6] = {0, 0, 0, 0, 0, 0};
  bool readOk = ack && mpuReadAll(ax, ay, az, gx, gy, gz, raw);

  if (readOk) {
    // Check if all 6 raw registers are bit-for-bit frozen
    bool identical = true;
    for (int i = 0; i < 6; i++) {
      if (raw[i] != prevRaw[i]) identical = false;
      prevRaw[i] = raw[i];
    }
    if (identical) {
      if (staleCount < 250) staleCount++;
      if (staleCount >= MPU_STALE_LIMIT) readOk = false;
    } else {
      staleCount = 0;
    }
  }

  if (readOk) {
    bool wasDown   = !mpuOk;
    mpuMissCount   = 0;
    mpuInvalidData = false;
    mpuOk          = true;
    if (wasDown) mpuConfigure();

    // Non-blocking runtime baseline re-calibration after authorized recovery
    if (recalActive) {
      recalSumA[0] += ax; recalSumA[1] += ay; recalSumA[2] += az;
      recalSumG[0] += gx; recalSumG[1] += gy; recalSumG[2] += gz;
      if (++recalCount >= 8) {
        baseAx = filtAx = recalSumA[0] / 8.0f;
        baseAy = filtAy = recalSumA[1] / 8.0f;
        baseAz = filtAz = recalSumA[2] / 8.0f;
        baseMag = sqrtf(baseAx * baseAx + baseAy * baseAy + baseAz * baseAz);
        if (baseMag < 0.2f) baseMag = 1.0f;
        biasGx = recalSumG[0] / 8.0f;
        biasGy = recalSumG[1] / 8.0f;
        biasGz = recalSumG[2] / 8.0f;
        recalActive = false;
      }
      return;
    }

    // Surprise B: sharp shock (|a| > 1.85 g instant), slow tilt (> 30 deg), or sharp gyro
    float aMag = sqrtf(ax * ax + ay * ay + az * az);

    filtAx = 0.7f * filtAx + 0.3f * ax;
    filtAy = 0.7f * filtAy + 0.3f * ay;
    filtAz = 0.7f * filtAz + 0.3f * az;
    float fMag = sqrtf(filtAx * filtAx + filtAy * filtAy + filtAz * filtAz);

    float tiltDeg = 0.0f;
    if (fMag > 0.2f && baseMag > 0.2f) {
      float cosT = constrain((filtAx * baseAx + filtAy * baseAy + filtAz * baseAz) / (fMag * baseMag), -1.0f, 1.0f);
      tiltDeg = acosf(cosT) * (180.0f / (float)M_PI);
    }

    float gxc = gx - biasGx, gyc = gy - biasGy, gzc = gz - biasGz;
    float gMag = sqrtf(gxc * gxc + gyc * gyc + gzc * gzc);

    if (aMag > MOTION_SHOCK_TOTAL_G) {
      if (!motionLatched) {
        motionLatched = true;
        motionCode    = FaultCode::MOTION_SHOCK;
        faultDetectUs = micros();
      }
    } else if (tiltDeg > MOTION_TILT_DEG || gMag > MOTION_GYRO_DPS) {
      FaultCode f = (tiltDeg > MOTION_TILT_DEG) ? FaultCode::MOTION_TILT : FaultCode::MOTION_GYRO;
      motionConfirm++;
      if (motionConfirm >= MOTION_CONFIRM_COUNT) {
        if (!motionLatched) {
          motionLatched = true;
          motionCode    = f;
          faultDetectUs = micros();
        }
      }
    } else {
      motionConfirm = 0;
    }
  } else {
    if (mpuMissCount < 250) mpuMissCount++;
    if (mpuMissCount >= I2C_FAIL_LIMIT) {
      mpuOk          = false;
      mpuInvalidData = ack;
    }
  }

  if (!prevWireFault && wireFault()) faultDetectUs = micros();
}

bool     wireFault()         { return !oledOk || !mpuOk || !adcOk; }
bool     motionDetected()    { return motionLatched; }
bool     oledOnline()        { return oledOk; }
bool     mpuOnline()         { return mpuOk; }
int      ambientValue()      { return adcFiltered; }
int      ambientRawValue()   { return adcRaw; }
bool     analogPass()        { return passLatch && adcOk; }
uint32_t sensorsSampleSeq()  { return sampleSeq; }
uint32_t lastFaultDetectUs() { return faultDetectUs; }

void sensorsClearMotion() {
  motionLatched = false;
  motionCode    = FaultCode::NONE;
  motionConfirm = 0;
  staleCount    = 0;
  // Schedule non-blocking 8-sample baseline re-anchor (no delay() in security task)
  recalActive   = mpuOk;
  recalCount    = 0;
  recalSumA[0] = recalSumA[1] = recalSumA[2] = 0.0f;
  recalSumG[0] = recalSumG[1] = recalSumG[2] = 0.0f;
}

FaultCode activeFaultCode() {
  if (!mpuOk)        return mpuInvalidData ? FaultCode::MPU_INVALID_DATA : FaultCode::MPU_I2C_CUT;
  if (!oledOk)       return FaultCode::OLED_I2C_CUT;
  if (!adcOk)        return (adcRaw < ADC_FAULT_LOW) ? FaultCode::ADC_LINE_LOW : FaultCode::ADC_LINE_HIGH;
  if (motionLatched) return motionCode;
  return FaultCode::NONE;
}

const char* faultCodeToStr(FaultCode c) {
  switch (c) {
    case FaultCode::NONE:             return "OK";
    case FaultCode::OLED_I2C_CUT:     return "OLED I2C CUT";
    case FaultCode::MPU_I2C_CUT:      return "MPU I2C CUT";
    case FaultCode::MPU_INVALID_DATA: return "MPU BAD DATA";
    case FaultCode::ADC_LINE_LOW:     return "ADC WIRE CUT";
    case FaultCode::ADC_LINE_HIGH:    return "ADC VCC SHORT";
    case FaultCode::MOTION_SHOCK:     return "SHOCK >1.85G";
    case FaultCode::MOTION_TILT:      return "TILT TAMPER";
    case FaultCode::MOTION_GYRO:      return "GYRO TAMPER";
    case FaultCode::BRUTE_FORCE_3X:   return "3X BRUTE FORCE";
    case FaultCode::PERSISTED_TAMPER: return "NVS TAMPER LOCK";
  }
  return "FAULT";
}

const char* faultReason() { return faultCodeToStr(activeFaultCode()); }
