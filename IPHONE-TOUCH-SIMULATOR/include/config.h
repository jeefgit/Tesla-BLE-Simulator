#pragma once

#include <Arduino.h>

// ---------------------------------------------------------------------------
// iPhone 触控模拟器（BLE HID）配置
// 见 IPHONE-TOUCH-SIMULATOR/docs/IMPLEMENTATION-HID.md
// ---------------------------------------------------------------------------

// 0 = 仅显示 + 触摸
// 1 = 启动 NimBLE HID 服务与广播（默认）
#ifndef CFG_HID_BLE_ENABLE
#define CFG_HID_BLE_ENABLE 1
#endif

// 0 = BLE HID（首选）；1 = 5 路 GPIO 开漏物理触点（备用）。
#ifndef CFG_PHYSICAL_PADS_ENABLE
#define CFG_PHYSICAL_PADS_ENABLE 0
#endif

// iPhone「辅助触控 → 蓝牙设备」里看到的名称。
#define CFG_HID_DEVICE_NAME "iPhoneTap"

// Report 1 的绝对坐标满量程（16 位有符号上限）。
#define CFG_HID_ABS_MAX 32767

// 移动后等待 iOS 处理指针位置再点击。
#define CFG_HID_MOVE_SETTLE_MS 100

// 默认按下时长。
#define CFG_HID_CLICK_HOLD_MS 60

// 串口 / 触摸轮询节流。
#define CFG_HID_TOUCH_POLL_MS 30
#define CFG_HID_STATUS_MS 500

// 串口命令行最大长度（含结尾 0）。
#define CFG_HID_LINE_MAX 96

#if CFG_HID_BLE_ENABLE
#define HID_LOG(fmt, ...) Serial.printf("[HID] " fmt "\r\n", ##__VA_ARGS__)
#else
#define HID_LOG(fmt, ...) \
  do {                    \
  } while (0)
#endif
