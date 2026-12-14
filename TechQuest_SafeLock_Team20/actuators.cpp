// actuators.cpp - Member 2 (Hardware & Faults)
// LEDC Timer 0 = SG90 Servo (GPIO 18), LEDC Timer 1 = Passive Buzzer (GPIO 19)
// Digital RGB LED Module = GPIO 25 (R), GPIO 26 (G), GPIO 27 (B)
#include <ESP32Servo.h>
#include "actuators.h"
#include "config.h"

static Servo    servo;
static ESP32PWM buzzer;
static int      curAngle    = SERVO_LOCKED;
static int      targetAngle = SERVO_LOCKED;
static uint32_t lastStepMs  = 0;

struct Note { uint16_t freq; uint16_t ms; };
static const Note* seq       = nullptr;
static uint8_t     seqLen    = 0;
static uint8_t     seqIdx    = 0;
static uint32_t    noteStart = 0;
static bool        alarmOn   = false;

static RgbColor rgbMode      = RgbColor::OFF;
static uint32_t lastBlinkMs  = 0;
static bool     blinkOn      = false;

static const Note T_CLICK[]   = {{2200, 35}};
static const Note T_PIN_OK[]  = {{1800, 70}, {0, 30}, {2400, 90}};
static const Note T_SUCCESS[] = {{1500, 90}, {0, 30}, {2000, 90}, {0, 30}, {2600, 160}};
static const Note T_FAIL[]    = {{420, 220}, {0, 60}, {300, 320}};
static const Note T_LOCKOUT[] = {{320, 250}, {0, 80}, {260, 450}};
static const Note T_FAULT[]   = {{2600, 150}, {900, 150}};

static void writeRgbPins(bool r, bool g, bool b) {
#if RGB_COMMON_ANODE
  digitalWrite(PIN_RGB_R, r ? LOW : HIGH);
  digitalWrite(PIN_RGB_G, g ? LOW : HIGH);
  digitalWrite(PIN_RGB_B, b ? LOW : HIGH);
#else
  digitalWrite(PIN_RGB_R, r ? HIGH : LOW);
  digitalWrite(PIN_RGB_G, g ? HIGH : LOW);
  digitalWrite(PIN_RGB_B, b ? HIGH : LOW);
#endif
}

static void applyRgb(RgbColor c) {
  switch (c) {
    case RgbColor::OFF:       writeRgbPins(false, false, false); break;
    case RgbColor::BLUE:      writeRgbPins(false, false, true);  break;
    case RgbColor::YELLOW:    writeRgbPins(true,  true,  false); break;
    case RgbColor::GREEN:     writeRgbPins(false, true,  false); break;
    case RgbColor::RED:       writeRgbPins(true,  false, false); break;
    case RgbColor::RED_BLINK: writeRgbPins(blinkOn, false, false); break;
    case RgbColor::PURPLE:    writeRgbPins(true,  false, true);  break;
  }
}

static void setFreq(uint16_t f) {
  if (f == 0) buzzer.write(0);
  else        buzzer.writeTone(f);
}

static void startSeq(const Note* s, uint8_t len) {
  seq = s; seqLen = len; seqIdx = 0; noteStart = millis();
  setFreq(seq[0].freq);
}

void actuatorsBegin() {
  ESP32PWM::allocateTimer(0);
  ESP32PWM::allocateTimer(1);

  servo.setPeriodHertz(50);
  servo.attach(PIN_SERVO, 500, 2400);
  curAngle = targetAngle = SERVO_LOCKED;
  servo.write(SERVO_LOCKED);    // Fail-secure 0 deg immediately on boot

  buzzer.attachPin(PIN_BUZZER, 2000, 10);
  buzzer.write(0);

  pinMode(PIN_RGB_R, OUTPUT);
  pinMode(PIN_RGB_G, OUTPUT);
  pinMode(PIN_RGB_B, OUTPUT);
  rgbSet(RgbColor::BLUE);
}

void actuatorsUpdate(uint32_t now) {
  if (curAngle != targetAngle && (now - lastStepMs) >= SERVO_STEP_MS) {
    lastStepMs = now;
    curAngle += (targetAngle > curAngle) ? 1 : -1;
    servo.write(curAngle);
  }
  if (seq && (now - noteStart) >= seq[seqIdx].ms) {
    noteStart = now;
    if (++seqIdx >= seqLen) {
      if (alarmOn) seqIdx = 0;
      else { seq = nullptr; setFreq(0); return; }
    }
    setFreq(seq[seqIdx].freq);
  }
  if (rgbMode == RgbColor::RED_BLINK && (now - lastBlinkMs) >= 200) {
    lastBlinkMs = now;
    blinkOn = !blinkOn;
    writeRgbPins(blinkOn, false, false);
  }
}

void servoMoveTo(int angle) { targetAngle = constrain(angle, 0, 180); }

void servoSlamLocked() {
  if (curAngle != SERVO_LOCKED || targetAngle != SERVO_LOCKED) {
    curAngle = targetAngle = SERVO_LOCKED;
    servo.write(SERVO_LOCKED);
  }
}

int servoAngle()       { return curAngle; }
int servoTargetAngle() { return targetAngle; }

#define N_ELEMS(x) (sizeof(x) / sizeof((x)[0]))

void buzz(Tone t) {
  if (alarmOn) return; // Tamper siren cannot be overridden by normal sounds
  switch (t) {
    case Tone::CLICK:   startSeq(T_CLICK,   N_ELEMS(T_CLICK));   break;
    case Tone::PIN_OK:  startSeq(T_PIN_OK,  N_ELEMS(T_PIN_OK));  break;
    case Tone::SUCCESS: startSeq(T_SUCCESS, N_ELEMS(T_SUCCESS)); break;
    case Tone::FAIL:    startSeq(T_FAIL,    N_ELEMS(T_FAIL));    break;
    case Tone::LOCKOUT: startSeq(T_LOCKOUT, N_ELEMS(T_LOCKOUT)); break;
    case Tone::FAULT:   startSeq(T_FAULT,   N_ELEMS(T_FAULT));   break;
  }
}

void buzzAlarm(bool on) {
  if (on == alarmOn) return;
  alarmOn = on;
  if (on) startSeq(T_FAULT, N_ELEMS(T_FAULT));
  else    { seq = nullptr; setFreq(0); }
}

void rgbSet(RgbColor color) {
  if (color == rgbMode && color != RgbColor::RED_BLINK) return;
  rgbMode = color;
  if (color == RgbColor::RED_BLINK) {
    blinkOn = true;
    lastBlinkMs = millis();
  }
  applyRgb(color);
}
