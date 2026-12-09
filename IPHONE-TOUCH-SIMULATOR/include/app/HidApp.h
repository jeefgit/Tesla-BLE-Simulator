#pragma once

#include <stdint.h>

#include <lvgl.h>

#include "config.h"
#include "display/RoundDisplay.h"
#include "hid/BleHidMouse.h"
#include "hid/Pointer.h"
#include "input/Cst9217Touch.h"
#include "app/HidTimeline.h"
#include "app/HidPlayer.h"
#include "pads/PadDriver.h"

// HID 模式应用（P1–P3）：
//   - 复用 RoundDisplay / CST9217 触摸；
//   - 屏幕显示 BLE 状态和回放进度，提供轮数、播放/停止和模板操作；
//   - 串口命令驱动 Report 1/7（MOV/ABS/CLICK/HOLD/CENTER）。
class HidApp {
 public:
  void begin();
  void loop();

 private:
  void buildUi();
  void pollTouch();
  void pollSerial();
  void handleCommand(char* line);
  void printHelp();
  void printStatus();
  void updateBleUi();
  void updateRuntimeUi();
  void applyTemplate();
  void showResult(const char* text);
  void handleScreenTouch(int16_t x, int16_t y);

  RoundDisplay m_display;
  Cst9217Touch m_touch;
  BleHidMouse m_hid;
  Pointer m_pointer{m_hid};
  PadDriver m_pads;
  hid::HidTimeline m_timeline;
  HidPlayer m_player{m_timeline, m_pointer, &m_pads};

  bool m_touchReady = false;
  bool m_hidReady = false;

  lv_obj_t* m_statusLabel = nullptr;
  lv_obj_t* m_runLabel = nullptr;
  lv_obj_t* m_roundLabel = nullptr;
  lv_obj_t* m_actionLabel = nullptr;
  lv_obj_t* m_elapsedLabel = nullptr;
  lv_obj_t* m_nextLabel = nullptr;
  lv_obj_t* m_roundButtonLabel = nullptr;
  lv_obj_t* m_playButtonLabel = nullptr;
  lv_obj_t* m_waitButtonLabel = nullptr;

  char m_statusText[128] = {0};
  char m_cmdText[96] = {0};

  uint32_t m_lastStatusMs = 0;
  uint32_t m_lastTouchMs = 0;
  bool m_touching = false;

  char m_line[CFG_HID_LINE_MAX] = {0};
  size_t m_lineLen = 0;
};
