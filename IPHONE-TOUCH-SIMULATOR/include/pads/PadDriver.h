#pragma once

#include <stdint.h>

class PadDriver {
 public:
  bool begin();
  void press(uint8_t pad);
  void release(uint8_t pad);
  void releaseAll();

 private:
  static constexpr uint8_t kPadCount = 5;
  static const uint8_t kPadPins[kPadCount];
};
