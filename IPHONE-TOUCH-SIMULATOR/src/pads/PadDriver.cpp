#include "pads/PadDriver.h"

#include <Arduino.h>

#include "config.h"

// 避开 LCD、I2C、触摸中断和启动 strapping 引脚。
const uint8_t PadDriver::kPadPins[kPadCount] = {1, 2, 8, 9, 10};

bool PadDriver::begin() {
  if (!CFG_PHYSICAL_PADS_ENABLE) {
    return false;
  }
  for (uint8_t i = 0; i < kPadCount; ++i) {
    pinMode(kPadPins[i], OUTPUT_OPEN_DRAIN);
    digitalWrite(kPadPins[i], HIGH);
  }
  return true;
}

void PadDriver::press(uint8_t pad) {
  if (pad < kPadCount) {
    digitalWrite(kPadPins[pad], LOW);
  }
}

void PadDriver::release(uint8_t pad) {
  if (pad < kPadCount) {
    digitalWrite(kPadPins[pad], HIGH);
  }
}

void PadDriver::releaseAll() {
  for (uint8_t i = 0; i < kPadCount; ++i) {
    digitalWrite(kPadPins[i], HIGH);
  }
}
