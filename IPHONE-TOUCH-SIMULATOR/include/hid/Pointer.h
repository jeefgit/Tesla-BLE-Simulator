#pragma once

#include <stdint.h>

#include "config.h"
#include "hid/BleHidMouse.h"

// 指针动作封装：Report 1 负责绝对定位，Report 7 负责按键。
class Pointer {
 public:
  explicit Pointer(BleHidMouse& hid) : m_hid(hid) {}

  bool moveAbs(float nx, float ny);
  bool moveAbsRaw(uint16_t x, uint16_t y);
  bool moveRel(int8_t dx, int8_t dy, int8_t wheel = 0);

  bool press(uint8_t buttons = 1);
  bool release();
  bool click(uint16_t holdMs = CFG_HID_CLICK_HOLD_MS);
  bool hold(uint16_t holdMs);
  bool moveAndClick(float nx, float ny,
                    uint16_t holdMs = CFG_HID_CLICK_HOLD_MS);
  bool center();

 private:
  BleHidMouse& m_hid;
};
