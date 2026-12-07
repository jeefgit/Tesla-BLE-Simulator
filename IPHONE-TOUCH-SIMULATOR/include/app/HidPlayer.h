#pragma once

#include <stdint.h>

#include "app/HidTimeline.h"
#include "hid/Pointer.h"
#include "pads/PadDriver.h"

class HidPlayer {
 public:
  HidPlayer(hid::HidTimeline& timeline, Pointer& pointer,
            PadDriver* pads = nullptr);

  void loop();
  void play();
  void stop();
  void resetProgress();
  void testPoint(uint8_t point, uint16_t holdMs = 60);

  bool isPlaying() const {
    return m_state == State::PlayingWait ||
           m_state == State::PlayingMove ||
           m_state == State::PlayingPress ||
           m_state == State::PlayingHold ||
           m_state == State::PlayingGap;
  }
  const char* stateName() const;
  uint16_t completedCycles() const { return m_completedCycles; }
  uint16_t totalCycles() const;
  uint8_t currentActionIndex() const { return m_actionIndex; }
  uint32_t elapsedMs() const;
  uint32_t remainingMs() const;

 private:
  enum class State : uint8_t {
    Idle,
    PlayingWait,
    PlayingMove,
    PlayingPress,
    PlayingHold,
    PlayingGap
  };

  void scheduleNextGap(uint32_t gapMs);
  void startNextAction();
  void finishAction();

  hid::HidTimeline& m_timeline;
  Pointer& m_pointer;
  PadDriver* m_pads;
  State m_state = State::Idle;
  uint8_t m_actionIndex = 0;
  uint16_t m_cyclesLeft = 0;
  uint16_t m_cyclesTotal = 0;
  uint16_t m_completedCycles = 0;
  uint32_t m_nextMs = 0;
  uint32_t m_releaseMs = 0;
  uint32_t m_runStartedMs = 0;
  uint32_t m_lastElapsedMs = 0;
  bool m_hasRun = false;
};
