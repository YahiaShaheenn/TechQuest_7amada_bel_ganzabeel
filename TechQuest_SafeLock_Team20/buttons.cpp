// buttons.cpp - Member 1 (Firmware & FSM)
#include "buttons.h"
#include "config.h"

struct BtnState {
  bool     stable;
  bool     lastRaw;
  uint32_t changedAt;
};

static BtnState btns[NUM_BTNS];

void buttonsBegin() {
  uint32_t now = millis();
  for (uint8_t i = 0; i < NUM_BTNS; i++) {
    pinMode(BTN_PINS[i], INPUT_PULLUP);
    bool pressed = (digitalRead(BTN_PINS[i]) == LOW);
    btns[i] = {pressed, pressed, now};
  }
}

int buttonsPoll(uint32_t now) {
  int     firstPressed = BTN_NONE;
  uint8_t pressCount   = 0;

  for (uint8_t i = 0; i < NUM_BTNS; i++) {
    bool raw = (digitalRead(BTN_PINS[i]) == LOW);
    if (raw != btns[i].lastRaw) {
      btns[i].lastRaw   = raw;
      btns[i].changedAt = now;
    }
    if ((now - btns[i].changedAt) >= DEBOUNCE_MS && raw != btns[i].stable) {
      btns[i].stable = raw;
      if (raw) { // Falling edge (HIGH -> LOW): registers exactly once per press
        if (pressCount == 0) firstPressed = i;
        pressCount++;
      }
    }
  }

  return (pressCount > 1) ? BTN_MULTI_PRESS : firstPressed;
}

bool buttonHeld(uint8_t index) {
  return (index < NUM_BTNS) && btns[index].stable;
}
