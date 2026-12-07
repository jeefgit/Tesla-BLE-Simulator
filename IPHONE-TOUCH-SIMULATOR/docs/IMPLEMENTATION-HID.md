# HID 模式实施文档（小圆屏临时改造）

> 关联设计：[DESIGN.md](DESIGN.md)（方案 A：BLE HID）
> 目标：把现有 Waveshare ESP32-S3-Touch-AMOLED-1.75-B 临时刷成 **BLE HID 鼠标控制器**，用 5 个固定点完成“技能 → 3 个 10 s 广告 → 关闭”的流程。
> 方式：**分部实施，每阶段独立验证、独立回滚**。
> 约束：不新增硬件；不修改 `ESP32-S3-ROUND-DISPLAY/platformio.ini`；不自动编译，编译/烧录由你执行。

---

## 0. 总体阶段

| 阶段 | 内容 | 关键风险 | 预计 |
| --- | --- | --- | --- |
| P0 | 备份、回滚、基线确认 | 刷坏后无法恢复 | 0.5 h |
| P1 | 编译开关 + HID 空壳 UI | 影响原仪表固件 | 0.5–1 d |
| P2 | BLE HID 服务 + 加密配对 | 指针不出现 | 1 d |
| P3 | 绝对指针 + 点击（串口） | iOS 不支持绝对坐标 | 1 d |
| P3B | 相对指针兜底（仅当 P3 失败） | 校准工作量大 | 1–2 d |
| P4 | 5 点 UI + 单点测试 | 坐标不准/点不中 | 1–2 d |
| P5 | 录制/回放 + 三广告模板 | 时序错位 | 2–3 d |
| P6 | 稳定性 + 回滚验证 | 断连/指针漂移 | 1 d |

**阶段门禁**：每个阶段有“通过标准”，不通过不进入下一阶段。每阶段结束保存：
- 一份可烧录的 `firmware.bin`
- 测试记录（成功/失败次数、iOS 版本、设置）
- git 提交或至少一个 diff 备份

---

## 1. 阶段 P0：备份与回滚（先做，别跳）

### 1.1 目标

确保随时能回到现在的特斯拉仪表固件，且不丢 NVS 配置。

### 1.2 操作

1. 记录当前状态：
   - `git log -1` / 当前分支；
   - `ESP32-S3-ROUND-DISPLAY/include/fw_version.h` 的版本号；
   - 当前屏幕旋转角度、亮度（NVS `display`）。
2. 保存当前可烧录固件：
   ```powershell
   cd ESP32-S3-ROUND-DISPLAY
   pio run
   Copy-Item .pio\build\waveshare_esp32_s3\firmware.bin ..\IPHONE-TOUCH-SIMULATOR\backup\tesla-dashboard-baseline.bin
   ```
   若目录不存在先创建。
3. 确认烧录链路可用（现在还没改代码）：
   ```powershell
   pio run -t upload
   pio device monitor
   ```
4. 记录设备进入下载模式的方法：
   - 正常：USB 连接，`pio run -t upload`；
   - 异常：按住 BOOT（GPIO0）再上电/复位，进入 ROM 下载模式后再 upload。
5. **不要执行** `pio run -t erase` / `esptool erase_flash`，会清 NVS。
6. iPhone 侧准备：
   - 设置 → 辅助功能 → 触控 → 辅助触控 → 打开；
   - 记录 iOS 版本；
   - 准备一个蓝牙鼠标（可选）先验证辅助触控本身可用。

### 1.3 通过标准

- [ ] 能重新烧录当前固件并正常启动仪表；
- [ ] 备份的 `firmware.bin` 可用；
- [ ] 知道 BOOT 下载模式怎么进；
- [ ] iPhone 辅助触控能开启。

### 1.4 回滚

```powershell
cd ESP32-S3-ROUND-DISPLAY
# 恢复 config.h 的 CFG_APP_MODE_HID = 0 后
pio run -t upload
```

---

## 2. 阶段 P1：编译开关 + HID 空壳（不碰 BLE）

### 2.1 目标

证明“同一套工程可以切到 HID 模式”，并复用显示/触摸，不初始化特斯拉 BLE。

