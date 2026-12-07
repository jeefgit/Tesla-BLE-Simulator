#include "display/RoundDisplay.h"

#include <Arduino_GFX_Library.h>
#include <Preferences.h>
#include <esp_heap_caps.h>

#include <cstring>

#include "board.h"

namespace {

Arduino_CO5300* s_gfx = nullptr;
bool s_brightnessReady = false;

// 与仪表固件共用同一份 NVS，切回仪表后旋转/亮度保持不变（文档 P1 要求）。
constexpr char kPrefsNamespace[] = "display";
constexpr char kPrefsRotationKey[] = "rot";
constexpr char kPrefsBrightnessKey[] = "bri";

uint32_t getLvglTick() { return millis(); }

// CO5300 的 CASET/PASET 窗口按 2 像素对齐更稳。
void roundInvalidArea(lv_event_t* event) {
  auto* area = static_cast<lv_area_t*>(lv_event_get_param(event));
  if (area == nullptr) {
    return;
  }
  area->x1 &= ~1;
  area->y1 &= ~1;
  area->x2 |= 1;
  area->y2 |= 1;
}

}  // namespace

bool RoundDisplay::begin() {
  auto* bus = new Arduino_ESP32QSPI(
      board::kLcdCs, board::kLcdPclk, board::kLcdSio0, board::kLcdSio1,
      board::kLcdSio2, board::kLcdSio3);
  m_gfx = new Arduino_CO5300(bus, board::kLcdReset, 0, board::kWidth,
                             board::kHeight, board::kPanelOffsetX,
                             board::kPanelOffsetY, 0, 0);
  s_gfx = m_gfx;
  m_width = board::kWidth;
  m_height = board::kHeight;
  m_touchFlipX = board::kTouchFlipX;
  m_touchFlipY = board::kTouchFlipY;

  if (!m_gfx->begin()) {
    Serial.println("[DISP] CO5300 begin failed");
    return false;
  }

  // 面板上电后 GRAM 是随机内容，先静音并清黑。
  m_gfx->setBrightness(0);
  m_gfx->fillScreen(0x0000);

  lv_init();
  lv_tick_set_cb(getLvglTick);
  m_display = lv_display_create(board::kWidth, board::kHeight);
  if (m_display == nullptr) {
    Serial.println("[DISP] lv_display_create failed");
    return false;
  }

  // 绘制缓冲放 PSRAM，把内部 SRAM 留给 NimBLE。
  constexpr uint32_t kBufferLines = 50;
  const uint32_t bufferBytes =
      static_cast<uint32_t>(board::kWidth) * kBufferLines * sizeof(uint16_t);
  m_drawBuffer =
      heap_caps_malloc(bufferBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (m_drawBuffer == nullptr) {
    m_drawBuffer =
        heap_caps_malloc(bufferBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  }
  if (m_drawBuffer == nullptr) {
    Serial.println("[DISP] draw buffer allocation failed");
    return false;
  }

  m_rotateBuffer =
      heap_caps_malloc(bufferBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (m_rotateBuffer == nullptr) {
    m_rotateBuffer =
        heap_caps_malloc(bufferBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  }
  if (m_rotateBuffer == nullptr) {
    Serial.println("[DISP] rotation buffer unavailable");
  }

  Preferences prefs;
  if (prefs.begin(kPrefsNamespace, true)) {
    m_rotation = prefs.getUChar(kPrefsRotationKey, 0) & 0x03;
    m_brightness = clampBrightness(
        prefs.getUChar(kPrefsBrightnessKey, kDefaultBrightness));
    prefs.end();
  }
  Serial.printf("[DISP] rotation=%u deg (touchFlipX=%d touchFlipY=%d)\r\n",
                static_cast<unsigned>(m_rotation) * 90, m_touchFlipX ? 1 : 0,
                m_touchFlipY ? 1 : 0);

  // 与已验证的仪表固件保持一致：先在亮度为 0 时清屏，等第一帧 UI
  // 实际写入 GRAM 后，再由 flushArea 恢复用户亮度，避免黑屏/旧帧闪烁。
  s_brightnessReady = false;
  Serial.printf("[DISP] brightness restore deferred: %u\r\n",
                static_cast<unsigned>(m_brightness));

  lv_display_set_user_data(m_display, this);
  lv_display_set_color_format(m_display, LV_COLOR_FORMAT_RGB565);
  lv_display_set_flush_cb(m_display, RoundDisplay::flush);
  lv_display_set_buffers(m_display, m_drawBuffer, nullptr, bufferBytes,
                         LV_DISPLAY_RENDER_MODE_PARTIAL);
  Serial.printf("[DISP] lv_display_set_buffers done, buf=%p size=%u\r\n",
                m_drawBuffer, static_cast<unsigned>(bufferBytes));
  lv_display_add_event_cb(m_display, roundInvalidArea,
                          LV_EVENT_INVALIDATE_AREA, nullptr);
  lv_display_set_default(m_display);
  return true;
}

void RoundDisplay::loop() { lv_timer_handler(); }

void RoundDisplay::rotateClockwise() {
  if (m_rotateBuffer == nullptr) {
    return;
  }
  m_rotation = static_cast<uint8_t>((m_rotation + 1) & 0x03);
  Serial.printf("[DISP] rotation -> %u deg\r\n",
                static_cast<unsigned>(m_rotation) * 90);
  Preferences prefs;
  if (prefs.begin(kPrefsNamespace, false)) {
    prefs.putUChar(kPrefsRotationKey, m_rotation);
    prefs.end();
  }
  if (m_display != nullptr) {
    lv_obj_invalidate(lv_screen_active());
  }
}

void RoundDisplay::blitRotated(const uint16_t* src, uint16_t* dst,
                               int32_t width, int32_t height) const {
  switch (m_rotation) {
    case 1:  // 顺时针 90°: (sx, sy) -> (height - 1 - sy, sx)
      for (int32_t sy = 0; sy < height; ++sy) {
        const uint16_t* row = src + sy * width;
        for (int32_t sx = 0; sx < width; ++sx) {
          dst[sx * height + (height - 1 - sy)] = row[sx];
        }
      }
      break;
    case 2:  // 180°: (sx, sy) -> (width - 1 - sx, height - 1 - sy)
      for (int32_t sy = 0; sy < height; ++sy) {
        for (int32_t sx = 0; sx < width; ++sx) {
          dst[(height - 1 - sy) * width + (width - 1 - sx)] =
              src[sy * width + sx];
        }
      }
      break;
    case 3:  // 顺时针 270°: (sx, sy) -> (sy, width - 1 - sx)
      for (int32_t sy = 0; sy < height; ++sy) {
        for (int32_t sx = 0; sx < width; ++sx) {
          dst[(width - 1 - sx) * height + sy] = src[sy * width + sx];
        }
      }
      break;
    default:
      std::memcpy(dst, src,
                  static_cast<size_t>(width) * height * sizeof(uint16_t));
      break;
  }
}

void RoundDisplay::flush(lv_display_t* display, const lv_area_t* area,
                         uint8_t* pixelMap) {
  auto* self = static_cast<RoundDisplay*>(lv_display_get_user_data(display));
  if (self == nullptr) {
    lv_display_flush_ready(display);
    return;
  }
  self->flushArea(display, area, pixelMap);
}

void RoundDisplay::flushArea(lv_display_t* display, const lv_area_t* area,
                             uint8_t* pixelMap) {
  if (s_gfx == nullptr) {
    lv_display_flush_ready(display);
    return;
  }

  int32_t x = area->x1;
  int32_t y = area->y1;
  int32_t width = area->x2 - area->x1 + 1;
  int32_t height = area->y2 - area->y1 + 1;
  uint16_t* pixels = reinterpret_cast<uint16_t*>(pixelMap);

  if (pixelMap == nullptr) {
    lv_display_flush_ready(display);
    return;
  }

  if (m_rotation != 0 && m_rotateBuffer != nullptr) {
    blitRotated(pixels, static_cast<uint16_t*>(m_rotateBuffer), width, height);
    switch (m_rotation) {
      case 1:
        x = m_height - area->y2 - 1;
        y = area->x1;
        break;
      case 2:
        x = m_width - area->x2 - 1;
        y = m_height - area->y2 - 1;
        break;
      case 3:
        x = area->y1;
        y = m_width - area->x2 - 1;
        break;
      default:
        break;
    }
    if ((m_rotation & 1) != 0) {
      const int32_t swapped = width;
      width = height;
      height = swapped;
    }
    pixels = static_cast<uint16_t*>(m_rotateBuffer);
  }

  s_gfx->draw16bitRGBBitmap(x, y, pixels, width, height);
  if (!s_brightnessReady) {
    s_brightnessReady = true;
    s_gfx->setBrightness(m_brightness);
  }
  lv_display_flush_ready(display);
}

void RoundDisplay::setBrightness(uint8_t brightness) {
  brightness = clampBrightness(brightness);
  if (brightness == m_brightness) {
    return;
  }
  m_brightness = brightness;
  if (s_brightnessReady && s_gfx != nullptr) {
    s_gfx->setBrightness(brightness);
  }
}

void RoundDisplay::saveBrightness() {
  Preferences prefs;
  if (prefs.begin(kPrefsNamespace, false)) {
    prefs.putUChar(kPrefsBrightnessKey, m_brightness);
    prefs.end();
  }
}

void RoundDisplay::mapTouchToScreen(int16_t& x, int16_t& y) const {
  const int32_t px = m_touchFlipX ? m_width - 1 - x : x;
  const int32_t py = m_touchFlipY ? m_height - 1 - y : y;
  switch (m_rotation) {
    case 1:
      x = static_cast<int16_t>(py);
      y = static_cast<int16_t>(m_height - 1 - px);
      break;
    case 2:
      x = static_cast<int16_t>(m_width - 1 - px);
      y = static_cast<int16_t>(m_height - 1 - py);
      break;
    case 3:
      x = static_cast<int16_t>(m_width - 1 - py);
      y = static_cast<int16_t>(px);
      break;
    default:
      x = static_cast<int16_t>(px);
      y = static_cast<int16_t>(py);
      break;
  }
  if (x < 0) {
    x = 0;
  } else if (x >= static_cast<int16_t>(m_width)) {
    x = static_cast<int16_t>(m_width - 1);
  }
  if (y < 0) {
    y = 0;
  } else if (y >= static_cast<int16_t>(m_height)) {
    y = static_cast<int16_t>(m_height - 1);
  }
}
