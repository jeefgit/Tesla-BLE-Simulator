#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <esp_heap_caps.h>

#include "board.h"

namespace {

Arduino_ESP32QSPI* bus = nullptr;
Arduino_CO5300* display = nullptr;

struct TestColor {
  const char* name;
  uint16_t rgb565;
};

constexpr TestColor kColors[] = {
    {"RED", 0xF800},
    {"GREEN", 0x07E0},
    {"BLUE", 0x001F},
    {"WHITE", 0xFFFF},
};

constexpr uint32_t kColorDurationMs = 2000;
constexpr int32_t kBufferLines = 50;
uint16_t* pixelBuffer = nullptr;

void drawSolidColor(uint16_t color) {
  for (int32_t i = 0; i < board::kWidth * kBufferLines; ++i) {
    pixelBuffer[i] = color;
  }

  for (int32_t y = 0; y < board::kHeight; y += kBufferLines) {
    const int32_t lines =
        (board::kHeight - y < kBufferLines) ? board::kHeight - y
                                            : kBufferLines;
    display->draw16bitRGBBitmap(0, y, pixelBuffer, board::kWidth, lines);
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("[TEST] minimal CO5300 display test");
  Serial.println("[TEST] waiting 2 seconds for panel power-up");
  delay(2000);

  bus = new Arduino_ESP32QSPI(
      board::kLcdCs, board::kLcdPclk, board::kLcdSio0, board::kLcdSio1,
      board::kLcdSio2, board::kLcdSio3);
  display = new Arduino_CO5300(
      bus, board::kLcdReset, 0, board::kWidth, board::kHeight,
      board::kPanelOffsetX, board::kPanelOffsetY, 0, 0);

  if (!display->begin()) {
    Serial.println("[TEST] CO5300 initialization failed");
    return;
  }

  pixelBuffer = static_cast<uint16_t*>(heap_caps_malloc(
      board::kWidth * kBufferLines * sizeof(uint16_t),
      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (pixelBuffer == nullptr) {
    Serial.println("[TEST] PSRAM pixel buffer allocation failed");
    return;
  }
  Serial.printf("[TEST] PSRAM pixel buffer: %p\r\n", pixelBuffer);

  Serial.println("[TEST] waiting 2 seconds after panel init");
  delay(2000);
  display->displayOn();
  display->setBrightness(160);
  delay(100);
  Serial.println("[TEST] CO5300 initialized; cycling solid colors");
}

void loop() {
  if (display == nullptr) {
    delay(1000);
    return;
  }

  for (const TestColor& color : kColors) {
    Serial.printf("[TEST] %s\r\n", color.name);
    drawSolidColor(color.rgb565);
    delay(kColorDurationMs);
  }
}