### 2.2 改动文件

| 文件 | 改动 |
| --- | --- |
| `include/config.h` | 新增 `#define CFG_APP_MODE_HID 1`（先临时设 1） |
| `src/main.cpp` | 按开关包含/创建 `DashboardApp` 或 `HidApp` |
| `include/app/HidApp.h` | 新增 |
| `src/app/HidApp.cpp` | 新增：显示 + 触摸 + 简单 UI |

### 2.3 代码骨架

`include/config.h`：

```cpp
// 1 = HID 遥控模式；0 = 特斯拉仪表
#define CFG_APP_MODE_HID 1
```

`src/main.cpp`：

```cpp
#include <Arduino.h>
#include "config.h"

#if CFG_APP_MODE_HID
#include "app/HidApp.h"
HidApp app;
#else
#include "app/DashboardApp.h"
DashboardApp app;
#endif

void setup() {
  Serial.setRxBufferSize(8192);
  Serial.begin(115200);
  delay(200);
#if CFG_APP_MODE_HID
  Serial.println("ESP32-S3 HID controller starting");
#else
  Serial.println("ESP32-S3 round dashboard starting");
#endif
  app.begin();
}

void loop() {
  app.loop();
  delay(5);
}
```

`HidApp::begin()` 最小流程：

```cpp
bool HidApp::begin() {
  if (!m_display.begin()) return false;       // 初始化 LVGL + CO5300
  m_display.setBrightness(180);

  Wire.begin(15, 14);                          // 板载 I2C：SDA15 / SCL14
  Wire.setClock(100000);
  m_touch.begin(Wire, 0x5A, 40, 11);           // CST9217，RESET40 / INT11

  buildUi();                                   // 只显示 "HID MODE" + 触摸坐标
  return true;
}
```

`HidApp::loop()`：

```cpp
void HidApp::loop() {
  m_display.loop();                            // lv_timer_handler
  pollTouch();                                 // 30 ms 节流
  // 暂不初始化 NimBLE
}
```

触摸读取要点（沿用现有手动轮询，不注册 LVGL indev）：

```cpp
int16_t x = 0, y = 0;
bool pressed = m_touch.poll(x, y);
m_display.mapTouchToScreen(x, y);              // 面板坐标 → LVGL 坐标
```

### 2.4 验证

1. 编译/烧录（你执行）：
   ```powershell
   cd ESP32-S3-ROUND-DISPLAY
   pio run -t upload
   pio device monitor
   ```
2. 屏幕应显示 HID 空壳页面，不再连接车辆。
3. 用手指点屏幕，串口/界面显示触摸坐标。
4. 连续上电 10 次，不崩溃。
5. 观察 `free heap`，应 > 100 KB（仅显示 + 触摸，无 Tesla BLE）。

### 2.5 通过标准

- [ ] HID 模式能启动、显示、触摸；
- [ ] 特斯拉 BLE 没有初始化（串口无 Tesla 日志）；
- [ ] 屏幕旋转与触摸坐标一致（如不一致，先按 BOOT 转回 0°，或修 `mapTouchToScreen` 调用）；
- [ ] 连续 10 次启动正常。

### 2.6 失败处理

- 黑屏：检查 `RoundDisplay::begin()` 返回值、PSRAM 分配、USB 供电；
- 触摸无坐标：检查 `Wire.begin(15,14)`、触摸复位 GPIO40、地址 0x5A；
- 屏幕方向不对：先在原仪表模式按 BOOT 把旋转归 0，再刷 HID；NVS 的 `display/rot` 会被复用；
- 想回退：`CFG_APP_MODE_HID 0` → `pio run -t upload`。

> 注意：改 `config.h` 会触发全量重编（LVGL/Arduino_GFX），约 10–17 分钟。P1 设成 1 后，后续阶段尽量不再改这个宏。

---

## 3. 阶段 P2：BLE HID 服务 + 配对（先不要点击）

### 3.1 目标

让 iPhone 在“辅助触控 → 蓝牙设备”里看到 `iPhoneTap`，能配对，并且连接保持稳定。

### 3.2 改动文件

