// buttons.h - Independent non-blocking software debouncing (INPUT_PULLUP, falling edge)
#pragma once
#include <Arduino.h>

constexpr int BTN_NONE        = -1;
constexpr int BTN_MULTI_PRESS = -2;

void buttonsBegin();
int  buttonsPoll(uint32_t now);   // 0..2 on single press, BTN_NONE, or BTN_MULTI_PRESS
bool buttonHeld(uint8_t index);
