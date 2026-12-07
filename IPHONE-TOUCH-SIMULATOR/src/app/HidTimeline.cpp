#include "app/HidTimeline.h"

#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

namespace hid {

namespace {

constexpr char kPrefsNamespace[] = "hid-timeline";
constexpr char kPrefsVersionKey[] = "ver";
constexpr char kPrefsLoopKey[] = "loop";
constexpr char kPrefsLoopGapKey[] = "lgap";
constexpr char kPrefsPointsKey[] = "points";
constexpr char kPrefsActionsKey[] = "actions";
constexpr char kPrefsActionCountKey[] = "count";
constexpr uint8_t kPrefsVersion = 3;

struct StoredPoint {
  float x;
  float y;
};

struct StoredAction {
  uint8_t point;
  uint16_t holdMs;
  uint32_t gapMs;
};

}  // namespace

void HidTimeline::begin() {
  resetTemplate();
  load();
}

void HidTimeline::resetTemplate() {
  m_macro = {};
  m_macro.points[0] = {0.090f, 0.531f, "Skill"};
  m_macro.points[1] = {0.120f, 0.530f, "Reward 1"};
  m_macro.points[2] = {0.500f, 0.530f, "Reward 2"};
  m_macro.points[3] = {0.800f, 0.530f, "Reward 3"};
  m_macro.points[4] = {0.920f, 0.086f, "Close"};
  m_macro.points[5] = {0.500f, 0.750f, "Final"};
  m_macro.loopCount = 20;
  m_macro.loopGapMs = 180000;
  m_macro.actionCount = 8;

  m_macro.actions[0] = {0, 60, 0};
  m_macro.actions[1] = {1, 60, 1000};
  m_macro.actions[2] = {4, 60, 15000};
  m_macro.actions[3] = {2, 60, 1000};
  m_macro.actions[4] = {4, 60, 15000};
  m_macro.actions[5] = {3, 60, 1000};
  m_macro.actions[6] = {4, 60, 15000};
  m_macro.actions[7] = {5, 60, 1000};
}

bool HidTimeline::save() {
  StoredPoint points[kPointCount];
  StoredAction actions[kMaxActions];
  for (uint8_t i = 0; i < kPointCount; ++i) {
    points[i].x = m_macro.points[i].x;
    points[i].y = m_macro.points[i].y;
  }
  for (uint8_t i = 0; i < m_macro.actionCount; ++i) {
    actions[i].point = m_macro.actions[i].point;
    actions[i].holdMs = m_macro.actions[i].holdMs;
    actions[i].gapMs = m_macro.actions[i].gapMs;
  }

  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, false)) {
    return false;
  }
  prefs.putUChar(kPrefsVersionKey, kPrefsVersion);
  prefs.putUShort(kPrefsLoopKey, m_macro.loopCount);
  prefs.putUInt(kPrefsLoopGapKey, m_macro.loopGapMs);
  prefs.putBytes(kPrefsPointsKey, points, sizeof(points));
  prefs.putUChar(kPrefsActionCountKey, m_macro.actionCount);
  prefs.putBytes(kPrefsActionsKey, actions,
                 sizeof(StoredAction) * m_macro.actionCount);
  prefs.end();
  return true;
}

bool HidTimeline::load() {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, true)) {
    return false;
  }
  if (prefs.getUChar(kPrefsVersionKey, 0) != kPrefsVersion) {
    prefs.end();
    return false;
  }

  StoredPoint points[kPointCount];
  StoredAction actions[kMaxActions];
  const size_t pointSize =
      prefs.getBytes(kPrefsPointsKey, points, sizeof(points));
  const uint8_t count =
      prefs.getUChar(kPrefsActionCountKey, 0);
  const size_t actionSize =
      count <= kMaxActions
          ? prefs.getBytes(kPrefsActionsKey, actions,
                           sizeof(StoredAction) * count)
          : 0;

  if (pointSize != sizeof(points) || count > kMaxActions ||
      actionSize != sizeof(StoredAction) * count) {
    prefs.end();
    return false;
  }

  for (uint8_t i = 0; i < kPointCount; ++i) {
    if (isnan(points[i].x) || isnan(points[i].y) ||
        points[i].x < 0.0f || points[i].x > 1.0f ||
        points[i].y < 0.0f || points[i].y > 1.0f) {
      prefs.end();
      return false;
    }
    m_macro.points[i].x = points[i].x;
    m_macro.points[i].y = points[i].y;
  }

  m_macro.actionCount = count;
  m_macro.loopCount = prefs.getUShort(kPrefsLoopKey, 20);
  m_macro.loopGapMs = prefs.getUInt(kPrefsLoopGapKey, 180000);
  for (uint8_t i = 0; i < count; ++i) {
    if (actions[i].point >= kPointCount) {
      prefs.end();
      return false;
    }
    m_macro.actions[i].point = actions[i].point;
    m_macro.actions[i].holdMs = actions[i].holdMs;
    m_macro.actions[i].gapMs = actions[i].gapMs;
  }
  prefs.end();
  return true;
}

}  // namespace hid