| 文件 | 内容 |
| --- | --- |
| `include/hid/BleHidMouse.h` | HID 服务封装 |
| `src/hid/BleHidMouse.cpp` | NimBLE 初始化、Report Map、加密、广播 |
| `include/hid/HidReports.h` | Report 1/7 的字节定义 |
| `src/app/HidApp.cpp` | 初始化 `m_hid`，UI 显示连接状态 |

### 3.3 实现要点

使用工程里已有的 **NimBLE-Arduino 2.5.1**，它自带 `NimBLEHIDDevice`：

```cpp
NimBLEDevice::init("iPhoneTap");
NimBLEDevice::setSecurityAuth(true, false, true);  // bonding + SC，先不做 MITM
NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

auto* server = NimBLEDevice::createServer();
server->setCallbacks(&m_serverCb);
NimBLEHIDDevice hid(server);
hid.setManufacturer("Espressif");
hid.setPnp(0x02, 0x303A, 0x0001, 0x0100);
hid.setHidInfo(0x00, 0x02);                       // country=0, normally connectable
hid.setReportMap(kReportMap, sizeof(kReportMap));

m_reportAbs = hid.getInputReport(1);              // 绝对 X/Y
m_reportRel = hid.getInputReport(7);              // 相对 + 按键
```

Report Map 同时包含：

- **Report 1**：绝对 X/Y，16 位，0–32767；
- **Report 7**：按键 3 位 + 相对 dx/dy/wheel。

广播：

```cpp
auto* adv = NimBLEDevice::getAdvertising();
adv->addServiceUUID(hid.getHidService()->getUUID());   // 0x1812
adv->setAppearance(HID_MOUSE);                          // 0x03C2
adv->start();
```

连接回调里打印：

```cpp
void onConnect(NimBLEServer* s, NimBLEConnInfo& info) {
  Serial.printf("[HID] connected handle=%d\n", info.getConnHandle());
}
void onDisconnect(NimBLEServer* s, NimBLEConnInfo& info, int reason) {
  Serial.printf("[HID] disconnected reason=%d\n", reason);
  NimBLEDevice::startAdvertising();                     // 允许重连
}
void onAuthenticationComplete(NimBLEConnInfo& info) {
  Serial.printf("[HID] auth bonded=%d encrypted=%d\n",
                info.isBonded(), info.isEncrypted());
}
```

### 3.4 关键检查

1. **加密**：HID Report 特征必须要求加密。`NimBLEHIDDevice::getInputReport()` 已经加了 `READ_ENC`；如果配对后指针仍不出现，检查 CCCD 权限，必要时改成自定义 HID 服务或给 0x2902 加 `WRITE_ENC`。
2. **配对入口**：iPhone 设置 → 辅助功能 → 触控 → 辅助触控 → 设备 → 蓝牙设备 → `iPhoneTap`。不要从“设置 → 蓝牙”配对。
3. **广播**：串口应打印 advertising 已启动；iPhone 能看到设备。
4. **连接间隔**：iOS 通常 11–15 ms，无需手动设置。
5. **NVS**：NimBLE 的 bond 信息会存 NVS；如果反复配对失败，先在 iPhone“忽略此设备”，再重启板子。

### 3.5 验证

- [ ] iPhone 辅助触控列表出现 `iPhoneTap`；
- [ ] 配对弹窗出现并成功；
- [ ] 串口打印 `connected` + `encrypted=1`；
- [ ] 断开/重连 10 次，能自动重新广播；
- [ ] 板子重启后，iPhone 能重连（或重新点一下设备）。

### 3.6 失败处理

| 现象 | 排查 |
| --- | --- |
| iPhone 搜不到 | 广播未启动、名字为空、服务 UUID 未加、板子未上电 |
| 能配对但辅助触控一直转圈 | 从“设置→蓝牙”配对了；忽略设备，改从辅助触控配对 |
| 配对成功但很快断开 | 安全参数不匹配；先用 `setSecurityAuth(true,false,true)` |
| 指针不出现 | 先进入 P3 发一次 Report 1；同时检查加密/CCCD |

> P2 结束时，指针可能还没出现，这是正常的：iOS 要收到 Report 才会显示指针。

---

