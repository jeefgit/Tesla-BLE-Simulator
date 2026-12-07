#pragma once

// Waveshare ESP32-S3-Touch-AMOLED-1.75-B (SKU 31262) 板级定义。
// 数值与 ESP32-S3-ROUND-DISPLAY/include/platform/boards 中的板级配置一致，
// 这里只保留 HID 固件需要的显示 / 触摸 / I2C 引脚。

namespace board {

constexpr char kName[] = "Waveshare ESP32-S3-Touch-AMOLED-1.75-B";

constexpr int kWidth = 466;
constexpr int kHeight = 466;
// 466 px 玻璃位于 CO5300 480 px RAM 的第 6 列起。
constexpr int kPanelOffsetX = 6;
constexpr int kPanelOffsetY = 0;

// CO5300 QSPI
constexpr int kLcdSio0 = 4;
constexpr int kLcdSio1 = 5;
constexpr int kLcdSio2 = 6;
constexpr int kLcdSio3 = 7;
constexpr int kLcdPclk = 38;
constexpr int kLcdCs = 12;
constexpr int kLcdReset = 39;

// 板载 I2C（触摸 CST9217 / 其它外设共用）
constexpr int kI2cSda = 15;
constexpr int kI2cScl = 14;
constexpr uint8_t kTouchAddress = 0x5A;
constexpr int kTouchReset = 40;
constexpr int kTouchInt = 11;

// 实测：触摸 X/Y 两个轴都相对屏幕旋转了 180°。
constexpr bool kTouchFlipX = true;
constexpr bool kTouchFlipY = true;

}  // namespace board
