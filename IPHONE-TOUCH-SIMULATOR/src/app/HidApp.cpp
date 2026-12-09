#include "app/HidApp.h"

#include <Arduino.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "board.h"

namespace {

constexpr int32_t kControlsY = 338;
constexpr int32_t kSecondControlsY = 392;
constexpr int32_t kControlWidth = 104;
constexpr int32_t kControlHeight = 48;
constexpr int32_t kLeftControlX = 126;
constexpr int32_t kRightControlX = 236;
constexpr uint8_t kAdClosePoint = 4;
constexpr uint32_t kShortAdWaitMs = 15000;
constexpr uint32_t kLongAdWaitMs = 35000;
constexpr uint16_t kRoundPresets[] = {1, 3, 5, 10, 20};

void formatDuration(char* buffer, size_t size, uint32_t ms) {
  const uint32_t seconds = ms / 1000;
  snprintf(buffer, size, "%02lu:%02lu:%02lu",
           static_cast<unsigned long>(seconds / 3600),
           static_cast<unsigned long>((seconds / 60) % 60),
           static_cast<unsigned long>(seconds % 60));
}

uint16_t nextRoundPreset(uint16_t current) {
  for (uint8_t i = 0; i < sizeof(kRoundPresets) / sizeof(kRoundPresets[0]);
       ++i) {
    if (kRoundPresets[i] == current) {
      return kRoundPresets[(i + 1) %
                           (sizeof(kRoundPresets) / sizeof(kRoundPresets[0]))];
    }
  }
  return kRoundPresets[0];
}

uint32_t currentAdWaitMs(const hid::Macro& macro) {
  for (uint8_t i = 0; i < macro.actionCount; ++i) {
    if (macro.actions[i].point == kAdClosePoint) {
      return macro.actions[i].gapMs;
    }
  }
  return kLongAdWaitMs;
}

}  // namespace

void HidApp::begin() {
  if (!m_display.begin()) {
    Serial.println("[DISP] initialization failed");
    return;
  }
  m_display.setBrightness(180);

  // 板载 I2C：SDA15 / SCL14，与仪表固件一致。
  Wire.begin(board::kI2cSda, board::kI2cScl);
  Wire.setClock(100000);
  m_touchReady =
      m_touch.begin(Wire, board::kTouchAddress, board::kTouchReset,
                    board::kTouchInt);

  buildUi();
  m_timeline.begin();
  updateBleUi();
  updateRuntimeUi();

  // 强制渲染第一帧：不依赖 loop() 里的 lv_timer_handler 是否按预期触发。
  // 成功后屏幕应立即出现 HID 界面；若仍全黑，日志会显示是否走到 flush。
  lv_obj_invalidate(lv_screen_active());
  lv_refr_now(nullptr);
  Serial.println("[DISP] forced first render done");

  Serial.printf("[HID] display ready, free heap: %u bytes\r\n",
                static_cast<unsigned>(ESP.getFreeHeap()));
  if (!m_touchReady) {
    Serial.println("[TOUCH] CST9217 not found; touch display disabled");
  }

#if CFG_PHYSICAL_PADS_ENABLE
  if (m_pads.begin()) {
    Serial.println("[PADS] 5 GPIO open-drain pads ready");
  } else {
    Serial.println("[PADS] physical pad initialization failed");
  }
  m_hidReady = false;
#elif CFG_HID_BLE_ENABLE
  m_hidReady = m_hid.begin(CFG_HID_DEVICE_NAME);
  if (m_hidReady) {
    Serial.println("[HID] HID service ready, waiting for iPhone pairing");
  } else {
    Serial.println("[HID] HID initialization failed");
  }
#else
  Serial.println("[HID] CFG_HID_BLE_ENABLE=0 (P1 shell only)");
#endif

  updateBleUi();
  printHelp();
}

void HidApp::loop() {
  m_display.loop();
  pollTouch();
  pollSerial();
  m_player.loop();
  if (m_hidReady && !m_hid.isConnected() && m_player.isPlaying()) {
    m_player.stop();
  }

  const uint32_t now = millis();
  if (now - m_lastStatusMs >= CFG_HID_STATUS_MS) {
    m_lastStatusMs = now;
    updateBleUi();
    updateRuntimeUi();
  }
}

