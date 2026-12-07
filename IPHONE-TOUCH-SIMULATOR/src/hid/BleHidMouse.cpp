#include "hid/BleHidMouse.h"

#include <Arduino.h>
#include <NimBLEAdvertising.h>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include <NimBLEService.h>

#include "config.h"
#include "hid/HidReports.h"

// HID Report Map：
//   Report 1 = 绝对 X/Y（16 位，0..32767），4 字节
//   Report 7 = 按键 3 位 + 5 位 padding + dx/dy/wheel，4 字节
// 两个 Report 都放在同一个 Mouse / Application collection 下。
uint8_t kHidReportMap[] = {
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x02,        // Usage (Mouse)
    0xA1, 0x01,        // Collection (Application)

    // ---- Report 1: absolute pointer ----
    0x85, 0x01,        //   Report ID (1)
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x05, 0x01,        //     Usage Page (Generic Desktop)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x15, 0x00,        //     Logical Minimum (0)
    0x26, 0xFF, 0x7F,  //     Logical Maximum (32767)
    0x75, 0x10,        //     Report Size (16)
    0x95, 0x02,        //     Report Count (2)
    0x81, 0x02,        //     Input (Data, Variable, Absolute)
    0xC0,              //   End Collection (Physical)

    // ---- Report 7: buttons + relative dx/dy/wheel ----
    0x85, 0x07,        //   Report ID (7)
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x05, 0x09,        //     Usage Page (Button)
    0x19, 0x01,        //     Usage Minimum (1)
    0x29, 0x03,        //     Usage Maximum (3)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x01,        //     Logical Maximum (1)
    0x95, 0x03,        //     Report Count (3)
    0x75, 0x01,        //     Report Size (1)
    0x81, 0x02,        //     Input (Data, Variable, Absolute)
    0x95, 0x01,        //     Report Count (1)
    0x75, 0x05,        //     Report Size (5)
    0x81, 0x03,        //     Input (Constant, Variable, Absolute) padding
    0x05, 0x01,        //     Usage Page (Generic Desktop)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x09, 0x38,        //     Usage (Wheel)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x03,        //     Report Count (3)
    0x81, 0x06,        //     Input (Data, Variable, Relative)
    0xC0,              //   End Collection (Physical)

    0xC0               // End Collection (Application)
};
const size_t kHidReportMapSize = sizeof(kHidReportMap);

// ---------------------------------------------------------------------------
// 回调
// ---------------------------------------------------------------------------

class BleHidMouse::ServerCallbacks : public NimBLEServerCallbacks {
 public:
  explicit ServerCallbacks(BleHidMouse* owner) : m_owner(owner) {}

  void onConnect(NimBLEServer* server, NimBLEConnInfo& info) override {
    (void)server;
    m_owner->m_connected = true;
    m_owner->m_connHandle = info.getConnHandle();
    m_owner->m_encrypted = info.isEncrypted();
    m_owner->m_bonded = info.isBonded();
    HID_LOG("connected handle=%u encrypted=%d bonded=%d",
            static_cast<unsigned>(info.getConnHandle()),
            info.isEncrypted() ? 1 : 0, info.isBonded() ? 1 : 0);
  }

  void onDisconnect(NimBLEServer* server, NimBLEConnInfo& info,
                    int reason) override {
    (void)server;
    (void)info;
    m_owner->m_connected = false;
    m_owner->m_encrypted = false;
    m_owner->m_absSubscribed = false;
    m_owner->m_relSubscribed = false;
    m_owner->m_connHandle = 0;
    ++m_owner->m_disconnects;
    HID_LOG("disconnected reason=%d", reason);
    // 允许 iPhone 自动重连。
    m_owner->m_advertising = NimBLEDevice::startAdvertising();
    HID_LOG("advertising=%d", m_owner->m_advertising ? 1 : 0);
  }

  void onAuthenticationComplete(NimBLEConnInfo& info) override {
    m_owner->m_encrypted = info.isEncrypted();
    m_owner->m_bonded = info.isBonded();
    HID_LOG("auth bonded=%d encrypted=%d", info.isBonded() ? 1 : 0,
            info.isEncrypted() ? 1 : 0);
  }

 private:
  BleHidMouse* m_owner;
};

class BleHidMouse::ReportCallbacks : public NimBLECharacteristicCallbacks {
 public:
  ReportCallbacks(BleHidMouse* owner, bool absolute)
      : m_owner(owner), m_absolute(absolute) {}