## 4. 阶段 P3：绝对指针 + 点击（串口验证）

### 4.1 目标

用串口命令把指针移到屏幕任意位置并点击，确认 iPhone 16 Pro Max 是否支持绝对坐标。

### 4.2 改动文件

| 文件 | 内容 |
| --- | --- |
| `include/hid/Pointer.h` | 绝对/相对定位、点击时序 |
| `src/hid/Pointer.cpp` | Report 1/7 发送 |
| `src/app/HidApp.cpp` | 串口命令解析 |

### 4.3 命令

```text
STATUS              打印 BLE 状态、订阅数、free heap
MOV <x> <y>         归一化坐标 0..1，例如 MOV 0.5 0.5
ABS <x> <y>         原始坐标 0..32767
CLICK               在当前指针位置点击（60 ms）
HOLD <ms>           按下指定时长再松开
CENTER              回到屏幕中心
```

### 4.4 发送逻辑

```cpp
void Pointer::moveAbs(float nx, float ny) {
  uint16_t x = (uint16_t)lroundf(constrain(nx, 0.f, 1.f) * 32767.f);
  uint16_t y = (uint16_t)lroundf(constrain(ny, 0.f, 1.f) * 32767.f);
  uint8_t buf[4] = { (uint8_t)(x & 0xFF), (uint8_t)(x >> 8),
                     (uint8_t)(y & 0xFF), (uint8_t)(y >> 8) };
  m_reportAbs->setValue(buf, sizeof(buf));
  m_reportAbs->notify();
}

void Pointer::click(uint16_t holdMs) {
  uint8_t down[4] = { 0x01, 0, 0, 0 };
  uint8_t up[4]   = { 0x00, 0, 0, 0 };
  m_reportRel->setValue(down, sizeof(down));
  m_reportRel->notify();
  delay(holdMs);
  m_reportRel->setValue(up, sizeof(up));
  m_reportRel->notify();
}

void Pointer::moveAndClick(float nx, float ny, uint16_t holdMs) {
  moveAbs(nx, ny);
  delay(100);          // 等 iOS 处理移动
  click(holdMs);
}
```

> 关键：**Report 1 只负责移动，Report 7 才带按键**。iOS 会忽略绝对报告里的按键。

### 4.5 验证顺序

1. 配对成功，串口 `STATUS` 显示已连接且 `subscribed > 0`。
2. `MOV 0.5 0.5` → 指针应到屏幕中心。
3. `MOV 0.05 0.05` / `MOV 0.95 0.05` / 四角 → 指针到对应角落。
4. `CLICK` → 打开“设置”或某个图标。
5. 测 50 次点击，记录成功率。
6. 等 60 s 不动，再 `MOV`，看指针是否被自动隐藏影响。
7. 锁屏/解锁后再测一次。
8. 手机竖屏/横屏各测一次，记录坐标是否旋转。

### 4.6 通过标准

- [ ] 绝对坐标能到四角，误差小于目标按钮半径；
- [ ] 点击 50 次成功率 ≥ 98%；
- [ ] 移动后 100 ms 点击稳定；
- [ ] 指针不漂移、不自己跳；
- [ ] 记录 iOS 版本和辅助触控设置。

### 4.7 如果绝对指针无效

先不要硬调，按 P3B 做相对兜底；同时把现象记录下来（iOS 版本、指针是否移动、是否只动一点）。

---

## 5. 阶段 P3B：相对指针兜底（仅 P3 失败时做）

### 5.1 目标

用“左上角归零 + 固定向量移动”实现 5 个点的定位。

### 5.2 要点

```text
1. 归零：发 25 次 (-127, 0)，再发 25 次 (0, -127)
2. 等 150 ms（iOS 撞边后会丢约 100 ms 的移动）
3. 按校准表发送固定向量（例如每 8 ms 发 10 counts）
4. 等 100 ms，再点击
```

- 参考 `ghosthand` 的 iOS 相对指针加速表；
- 每个点标定 `(dx, dy)`，存 NVS；
- 每次点击前重新归零，避免误差累积；
- 5 个点的标定工作量约 1–2 天，且 iOS 升级/改跟踪速度后要重标。

