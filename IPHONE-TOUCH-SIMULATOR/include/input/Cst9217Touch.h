#pragma once

#include <stddef.h>
#include <stdint.h>

#include <Wire.h>

// CST9217（Hynitron）触摸控制器驱动，协议与 Waveshare BSP 的
// TouchDrvCST92xx 一致。只做轮询式单点读取，不注册 LVGL 触摸输入。
class Cst9217Touch {
 public:
  bool begin(TwoWire& wire, uint8_t address, int8_t rstPin, int8_t intPin);

  // 轮询一次触摸状态。返回 true 表示有手指按下，坐标为面板原始方向。
  bool poll(int16_t& x, int16_t& y);

 private:
  bool writeBytes(const uint8_t* data, size_t length);
  bool writeThenRead(const uint8_t* writeData, size_t writeLength,
                     uint8_t* readData, size_t readLength);
  void hardwareReset();
  bool initController();

  TwoWire* m_wire = nullptr;
  uint8_t m_address = 0x5A;
  int8_t m_rstPin = -1;
  int8_t m_intPin = -1;
  bool m_ready = false;
  bool m_lastPressed = false;
  int16_t m_lastX = 0;
  int16_t m_lastY = 0;
  uint32_t m_lastPollMs = 0;
  uint8_t m_readErrors = 0;
};