void HidApp::buildUi() {
  lv_obj_t* scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(0x050608), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

  lv_obj_t* title = lv_label_create(scr);
  lv_label_set_text(title, "HID MODE");
  lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
  lv_obj_set_style_text_color(title, lv_color_hex(0x4CC2FF), 0);
  lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 18);

  m_statusLabel = lv_label_create(scr);
  lv_label_set_text(m_statusLabel, "BLE: starting...");
  lv_obj_set_width(m_statusLabel, 420);
  lv_obj_set_style_text_align(m_statusLabel, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(m_statusLabel, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(m_statusLabel, lv_color_white(), 0);
  lv_obj_align(m_statusLabel, LV_ALIGN_TOP_MID, 0, 62);

  m_runLabel = lv_label_create(scr);
  lv_label_set_text(m_runLabel, "READY");
  lv_obj_set_width(m_runLabel, 420);
  lv_obj_set_style_text_align(m_runLabel, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(m_runLabel, &lv_font_montserrat_24, 0);
  lv_obj_set_style_text_color(m_runLabel, lv_color_hex(0x4CC2FF), 0);
  lv_obj_align(m_runLabel, LV_ALIGN_TOP_MID, 0, 128);

  m_roundLabel = lv_label_create(scr);
  lv_label_set_text(m_roundLabel, "Rounds completed: 0 / 20");
  lv_obj_set_width(m_roundLabel, 420);
  lv_obj_set_style_text_align(m_roundLabel, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(m_roundLabel, &lv_font_montserrat_18, 0);
  lv_obj_set_style_text_color(m_roundLabel, lv_color_white(), 0);
  lv_obj_align(m_roundLabel, LV_ALIGN_TOP_MID, 0, 187);

  m_actionLabel = lv_label_create(scr);
  lv_label_set_text(m_actionLabel, "Action: --");
  lv_obj_set_width(m_actionLabel, 420);
  lv_obj_set_style_text_align(m_actionLabel, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(m_actionLabel, &lv_font_montserrat_18, 0);
  lv_obj_set_style_text_color(m_actionLabel, lv_color_hex(0xB8C2CC), 0);
  lv_obj_align(m_actionLabel, LV_ALIGN_TOP_MID, 0, 229);

  m_elapsedLabel = lv_label_create(scr);
  lv_label_set_text(m_elapsedLabel, "Elapsed: 00:00:00");
  lv_obj_set_width(m_elapsedLabel, 420);
  lv_obj_set_style_text_align(m_elapsedLabel, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(m_elapsedLabel, &lv_font_montserrat_18, 0);
  lv_obj_set_style_text_color(m_elapsedLabel, lv_color_hex(0xB8C2CC), 0);
  lv_obj_align(m_elapsedLabel, LV_ALIGN_TOP_MID, 0, 271);

  m_nextLabel = lv_label_create(scr);
  lv_label_set_text(m_nextLabel, "Next step in: --");
  lv_obj_set_width(m_nextLabel, 420);
  lv_obj_set_style_text_align(m_nextLabel, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(m_nextLabel, &lv_font_montserrat_18, 0);
  lv_obj_set_style_text_color(m_nextLabel, lv_color_hex(0xB8C2CC), 0);
  lv_obj_align(m_nextLabel, LV_ALIGN_TOP_MID, 0, 313);

  const char* controls[] = {"ROUNDS: --", "PLAY", "WAIT: --", "TEMPLATE"};
  const int32_t controlX[] = {kLeftControlX, kRightControlX,
                              kLeftControlX, kRightControlX};
  const int32_t controlY[] = {kControlsY, kControlsY, kSecondControlsY,
                              kSecondControlsY};
  for (uint8_t i = 0; i < 4; ++i) {
    lv_obj_t* button = lv_obj_create(scr);
    lv_obj_remove_style_all(button);
    lv_obj_set_pos(button, controlX[i], controlY[i]);
    lv_obj_set_size(button, kControlWidth, kControlHeight);
    lv_obj_set_style_radius(button, 8, 0);
    const uint32_t color =
        i == 1 ? 0x126A91 : (i == 3 ? 0x782C36 : 0x17364A);
    lv_obj_set_style_bg_color(button, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_t* label = lv_label_create(button);
    lv_label_set_text(label, controls[i]);
    lv_obj_set_style_text_font(
        label, i == 1 ? &lv_font_montserrat_18 : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_center(label);
    if (i == 0) {
      m_roundButtonLabel = label;
    } else if (i == 1) {
      m_playButtonLabel = label;
    } else if (i == 2) {
      m_waitButtonLabel = label;
    }
  }
}

void HidApp::pollTouch() {
  if (!m_touchReady) {
    return;
  }
  const uint32_t now = millis();
  if (m_lastTouchMs != 0 && now - m_lastTouchMs < CFG_HID_TOUCH_POLL_MS) {
    return;
  }
  m_lastTouchMs = now;

  int16_t x = 0;
  int16_t y = 0;
  const bool pressed = m_touch.poll(x, y);
  if (!pressed) {
    m_touching = false;
    return;
  }

  if (m_touching) {
    return;
  }
  m_touching = true;
  m_display.mapTouchToScreen(x, y);
  handleScreenTouch(x, y);
}

void HidApp::handleScreenTouch(int16_t x, int16_t y) {
  const bool firstRow =
      y >= kControlsY && y < kControlsY + kControlHeight;
  const bool secondRow =
      y >= kSecondControlsY && y < kSecondControlsY + kControlHeight;
  if ((!firstRow && !secondRow) ||
      (x < kLeftControlX || x >= kRightControlX + kControlWidth)) {
    return;
  }

  if (firstRow && x >= kLeftControlX &&
      x < kLeftControlX + kControlWidth) {
    hid::Macro& macro = m_timeline.macro();
    const uint16_t previous = macro.loopCount;
    macro.loopCount = nextRoundPreset(previous);
    if (!m_timeline.save()) {
      macro.loopCount = previous;
      showResult("ERR saving round count");
    } else {
      if (!m_player.isPlaying()) {
        m_player.resetProgress();
      }
      char result[48];
      snprintf(result, sizeof(result), "Rounds set to %u for next play",
               static_cast<unsigned>(macro.loopCount));
      showResult(result);
    }
    updateRuntimeUi();
    return;
  }

  if (firstRow && x >= kRightControlX) {
    if (m_player.isPlaying()) {
      m_player.stop();
      showResult("Playback stopped");
    } else {
      m_player.play();
      showResult("Playback started");
    }
    updateRuntimeUi();
  } else if (secondRow && x >= kRightControlX) {
    applyTemplate();
  } else if (secondRow && x >= kLeftControlX) {
    hid::Macro& macro = m_timeline.macro();
    uint32_t previousGaps[hid::kMaxActions];
    bool foundAdWait = false;
    for (uint8_t i = 0; i < macro.actionCount; ++i) {
      previousGaps[i] = macro.actions[i].gapMs;
      if (macro.actions[i].point == kAdClosePoint) {
        foundAdWait = true;
      }
    }
    if (!foundAdWait) {
      showResult("ERR no ad wait steps");
      return;
    }

    const uint32_t waitMs = currentAdWaitMs(macro) == kShortAdWaitMs
                                ? kLongAdWaitMs
                                : kShortAdWaitMs;
    for (uint8_t i = 0; i < macro.actionCount; ++i) {
      if (macro.actions[i].point == kAdClosePoint) {
        macro.actions[i].gapMs = waitMs;
      }
    }
    if (!m_timeline.save()) {
      for (uint8_t i = 0; i < macro.actionCount; ++i) {
        macro.actions[i].gapMs = previousGaps[i];
      }
      showResult("ERR saving ad wait");
    } else {
      showResult(waitMs == kShortAdWaitMs ? "Ad wait set to 15s"
                                          : "Ad wait set to 35s");
      updateRuntimeUi();
    }
  }
}

void HidApp::applyTemplate() {
  m_player.stop();
  m_timeline.resetTemplate();
  m_player.resetProgress();
  updateRuntimeUi();
  showResult(m_timeline.save() ? "Default template restored"
                               : "ERR saving template");
}

void HidApp::pollSerial() {
  while (Serial.available() > 0) {
    const int value = Serial.read();
    if (value < 0) {
      break;
    }
    const char c = static_cast<char>(value);
    if (c == '\r' || c == '\n') {
      if (m_lineLen > 0) {
        m_line[m_lineLen] = '\0';
        m_lineLen = 0;
        handleCommand(m_line);
      }
      continue;
    }
    if (c == '\b' || c == 0x7F) {
      if (m_lineLen > 0) {
        --m_lineLen;
      }
      continue;
    }
    if (m_lineLen + 1 < CFG_HID_LINE_MAX) {
      m_line[m_lineLen++] = c;
    }
  }
}

void HidApp::handleCommand(char* line) {
  char* cmd = line;
  while (*cmd == ' ' || *cmd == '\t') {
    ++cmd;
  }
  if (*cmd == '\0') {
    return;
  }

  char* arg = cmd;
  while (*arg != '\0' && *arg != ' ' && *arg != '\t') {
    ++arg;
  }
  if (*arg != '\0') {
    *arg++ = '\0';
    while (*arg == ' ' || *arg == '\t') {
      ++arg;
    }
  }

  char result[80];

  if (strcasecmp(cmd, "STATUS") == 0) {
    printStatus();
    showResult("STATUS printed");
    return;
  }
  if (strcasecmp(cmd, "HELP") == 0 || strcmp(cmd, "?") == 0) {
    printHelp();
    showResult("HELP printed");
    return;
  }
  if (strcasecmp(cmd, "MOV") == 0) {
    float nx = 0.0f;
    float ny = 0.0f;
    if (sscanf(arg, "%f %f", &nx, &ny) != 2) {
      showResult("ERR MOV x y");
      return;
    }
    const bool ok = m_pointer.moveAbs(nx, ny);
    snprintf(result, sizeof(result), "MOV %.3f %.3f -> %s", nx, ny,
             ok ? "sent" : "BLE not ready");
    showResult(result);
    return;
  }
  if (strcasecmp(cmd, "ABS") == 0) {
    unsigned ax = 0;
    unsigned ay = 0;
    if (sscanf(arg, "%u %u", &ax, &ay) != 2) {
      showResult("ERR ABS x y (0..32767)");
      return;
    }
    if (ax > 32767u) {
      ax = 32767u;
    }
    if (ay > 32767u) {
      ay = 32767u;
    }
    const bool ok =
        m_pointer.moveAbsRaw(static_cast<uint16_t>(ax), static_cast<uint16_t>(ay));
    snprintf(result, sizeof(result), "ABS %u %u -> %s", ax, ay,
             ok ? "sent" : "BLE not ready");
    showResult(result);
    return;
  }
  if (strcasecmp(cmd, "CLICK") == 0) {
    unsigned ms = CFG_HID_CLICK_HOLD_MS;
    if (*arg != '\0' && sscanf(arg, "%u", &ms) != 1) {
      showResult("ERR CLICK [ms]");
      return;
    }
    const bool ok = m_pointer.click(static_cast<uint16_t>(ms));
    snprintf(result, sizeof(result), "CLICK %ums -> %s", ms,
             ok ? "ok" : "BLE not ready");
    showResult(result);
    return;
  }
  if (strcasecmp(cmd, "HOLD") == 0) {
    unsigned ms = 0;
    if (sscanf(arg, "%u", &ms) != 1) {
      showResult("ERR HOLD ms");
      return;
    }
    const bool ok = m_pointer.hold(static_cast<uint16_t>(ms));
    snprintf(result, sizeof(result), "HOLD %ums -> %s", ms,
             ok ? "ok" : "BLE not ready");
    showResult(result);
    return;
  }
  if (strcasecmp(cmd, "CENTER") == 0) {
    const bool ok = m_pointer.center();
    showResult(ok ? "CENTER sent" : "CENTER -> BLE not ready");
    return;
  }
  if (strcasecmp(cmd, "REL") == 0) {
    int dx = 0;
    int dy = 0;
    int wheel = 0;
    const int count = sscanf(arg, "%d %d %d", &dx, &dy, &wheel);
    if (count < 2) {
      showResult("ERR REL dx dy [wheel]");
      return;
    }
    dx = dx < -127 ? -127 : (dx > 127 ? 127 : dx);
    dy = dy < -127 ? -127 : (dy > 127 ? 127 : dy);
    wheel = wheel < -127 ? -127 : (wheel > 127 ? 127 : wheel);
    const bool ok = m_pointer.moveRel(static_cast<int8_t>(dx),
                                      static_cast<int8_t>(dy),
                                      static_cast<int8_t>(wheel));
    snprintf(result, sizeof(result), "REL %d %d %d -> %s", dx, dy, wheel,
             ok ? "sent" : "BLE not ready");
    showResult(result);
    return;
  }
  if (strcasecmp(cmd, "RELEASE") == 0) {
    m_hid.releaseAll();
    showResult("RELEASE sent");
    return;
  }
  if (strcasecmp(cmd, "ROTATE") == 0) {
    m_display.rotateClockwise();
    snprintf(result, sizeof(result), "ROTATE -> %u deg",
             static_cast<unsigned>(m_display.rotation()) * 90);
    showResult(result);
    return;
  }
  if (strcasecmp(cmd, "BRIGHT") == 0) {
    unsigned level = 0;
    if (sscanf(arg, "%u", &level) != 1) {
      showResult("ERR BRIGHT 0..255");
      return;
    }
    if (level > 255u) {
      level = 255u;
    }
    m_display.setBrightness(static_cast<uint8_t>(level));
    m_display.saveBrightness();
    snprintf(result, sizeof(result), "BRIGHT %u", level);
    showResult(result);
    return;
  }
  if (strcasecmp(cmd, "SET") == 0) {
    unsigned point = 0;
    float x = 0.0f;
    float y = 0.0f;
    if (sscanf(arg, "%u %f %f", &point, &x, &y) != 3 ||
        point >= hid::kPointCount || x < 0.0f || x > 1.0f ||
        y < 0.0f || y > 1.0f) {
      showResult("ERR SET <0..5> <x0..1> <y0..1>");
      return;
    }
    m_timeline.macro().points[point].x = x;
    m_timeline.macro().points[point].y = y;
    m_timeline.save();
    snprintf(result, sizeof(result), "P%u = %.3f, %.3f", point, x, y);
    showResult(result);
    return;
  }
  if (strcasecmp(cmd, "TEST") == 0) {
    unsigned point = 0;
    unsigned ms = CFG_HID_CLICK_HOLD_MS;
    if (sscanf(arg, "%u %u", &point, &ms) < 1 ||
        point >= hid::kPointCount) {
      showResult("ERR TEST <0..5> [ms]");
      return;
    }
    m_player.testPoint(static_cast<uint8_t>(point),
                       static_cast<uint16_t>(ms));
    snprintf(result, sizeof(result), "TEST P%u %ums", point, ms);
    showResult(result);
    return;
  }
  if (strcasecmp(cmd, "TEMPLATE") == 0) {
    applyTemplate();
    return;
  }
  if (strcasecmp(cmd, "SAVE") == 0) {
    showResult(m_timeline.save() ? "Macro saved" : "ERR save failed");
    return;
  }
  if (strcasecmp(cmd, "LOAD") == 0) {
    if (m_timeline.load()) {
      m_player.resetProgress();
      updateRuntimeUi();
      showResult("Macro loaded");
    } else {
      showResult("No valid macro");
    }
    return;
  }
  if (strcasecmp(cmd, "PLAY") == 0) {
    m_player.play();
    showResult("Playback started");
    updateRuntimeUi();
    return;
  }
  if (strcasecmp(cmd, "STOP") == 0) {
    m_player.stop();
    showResult("Playback stopped");
    updateRuntimeUi();
    return;
  }
  if (strcasecmp(cmd, "LOOP") == 0) {
    unsigned count = 1;
    if (sscanf(arg, "%u", &count) != 1) {
      showResult("ERR LOOP <count>");
      return;
    }
    if (count > 1000) {
      count = 1000;
    }
    m_timeline.macro().loopCount = static_cast<uint16_t>(count);
    m_timeline.save();
    m_player.resetProgress();
    snprintf(result, sizeof(result), "LOOP %u", count);
    showResult(result);
    updateRuntimeUi();
    return;
  }
  if (strcasecmp(cmd, "COORDS") == 0) {
    const hid::Macro& macro = m_timeline.macro();
    for (uint8_t i = 0; i < hid::kPointCount; ++i) {
      Serial.printf("[HID] P%u %s %.3f %.3f\r\n", i,
                    macro.points[i].name, macro.points[i].x,
                    macro.points[i].y);
    }
    showResult("Coordinates printed");
    return;
  }

  snprintf(result, sizeof(result), "ERR unknown: %s", cmd);
  showResult(result);
}

void HidApp::printHelp() {
  Serial.println("[HID] commands:");
  Serial.println("  STATUS              BLE/订阅/堆/触摸状态");
  Serial.println("  MOV <nx> <ny>       归一化坐标 0..1，例如 MOV 0.5 0.5");
  Serial.println("  ABS <x> <y>         原始坐标 0..32767");
  Serial.println("  CLICK [ms]          当前指针位置点击（默认 60ms）");
  Serial.println("  HOLD <ms>           按下指定时长后松开");
  Serial.println("  CENTER              回到屏幕中心");
  Serial.println("  REL <dx> <dy> [w]   相对移动 -127..127");
  Serial.println("  RELEASE             立即松开所有按键");
  Serial.println("  ROTATE              画面顺时针旋转 90°");
  Serial.println("  BRIGHT <0..255>     设置并保存亮度");
  Serial.println("  SET <0..5> <x> <y>  设置并保存归一化点坐标");
  Serial.println("  TEST <0..5> [ms]    测试指定点");
  Serial.println("  TEMPLATE            加载三广告模板");
  Serial.println("  SAVE                保存宏和坐标");
  Serial.println("  LOAD                从 NVS 加载宏");
  Serial.println("  PLAY                回放宏");
  Serial.println("  STOP                停止并立即松开");
  Serial.println("  LOOP <count>        设置循环次数");
  Serial.println("  COORDS              打印六点坐标");
}

void HidApp::printStatus() {
#if CFG_PHYSICAL_PADS_ENABLE
  Serial.println("[PADS] STATUS transport=physical-pads count=5");
#endif
  if (!m_hidReady) {
    if (CFG_PHYSICAL_PADS_ENABLE == 0) {
      Serial.println("[HID] STATUS ble=disabled (CFG_HID_BLE_ENABLE=0)");
    }
  } else {
    const char* state = "disconnected";
    if (m_hid.isConnected()) {
      state = m_hid.isEncrypted() ? "connected-encrypted"
                                  : "connected-wait-auth";
    } else if (m_hid.isAdvertising()) {
      state = "advertising";
    }
    Serial.printf(
        "[HID] STATUS ble=%s connected=%d encrypted=%d bonded=%d adv=%d "
        "handle=%u\r\n",
        state, m_hid.isConnected() ? 1 : 0, m_hid.isEncrypted() ? 1 : 0,
        m_hid.isBonded() ? 1 : 0, m_hid.isAdvertising() ? 1 : 0,
        static_cast<unsigned>(m_hid.connHandle()));
    Serial.printf("[HID] reports absSub=%d relSub=%d disconnects=%d\r\n",
                  m_hid.absSubscribed() ? 1 : 0,
                  m_hid.relSubscribed() ? 1 : 0, m_hid.disconnectCount());
  }
  Serial.printf(
      "[HID] heap free=%u min=%u touchReady=%d pressed=%d\r\n",
      static_cast<unsigned>(ESP.getFreeHeap()),
      static_cast<unsigned>(ESP.getMinFreeHeap()), m_touchReady ? 1 : 0,
      m_touching ? 1 : 0);
  Serial.printf("[HID] lastCmd=%s\r\n", m_cmdText);
  Serial.printf(
      "[HID] player=%s rounds=%u/%u action=%u/%u elapsedMs=%lu nextMs=%lu\r\n",
      m_player.stateName(),
      static_cast<unsigned>(m_player.completedCycles()),
      static_cast<unsigned>(m_player.totalCycles()),
      m_player.isPlaying()
          ? static_cast<unsigned>(m_player.currentActionIndex() + 1)
          : 0,
      static_cast<unsigned>(m_timeline.macro().actionCount),
      static_cast<unsigned long>(m_player.elapsedMs()),
      static_cast<unsigned long>(m_player.remainingMs()));
}

void HidApp::updateBleUi() {
  const char* state = "off";
#if CFG_PHYSICAL_PADS_ENABLE
  state = "physical pads / 5 GPIO";
#else
  if (m_hidReady) {
    if (m_hid.isConnected()) {
      state = m_hid.isEncrypted() ? "connected / encrypted"
                                  : "connected / waiting auth";
    } else if (m_hid.isAdvertising()) {
      state = "advertising...";
    } else {
      state = "disconnected";
    }
  } else {
    state = "disabled (P1 shell)";
  }
#endif

  char buffer[128];
  snprintf(buffer, sizeof(buffer), "BLE: %s\nheap: %u KB", state,
           static_cast<unsigned>(ESP.getFreeHeap() / 1024));
  if (strcmp(buffer, m_statusText) != 0) {
    strncpy(m_statusText, buffer, sizeof(m_statusText) - 1);
    m_statusText[sizeof(m_statusText) - 1] = '\0';
    lv_label_set_text(m_statusLabel, m_statusText);
  }
}

void HidApp::updateRuntimeUi() {
  const bool playing = m_player.isPlaying();
  lv_label_set_text(m_playButtonLabel, playing ? "STOP" : "PLAY");
  const char* state = m_player.stateName();
  if (strcmp(state, "ready") == 0) {
    state = "READY";
  } else if (strcmp(state, "waiting") == 0) {
    state = "WAITING";
  } else if (strcmp(state, "moving") == 0) {
    state = "MOVING";
  } else if (strcmp(state, "holding") == 0) {
    state = "CLICKING";
  } else if (strcmp(state, "complete") == 0) {
    state = "COMPLETED";
  } else {
    state = "STOPPED";
  }
  lv_label_set_text(m_runLabel, state);

  lv_label_set_text_fmt(m_roundLabel, "Rounds completed: %u / %u",
                        static_cast<unsigned>(m_player.completedCycles()),
                        static_cast<unsigned>(m_player.totalCycles()));
  const uint16_t configuredRounds =
      m_timeline.macro().loopCount == 0 ? 1 : m_timeline.macro().loopCount;
  lv_label_set_text_fmt(m_roundButtonLabel, "ROUNDS: %u",
                        static_cast<unsigned>(configuredRounds));
  lv_label_set_text_fmt(m_waitButtonLabel, "WAIT: %us",
                        static_cast<unsigned>(currentAdWaitMs(
                                                  m_timeline.macro()) /
                                              1000));

  if (playing) {
    const hid::Macro& macro = m_timeline.macro();
    const uint8_t index = m_player.currentActionIndex();
    if (index < macro.actionCount &&
        macro.actions[index].point < hid::kPointCount) {
      const uint8_t point = macro.actions[index].point;
      lv_label_set_text_fmt(m_actionLabel, "Action %u/%u: P%u %s",
                            static_cast<unsigned>(index + 1),
                            static_cast<unsigned>(macro.actionCount), point,
                            macro.points[point].name);
    } else {
      lv_label_set_text(m_actionLabel, "Action: --");
    }
  } else if (strcmp(state, "COMPLETED") == 0) {
    lv_label_set_text(m_actionLabel, "Action: all steps complete");
  } else if (strcmp(state, "STOPPED") == 0) {
    lv_label_set_text(m_actionLabel, "Action: stopped");
  } else {
    lv_label_set_text(m_actionLabel, "Action: --");
  }

  char elapsed[16];
  formatDuration(elapsed, sizeof(elapsed), m_player.elapsedMs());
  lv_label_set_text_fmt(m_elapsedLabel, "Elapsed: %s", elapsed);

  if (playing) {
    char remaining[16];
    formatDuration(remaining, sizeof(remaining), m_player.remainingMs());
    lv_label_set_text_fmt(m_nextLabel, "Next step in: %s", remaining);
  } else {
    lv_label_set_text(m_nextLabel, "Next step in: --");
  }
}

void HidApp::showResult(const char* text) {
  strncpy(m_cmdText, text, sizeof(m_cmdText) - 1);
  m_cmdText[sizeof(m_cmdText) - 1] = '\0';
  Serial.printf("[HID] %s\r\n", m_cmdText);
}