### 5.3 通过标准

- [ ] 5 个点各 50 次，成功率 ≥ 95%；
- [ ] 归零后重复移动 20 次，落点偏差 < 按钮半径；
- [ ] 重新上电后标定值仍有效。

---

## 6. 阶段 P4：5 点 UI + 单点测试

### 6.1 目标

把 5 个点做成小圆屏上的可点测试项，填入真实坐标并逐点验证。

### 6.2 UI 设计（466×466）

```
┌──────────────────────────────┐
│ BLE: 已连接 / 未配对           │
│ 1 技能       0.88, 0.86  [测试]│
│ 2 奖励1      0.50, 0.42  [测试]│
│ 3 奖励2      0.50, 0.55  [测试]│
│ 4 奖励3      0.50, 0.68  [测试]│
│ 5 关闭       0.95, 0.05  [测试]│
│ [录制] [回放] [模板] [停止]    │
└──────────────────────────────┘
```

- 每行显示名称、坐标、测试按钮；
- v1 用手动命中测试，不注册 LVGL indev；
- 坐标编辑先用串口 `SET <id> <x> <y>`，存 NVS；
- 模板按钮在 P5 接上。

### 6.3 坐标来源

需要 3 张 iPhone 截图：

1. 技能界面（技能按钮）；
2. 点技能后的三按钮面板；
3. 10 s 后的广告关闭 X。

在截图里量出像素坐标，再除以 1320×2868 得到归一化值。或者用 P3 的 `MOV` 逐点试，记下命中的坐标。

### 6.4 验证

- [ ] 5 个点逐个 `测试`，都能命中；
- [ ] 每点 50 次，成功率 ≥ 95%；
- [ ] 关闭 X 这种小目标也能稳定命中；
- [ ] 测试时不会误触相邻按钮；
- [ ] 坐标保存后重启仍有效。

---

## 7. 阶段 P5：录制/回放 + 三广告模板

### 7.1 目标

实现完整流程：

```text
点技能 → 1.2 s → 奖励1 → 12 s → 关闭
       → 1.0 s → 奖励2 → 12 s → 关闭
       → 1.0 s → 奖励3 → 12 s → 关闭
```

### 7.2 改动文件

| 文件 | 内容 |
| --- | --- |
| `include/app/HidTimeline.h` | 动作结构、模板、录制缓冲 |
| `src/app/HidTimeline.cpp` | 录制/保存/加载 |
| `include/app/HidPlayer.h` | 非阻塞回放状态机 |
| `src/app/HidPlayer.cpp` | 定时、点击、停止 |
| `src/ui/HidUi.cpp` | 时间轴显示、按钮 |

### 7.3 数据结构

```cpp
struct HidAction {
  uint8_t  point;      // 0..4
  uint16_t holdMs;     // 默认 60
  uint32_t gapMs;      // 上一次松开 → 本次按下
};

struct HidMacro {
  HidAction actions[32];
  uint8_t count;
  uint16_t loop;
  uint32_t loopGapMs;
};
```

模板：

```cpp
actions = {
  {0, 60, 0},        // 技能
  {1, 60, 1200},     // 奖励 1
  {4, 60, 12000},    // 关闭
  {2, 60, 1000},     // 奖励 2
  {4, 60, 12000},    // 关闭
  {3, 60, 1000},     // 奖励 3
  {4, 60, 12000}     // 关闭
};
```

### 7.4 回放状态机

```text
IDLE
  → (play) WAIT_GAP: 记录 t_next = now + gap
  → 到点：MOVE_ABS（发 Report 1）
  → 等 100 ms：PRESS（Report 7 buttons=1）
  → 等 hold：RELEASE（buttons=0）
  → 下一个 action
  → 全部完成：循环或回到 IDLE
```

- 用 `esp_timer` / `millis()` 的绝对时间，不要用 `delay()` 叠加；
- 停止/急停：立即发 `buttons=0`；
- 断连：自动暂停/停止，避免盲点；
- 12 s 是默认值，按实测调整（广告加载慢就 13–15 s）。

### 7.5 录制

v1 录制只用于“重新编排顺序”：

