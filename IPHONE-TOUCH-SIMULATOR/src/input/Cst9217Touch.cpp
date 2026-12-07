#include "input/Cst9217Touch.h"

#include <Arduino.h>

namespace {

// 报告帧布局（15 字节）：
//   [0]      手指 0 头部：id = >>4，event = &0x0F
//   [1..3]   手指 0 坐标：x = ([1]<<4) | ([3]>>4), y = ([2]<<4) | ([3]&0x0F)
//   [4]      手势字节
//   [5]      手指数 & 0x7F
//   [6]      0xAB 校验标记
constexpr size_t kReportLength = 15;
constexpr uint8_t kAck = 0xAB;
constexpr uint8_t kEventContact = 0x06;
constexpr uint8_t kMaxFingerNum = 2;
constexpr uint32_t kPollIntervalMs = 10;
constexpr uint16_t kChipIdCst9217 = 0x9217;
constexpr uint16_t kChipIdCst9220 = 0x9220;

}  // namespace

bool Cst9217Touch::begin(TwoWire& wire, uint8_t address, int8_t rstPin,
                         int8_t intPin) {
  m_wire = &wire;
  m_address = address;
  m_rstPin = rstPin;
  m_intPin = intPin;

  if (m_rstPin >= 0) {
    pinMode(m_rstPin, OUTPUT);
    digitalWrite(m_rstPin, HIGH);
  }
  if (m_intPin >= 0) {
    pinMode(m_intPin, INPUT_PULLUP);
  }

  hardwareReset();
  if (!initController()) {
    return false;
  }
  m_ready = true;
  return true;
}

void Cst9217Touch::hardwareReset() {
  if (m_rstPin < 0) {
    return;
  }
  digitalWrite(m_rstPin, LOW);
  delay(10);
  digitalWrite(m_rstPin, HIGH);
  delay(100);
}

bool Cst9217Touch::writeBytes(const uint8_t* data, size_t length) {
  m_wire->beginTransmission(m_address);
  m_wire->write(data, length);
  return m_wire->endTransmission() == 0;
}

bool Cst9217Touch::writeThenRead(const uint8_t* writeData, size_t writeLength,
                                 uint8_t* readData, size_t readLength) {
  m_wire->beginTransmission(m_address);
  m_wire->write(writeData, writeLength);
  if (m_wire->endTransmission() != 0) {
    return false;
  }
  if (m_wire->requestFrom(m_address, static_cast<uint8_t>(readLength)) !=
      readLength) {
    return false;
  }
  for (size_t i = 0; i < readLength; ++i) {
    readData[i] = static_cast<uint8_t>(m_wire->read());
  }
  return true;
}

bool Cst9217Touch::initController() {
  delay(30);

  uint8_t write[2];
  uint8_t read[8] = {0};

  write[0] = 0xD1;
  write[1] = 0x01;
  if (!writeBytes(write, 2)) {
    Serial.println("[TOUCH] failed to enter command mode");
    return false;
  }
  delay(10);

  write[0] = 0xD1;
  write[1] = 0xFC;
  if (!writeThenRead(write, 2, read, 4)) {
    Serial.println("[TOUCH] failed to read firmware info");
    return false;
  }
  if (read[2] != 0xCA || read[3] != 0xCA) {
    Serial.printf("[TOUCH] checkcode mismatch %02X%02X\r\n", read[2], read[3]);
    return false;
  }

  write[0] = 0xD1;
  write[1] = 0xF8;
  if (!writeThenRead(write, 2, read, 4)) {
    Serial.println("[TOUCH] failed to read resolution");
    return false;
  }
  const uint16_t resX = static_cast<uint16_t>((read[1] << 8) | read[0]);
  const uint16_t resY = static_cast<uint16_t>((read[3] << 8) | read[2]);

  write[0] = 0xD2;
  write[1] = 0x04;
  if (!writeThenRead(write, 2, read, 4)) {
    Serial.println("[TOUCH] failed to read chip id");
    return false;
  }
  const uint16_t chipId = static_cast<uint16_t>((read[3] << 8) | read[2]);
  if (chipId != kChipIdCst9217 && chipId != kChipIdCst9220) {
    Serial.printf("[TOUCH] unexpected chip id 0x%04X\r\n", chipId);
    return false;
  }

  Serial.printf("[TOUCH] %s ready (res %ux%u)\r\n",
                chipId == kChipIdCst9217 ? "CST9217" : "CST9220", resX, resY);
  return true;
}

bool Cst9217Touch::poll(int16_t& x, int16_t& y) {
  if (!m_ready) {
    return false;
  }
  const uint32_t now = millis();
  if (m_lastPollMs != 0 && now - m_lastPollMs < kPollIntervalMs) {
    x = m_lastX;
    y = m_lastY;
    return m_lastPressed;
  }
  m_lastPollMs = now;

  uint8_t frame[kReportLength] = {0};
  const uint8_t readCmd[2] = {0xD0, 0x00};
  if (!writeThenRead(readCmd, 2, frame, kReportLength)) {
    if (++m_readErrors == 5) {
      Serial.println("[TOUCH] I2C read failed repeatedly");
    }
    x = m_lastX;
    y = m_lastY;
    return m_lastPressed;
  }
  m_readErrors = 0;
  const uint8_t ackCmd[3] = {0xD0, 0x00, kAck};
  writeBytes(ackCmd, 3);

  bool pressed = false;
  const bool coverGesture =
      (frame[4] & 0xF0) != 0 && (frame[4] >> 7) == 0x01;
  if (frame[6] == kAck && !coverGesture) {
    const uint8_t numPoints = frame[5] & 0x7F;
    if (numPoints > 0 && numPoints <= kMaxFingerNum &&
        (frame[0] & 0x0F) == kEventContact) {
      m_lastX = static_cast<int16_t>((frame[1] << 4) | (frame[3] >> 4));
      m_lastY = static_cast<int16_t>((frame[2] << 4) | (frame[3] & 0x0F));
      pressed = true;
    }
  }

  if (pressed != m_lastPressed) {
    Serial.printf("[TOUCH] %s x=%d y=%d\r\n", pressed ? "press" : "release",
                  m_lastX, m_lastY);
  }
  m_lastPressed = pressed;
  x = m_lastX;
  y = m_lastY;
  return pressed;
}
