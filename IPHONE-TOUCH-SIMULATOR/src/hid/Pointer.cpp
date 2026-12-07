#include "hid/Pointer.h"

#include <Arduino.h>
#include <math.h>

namespace {

float clamp01(float value) {
  if (value < 0.0f) {
    return 0.0f;
  }
  if (value > 1.0f) {
    return 1.0f;
  }
  return value;
}

}  // namespace

bool Pointer::moveAbs(float nx, float ny) {
  nx = clamp01(nx);
  ny = clamp01(ny);
  const uint16_t x = static_cast<uint16_t>(lroundf(nx * CFG_HID_ABS_MAX));
  const uint16_t y = static_cast<uint16_t>(lroundf(ny * CFG_HID_ABS_MAX));
  return m_hid.notifyAbs(x, y);
}

bool Pointer::moveAbsRaw(uint16_t x, uint16_t y) {
  return m_hid.notifyAbs(x, y);
}

bool Pointer::moveRel(int8_t dx, int8_t dy, int8_t wheel) {
  return m_hid.notifyRel(0, dx, dy, wheel);
}

bool Pointer::press(uint8_t buttons) {
  return m_hid.notifyRel(buttons, 0, 0, 0);
}

bool Pointer::release() { return m_hid.notifyRel(0, 0, 0, 0); }

bool Pointer::click(uint16_t holdMs) {
  if (!press(1)) {
    return false;
  }
  delay(holdMs);
  return release();
}

bool Pointer::hold(uint16_t holdMs) {
  if (!press(1)) {
    return false;
  }
  delay(holdMs);
  return release();
}

bool Pointer::moveAndClick(float nx, float ny, uint16_t holdMs) {
  if (!moveAbs(nx, ny)) {
    return false;
  }
  delay(CFG_HID_MOVE_SETTLE_MS);
  return click(holdMs);
}

bool Pointer::center() { return moveAbs(0.5f, 0.5f); }
