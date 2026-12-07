#pragma once

#include <stdint.h>

#include <NimBLECharacteristic.h>
#include <NimBLEServer.h>

class NimBLEHIDDevice;

// BLE HID 鼠标（HID over GATT，0x1812）。
// 只暴露文档要求的 Report 1/7，负责配对、加密、广播与通知发送。
class BleHidMouse {
 public:
  bool begin(const char* deviceName);
  bool isConnected() const { return m_connected; }
  bool isEncrypted() const { return m_encrypted; }
  bool isBonded() const { return m_bonded; }
  bool isAdvertising() const { return m_advertising; }
  uint16_t connHandle() const { return m_connHandle; }
  int disconnectCount() const { return m_disconnects; }

  // 订阅状态只用于 STATUS 诊断（NimBLE 2.5 没有 getSubscribedCount）。
  bool absSubscribed() const { return m_absSubscribed; }
  bool relSubscribed() const { return m_relSubscribed; }

  bool notifyAbs(uint16_t x, uint16_t y);
  bool notifyRel(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel);
  void releaseAll();

 private:
  class ServerCallbacks;
  class ReportCallbacks;
  friend class ServerCallbacks;
  friend class ReportCallbacks;

  NimBLEServer* m_server = nullptr;
  NimBLEHIDDevice* m_hid = nullptr;
  NimBLECharacteristic* m_reportAbs = nullptr;
  NimBLECharacteristic* m_reportRel = nullptr;

  bool m_connected = false;
  bool m_encrypted = false;
  bool m_bonded = false;
  bool m_advertising = false;
  bool m_absSubscribed = false;
  bool m_relSubscribed = false;
  uint16_t m_connHandle = 0;
  int m_disconnects = 0;
};
