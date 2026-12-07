#include "app/HidApp.h"

#include <Arduino.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "board.h"

namespace {

constexpr int32_t kPointRowStartY = 158;
constexpr int32_t kPointRowSpacing = 31;
constexpr int32_t kPointRowHeight = 28;
constexpr int32_t kControlsY = 372;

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
  updatePointUi();
  updateBleUi();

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
  lv_obj_set_style_text_font(m_statusLabel, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(m_statusLabel, lv_color_white(), 0);
  lv_obj_align(m_statusLabel, LV_ALIGN_TOP_MID, 0, 58);

  m_touchLabel = lv_label_create(scr);
  lv_label_set_text(m_touchLabel, "Touch: --");
  lv_obj_set_width(m_touchLabel, 420);
  lv_obj_set_style_text_align(m_touchLabel, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(m_touchLabel, &lv_font_montserrat_18, 0);
  lv_obj_set_style_text_color(m_touchLabel, lv_color_hex(0xB8C2CC), 0);
  lv_obj_align(m_touchLabel, LV_ALIGN_TOP_MID, 0, 110);

  m_cmdLabel = lv_label_create(scr);
  lv_label_set_text(m_cmdLabel, "waiting for USB command");
  lv_obj_set_width(m_cmdLabel, 420);
  lv_obj_set_style_text_align(m_cmdLabel, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(m_cmdLabel, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(m_cmdLabel, lv_color_hex(0x7FE08A), 0);
  lv_obj_align(m_cmdLabel, LV_ALIGN_TOP_MID, 0, 135);

  for (uint8_t i = 0; i < hid::kPointCount; ++i) {
    const int32_t y = kPointRowStartY + i * kPointRowSpacing;
    lv_obj_t* row = lv_obj_create(scr);
    lv_obj_remove_style_all(row);
    lv_obj_set_pos(row, 28, y);
    lv_obj_set_size(row, 410, kPointRowHeight);
    lv_obj_set_style_radius(row, 8, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x10151A), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);

    m_pointLabels[i] = lv_label_create(row);
    lv_label_set_text(m_pointLabels[i], "--");
    lv_obj_set_style_text_font(m_pointLabels[i],
                               &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(m_pointLabels[i], lv_color_white(), 0);
    lv_obj_set_pos(m_pointLabels[i], 14, 5);

    lv_obj_t* test = lv_label_create(row);
    lv_label_set_text(test, "[TEST]");
    lv_obj_set_style_text_font(test, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(test, lv_color_hex(0x4CC2FF), 0);
    lv_obj_set_pos(test, 332, 5);
  }

  const char* controls[] = {"TEMPLATE", "PLAY", "STOP", "SAVE"};
  const int32_t controlX[] = {18, 128, 238, 348};
  for (uint8_t i = 0; i < 4; ++i) {
    lv_obj_t* button = lv_obj_create(scr);
    lv_obj_remove_style_all(button);
    lv_obj_set_pos(button, controlX[i], kControlsY);
    lv_obj_set_size(button, 100, 38);
    lv_obj_set_style_radius(button, 8, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x17364A), 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_t* label = lv_label_create(button);
    lv_label_set_text(label, controls[i]);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_center(label);
  }

  // 触摸位置指示点；松手后隐藏。
  m_dot = lv_obj_create(scr);
  lv_obj_remove_style_all(m_dot);
  lv_obj_set_size(m_dot, 18, 18);
  lv_obj_set_style_radius(m_dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(m_dot, lv_color_hex(0xFF4D5E), 0);
  lv_obj_set_style_bg_opa(m_dot, LV_OPA_COVER, 0);
  lv_obj_set_hidden(m_dot, true);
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
    if (m_touching) {
      m_touching = false;
      lv_obj_set_hidden(m_dot, true);
    }
    return;
  }

  m_display.mapTouchToScreen(x, y);
  if (m_touching && x == m_lastX && y == m_lastY) {
    return;
  }
  m_touching = true;
  m_lastX = x;
  m_lastY = y;

  const float nx = static_cast<float>(x) / (board::kWidth - 1);
  const float ny = static_cast<float>(y) / (board::kHeight - 1);
  lv_label_set_text_fmt(m_touchLabel, "Touch: %d, %d  (%.3f, %.3f)", x, y, nx,
                        ny);
  lv_obj_set_pos(m_dot, x - 9, y - 9);
  lv_obj_set_hidden(m_dot, false);
  pointHit(x, y);
}

bool HidApp::pointHit(int16_t x, int16_t y) {
  if (x >= 350 && x <= 438) {
    for (uint8_t i = 0; i < hid::kPointCount; ++i) {
      const int32_t rowY = kPointRowStartY + i * kPointRowSpacing;
      if (y >= rowY && y < rowY + kPointRowHeight) {
        m_player.testPoint(i);
        char result[80];
        snprintf(result, sizeof(result), "TEST P%u -> sent", i);
        showResult(result);
        return true;
      }
    }
  }

  if (y >= kControlsY && y <= kControlsY + 38) {
    if (x >= 18 && x <= 118) {
      m_timeline.resetTemplate();
      m_timeline.save();
      updatePointUi();
      showResult("Template loaded");
      return true;
    }
    if (x >= 128 && x <= 228) {
      m_player.play();
      showResult("Playback started");
      return true;
    }
    if (x >= 238 && x <= 338) {
      m_player.stop();
      showResult("Playback stopped");
      return true;
    }
    if (x >= 348 && x <= 448) {
      showResult(m_timeline.save() ? "Macro saved" : "ERR save failed");
      return true;
    }
  }
  return false;
}

void HidApp::updatePointUi() {
  const hid::Macro& macro = m_timeline.macro();
  for (uint8_t i = 0; i < hid::kPointCount; ++i) {
    lv_label_set_text_fmt(m_pointLabels[i], "P%u  %-9s  %.3f, %.3f",
                          i, macro.points[i].name, macro.points[i].x,
                          macro.points[i].y);
  }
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
    updatePointUi();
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
    m_timeline.resetTemplate();
    m_timeline.save();
    updatePointUi();
    showResult("3-ad template loaded");
    return;
  }
  if (strcasecmp(cmd, "SAVE") == 0) {
    showResult(m_timeline.save() ? "Macro saved" : "ERR save failed");
    return;
  }
  if (strcasecmp(cmd, "LOAD") == 0) {
    if (m_timeline.load()) {
      updatePointUi();
      showResult("Macro loaded");
    } else {
      showResult("No valid macro");
    }
    return;
  }
  if (strcasecmp(cmd, "PLAY") == 0) {
    m_player.play();
    showResult("Playback started");
    return;
  }
  if (strcasecmp(cmd, "STOP") == 0) {
    m_player.stop();
    showResult("Playback stopped");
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
    snprintf(result, sizeof(result), "LOOP %u", count);
    showResult(result);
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
      "[HID] heap free=%u min=%u touchReady=%d last=(%d,%d) pressed=%d\r\n",
      static_cast<unsigned>(ESP.getFreeHeap()),
      static_cast<unsigned>(ESP.getMinFreeHeap()), m_touchReady ? 1 : 0,
      m_lastX, m_lastY, m_touching ? 1 : 0);
  Serial.printf("[HID] lastCmd=%s\r\n", m_cmdText);
  Serial.printf("[HID] player=%s actionCount=%u loop=%u\r\n",
                m_player.stateName(), m_timeline.macro().actionCount,
                m_timeline.macro().loopCount);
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

void HidApp::showResult(const char* text) {
  strncpy(m_cmdText, text, sizeof(m_cmdText) - 1);
  m_cmdText[sizeof(m_cmdText) - 1] = '\0';
  if (m_cmdLabel != nullptr) {
    lv_label_set_text(m_cmdLabel, m_cmdText);
  }
  Serial.printf("[HID] %s\r\n", m_cmdText);
}
