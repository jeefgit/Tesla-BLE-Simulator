#pragma once

#include <stddef.h>
#include <stdint.h>

// HID Report 定义（见 docs/DESIGN.md §4）
//   Report 1：绝对 X/Y，16 位，0..32767，4 字节
//   Report 7：按键 3 位 + 相对 dx/dy/wheel，4 字节
// iOS 会忽略 Report 1 里的按键，所以点击必须走 Report 7。

constexpr uint8_t kHidReportIdAbsolute = 1;
constexpr uint8_t kHidReportIdRelative = 7;

constexpr size_t kHidAbsReportSize = 4;  // x(le16) + y(le16)
constexpr size_t kHidRelReportSize = 4;  // buttons + dx + dy + wheel

extern uint8_t kHidReportMap[];
extern const size_t kHidReportMapSize;
