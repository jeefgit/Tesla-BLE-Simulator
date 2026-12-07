#pragma once

#include <stdint.h>

namespace hid {

constexpr uint8_t kPointCount = 6;
constexpr uint8_t kMaxActions = 32;

struct Point {
  float x;
  float y;
  const char* name;
};

struct Action {
  uint8_t point;
  uint16_t holdMs;
  uint32_t gapMs;
};

struct Macro {
  Point points[kPointCount];
  Action actions[kMaxActions];
  uint8_t actionCount;
  uint16_t loopCount;
  uint32_t loopGapMs;
};

class HidTimeline {
 public:
  void begin();
  void resetTemplate();
  bool save();
  bool load();
  Macro& macro() { return m_macro; }
  const Macro& macro() const { return m_macro; }

 private:
  Macro m_macro = {};
};

}  // namespace hid