  void onSubscribe(NimBLECharacteristic* characteristic,
                   NimBLEConnInfo& connInfo, uint16_t subValue) override {
    (void)characteristic;
    (void)connInfo;
    const bool subscribed = subValue != 0;
    if (m_absolute) {
      m_owner->m_absSubscribed = subscribed;
    } else {
      m_owner->m_relSubscribed = subscribed;
    }
    HID_LOG("report %u subscribed=%d (subValue=%u)",
            m_absolute ? kHidReportIdAbsolute : kHidReportIdRelative,
            subscribed ? 1 : 0, static_cast<unsigned>(subValue));
  }

 private:
  BleHidMouse* m_owner;
  bool m_absolute;
};

// ---------------------------------------------------------------------------
// BleHidMouse
// ---------------------------------------------------------------------------

bool BleHidMouse::begin(const char* deviceName) {
  if (!NimBLEDevice::init(deviceName)) {
    Serial.println("[HID] NimBLEDevice::init failed");
    return false;
  }

  // bonding + LE Secure Connections；先不做 MITM（无输入输出能力）。
  // 见 IMPLEMENTATION-HID.md §3.6：配对不稳定时优先保持这组参数。
  NimBLEDevice::setSecurityAuth(true, false, true);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

  m_server = NimBLEDevice::createServer();
  if (m_server == nullptr) {
    Serial.println("[HID] createServer failed");
    return false;
  }
  m_server->setCallbacks(new ServerCallbacks(this));

  m_hid = new NimBLEHIDDevice(m_server);
  m_hid->setManufacturer("Espressif");
  m_hid->setPnp(0x02, 0x303A, 0x0001, 0x0100);
  m_hid->setHidInfo(0x00, 0x02);  // country=0, normally connectable
  m_hid->setReportMap(kHidReportMap, static_cast<uint16_t>(kHidReportMapSize));

  // getInputReport 已经为 Report 特征设置 READ_ENC；CCCD 由 NimBLE 创建。
  m_reportAbs = m_hid->getInputReport(kHidReportIdAbsolute);
  m_reportRel = m_hid->getInputReport(kHidReportIdRelative);
  if (m_reportAbs == nullptr || m_reportRel == nullptr) {
    Serial.println("[HID] failed to create input reports");
    return false;
  }
  m_reportAbs->setCallbacks(new ReportCallbacks(this, true));
  m_reportRel->setCallbacks(new ReportCallbacks(this, false));

  if (!m_server->start()) {
    Serial.println("[HID] server start failed");
    return false;
  }

  auto* adv = NimBLEDevice::getAdvertising();
  if (adv == nullptr) {
    Serial.println("[HID] advertising unavailable");
    return false;
  }
  adv->addServiceUUID(m_hid->getHidService()->getUUID());  // 0x1812
  adv->setAppearance(HID_MOUSE);                           // 0x03C2
  adv->setName(deviceName);
  adv->enableScanResponse(true);
  adv->setMinInterval(0x20);
  adv->setMaxInterval(0x40);

  m_advertising = NimBLEDevice::startAdvertising();
  HID_LOG("device=%s reportMap=%u bytes advertising=%d", deviceName,
          static_cast<unsigned>(kHidReportMapSize),
          m_advertising ? 1 : 0);
  return m_advertising;
}

bool BleHidMouse::notifyAbs(uint16_t x, uint16_t y) {
  if (!m_connected || m_reportAbs == nullptr) {
    return false;
  }
  uint8_t buf[kHidAbsReportSize] = {
      static_cast<uint8_t>(x & 0xFF), static_cast<uint8_t>(x >> 8),
      static_cast<uint8_t>(y & 0xFF), static_cast<uint8_t>(y >> 8)};
  m_reportAbs->setValue(buf, sizeof(buf));
  return m_reportAbs->notify();
}

bool BleHidMouse::notifyRel(uint8_t buttons, int8_t dx, int8_t dy,
                            int8_t wheel) {
  if (!m_connected || m_reportRel == nullptr) {
    return false;
  }
  uint8_t buf[kHidRelReportSize] = {buttons, static_cast<uint8_t>(dx),
                                    static_cast<uint8_t>(dy),
                                    static_cast<uint8_t>(wheel)};
  m_reportRel->setValue(buf, sizeof(buf));
  return m_reportRel->notify();
}

void BleHidMouse::releaseAll() {
  if (m_connected && m_reportRel != nullptr) {
    notifyRel(0, 0, 0, 0);
  }
}