- 点“录制”，依次点 5 行；
- 记录每次的 `gapMs`；
- 录完把中间三个 gap 改成 12000；
- 保存到 NVS/LittleFS。

真正日常使用建议直接用“模板”，只改坐标和 3 个等待时间。

### 7.6 验证

- [ ] 模板能完整跑一轮；
- [ ] 3 个广告都能在 12 s 后关闭；
- [ ] 关闭后 1 s 能点下一个奖励；
- [ ] 循环 20 轮不错位；
- [ ] 按“停止”立即松开；
- [ ] 播放中 BLE 断开能停住。

---

## 8. 阶段 P6：稳定性与回滚

### 8.1 稳定性项

- [ ] 连续跑 50 轮，记录失败点；
- [ ] 板子重启后自动重连/重新广播；
- [ ] iPhone 蓝牙关闭再打开，能恢复；
- [ ] 播放中断连，停止并释放按键；
- [ ] 连续 2 小时，free heap 不持续下降；
- [ ] 指针 60 s 不动后仍能唤醒（必要时点击前发一次微小移动/绝对定位）；
- [ ] 手机竖屏固定，不旋转；
- [ ] 急停：BOOT 键停止 + 释放。

### 8.2 回滚验证

1. `config.h` 改回 `CFG_APP_MODE_HID 0`；
2. `pio run -t upload`；
3. 仪表正常启动、BLE 连车、NVS 的 VIN/旋转/亮度仍在；
4. 保存 HID 模式固件 `firmware-hid.bin`，便于以后切回。

### 8.3 回滚失败

- USB 不识别：按住 BOOT 再上电，进 ROM 下载模式，`pio run -t upload`；
- 仍失败：用备份 `tesla-dashboard-baseline.bin` + esptool 烧录；
- 不要擦 NVS，除非明确要恢复出厂。

---

## 9. 每阶段交付物清单

| 阶段 | 交付物 | 必须记录 |
| --- | --- | --- |
| P0 | 基线固件、回滚步骤 | git commit、版本号 |
| P1 | HID 空壳固件 | 启动日志、触摸坐标 |
| P2 | 可配对固件 | 配对截图、`encrypted=1` 日志 |
| P3 | 串口 MOV/CLICK 固件 | 四角/中心命中率、iOS 版本 |
| P3B | 相对定位固件（可选） | 5 点标定值、成功率 |
| P4 | 5 点 UI 固件 | 5 点坐标、单点成功率 |
| P5 | 完整流程固件 | 20 轮记录、时序 |
| P6 | 稳定版 + 回滚验证 | 50 轮记录、恢复仪表截图 |

---

## 10. 常用命令

```powershell
cd ESP32-S3-ROUND-DISPLAY

# 编译
pio run

# 烧录
pio run -t upload

# 串口
pio device monitor

# 串口命令示例
STATUS
MOV 0.5 0.5
MOV 0.05 0.05
CLICK
HOLD 600
CENTER
```

> 改 `config.h` 会全量重编，约 10–17 分钟；只改 `.cpp` 通常只重编少部分文件。

---

## 11. 关键风险与决策点

| 决策点 | 通过 | 不通过 |
| --- | --- | --- |
| 绝对指针 | 直接 5 点坐标，P3 通过 | 转 P3B 相对标定；或回物理方案 |
| 辅助触控点击游戏 | 继续 P4 | 回物理方案或改 App 内操作 |
| HID 加密/配对 | 指针出现 | 检查 CCCD 权限/自定义 HID 服务 |
| 小圆屏能否临时刷 | 可刷 | 买第二块同款板（约 ¥200） |
| 现有特斯拉固件 | 可编译开关切回 | 用备份 bin 恢复 |

---

## 12. 建议的第一个迭代

只做 **P0 + P1 + P2 + P3**，不要先写 UI：

1. 备份、切 HID 空壳；
2. 配对 `iPhoneTap`；
3. 串口 `MOV 0.5 0.5`、`CLICK`；
4. 用结果决定是否继续。

如果 P3 的绝对指针在 iPhone 16 Pro Max 上可用，后面就是纯 UI/时间轴工作；如果不可用，先评估相对标定的成本，再决定是否回物理方案。
