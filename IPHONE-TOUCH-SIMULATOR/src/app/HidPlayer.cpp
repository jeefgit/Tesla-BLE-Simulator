#include "app/HidPlayer.h"

#include <Arduino.h>

HidPlayer::HidPlayer(hid::HidTimeline& timeline, Pointer& pointer,
                     PadDriver* pads)
    : m_timeline(timeline), m_pointer(pointer), m_pads(pads) {}

void HidPlayer::loop() {
  const uint32_t now = millis();
  switch (m_state) {
    case State::Idle:
      return;

    case State::PlayingWait:
      if (static_cast<int32_t>(now - m_nextMs) < 0) {
        return;
      }
      startNextAction();
      break;

    case State::PlayingMove:
      if (static_cast<int32_t>(now - m_nextMs) < 0) {
        return;
      }
      if (CFG_PHYSICAL_PADS_ENABLE && m_pads != nullptr) {
        m_pads->press(
            m_timeline.macro().actions[m_actionIndex].point);
      } else {
        m_pointer.press(1);
      }
      m_releaseMs = now + m_timeline.macro().actions[m_actionIndex].holdMs;
      m_state = State::PlayingPress;
      break;

    case State::PlayingPress:
      if (static_cast<int32_t>(now - m_releaseMs) < 0) {
        return;
      }
      if (CFG_PHYSICAL_PADS_ENABLE && m_pads != nullptr) {
        m_pads->release(
            m_timeline.macro().actions[m_actionIndex].point);
      } else {
        m_pointer.release();
      }
      finishAction();
      break;

    case State::PlayingGap:
      if (static_cast<int32_t>(now - m_nextMs) < 0) {
        return;
      }
      startNextAction();
      break;

    case State::PlayingHold:
    default:
      break;
  }
}

void HidPlayer::play() {
  stop();
  const hid::Macro& macro = m_timeline.macro();
  if (macro.actionCount == 0) {
    return;
  }
  m_actionIndex = 0;
  m_cyclesLeft = macro.loopCount == 0 ? 1 : macro.loopCount;
  scheduleNextGap(macro.actions[0].gapMs);
  m_state = State::PlayingWait;
}

void HidPlayer::stop() {
  if (CFG_PHYSICAL_PADS_ENABLE && m_pads != nullptr) {
    m_pads->releaseAll();
  } else {
    m_pointer.release();
  }
  m_state = State::Idle;
  m_actionIndex = 0;
  m_cyclesLeft = 0;
}

void HidPlayer::testPoint(uint8_t point, uint16_t holdMs) {
  if (point >= hid::kPointCount) {
    return;
  }
  if (CFG_PHYSICAL_PADS_ENABLE && m_pads != nullptr) {
    m_pads->press(point);
    delay(holdMs);
    m_pads->release(point);
    return;
  }
  const hid::Point& target = m_timeline.macro().points[point];
  m_pointer.moveAndClick(target.x, target.y, holdMs);
}

const char* HidPlayer::stateName() const {
  switch (m_state) {
    case State::Idle:
      return "idle";
    case State::PlayingWait:
    case State::PlayingGap:
      return "waiting";
    case State::PlayingMove:
      return "moving";
    case State::PlayingPress:
      return "holding";
    case State::PlayingHold:
      return "holding";
  }
  return "idle";
}

void HidPlayer::scheduleNextGap(uint32_t gapMs) {
  m_nextMs = millis() + gapMs;
}

void HidPlayer::startNextAction() {
  const hid::Macro& macro = m_timeline.macro();
  if (m_actionIndex >= macro.actionCount) {
    finishAction();
    return;
  }
  const hid::Action& action = macro.actions[m_actionIndex];
  if (action.point >= hid::kPointCount) {
    stop();
    return;
  }
  const hid::Point& point = macro.points[action.point];
  if (CFG_PHYSICAL_PADS_ENABLE && m_pads != nullptr) {
    m_pads->press(action.point);
    m_releaseMs = millis() + action.holdMs;
    m_state = State::PlayingPress;
    return;
  }
  if (!m_pointer.moveAbs(point.x, point.y)) {
    stop();
    return;
  }
  m_nextMs = millis() + CFG_HID_MOVE_SETTLE_MS;
  m_state = State::PlayingMove;
}

void HidPlayer::finishAction() {
  const hid::Macro& macro = m_timeline.macro();
  ++m_actionIndex;
  if (m_actionIndex < macro.actionCount) {
    scheduleNextGap(macro.actions[m_actionIndex].gapMs);
    m_state = State::PlayingGap;
    return;
  }

  if (m_cyclesLeft > 1) {
    --m_cyclesLeft;
    m_actionIndex = 0;
    scheduleNextGap(macro.loopGapMs);
    m_state = State::PlayingGap;
    return;
  }
  m_state = State::Idle;
  m_actionIndex = 0;
  m_cyclesLeft = 0;
}
