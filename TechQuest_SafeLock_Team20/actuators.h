// actuators.h - Member 2 (Hardware & Faults)
// SG90 servo (smooth ramp + fail-secure slam), 3-pin passive buzzer, and 4-pin RGB LED module
#pragma once
#include <Arduino.h>

enum class Tone     : uint8_t { CLICK, PIN_OK, SUCCESS, FAIL, LOCKOUT, FAULT };
enum class RgbColor : uint8_t { OFF, BLUE, YELLOW, GREEN, RED, RED_BLINK, PURPLE };

void actuatorsBegin();
void actuatorsUpdate(uint32_t now);

void servoMoveTo(int angle);
void servoSlamLocked();
int  servoAngle();        // Current ramp pulse angle (degrees)
int  servoTargetAngle();  // Commanded target angle: 0 (LOCKED) or 90 (UNLOCKED)

void buzz(Tone t);
void buzzAlarm(bool on);

void rgbSet(RgbColor color);
