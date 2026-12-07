# iPhone 触控模拟器

本目录是 Waveshare ESP32-S3-Touch-AMOLED-1.75-B 的独立 PlatformIO 工程，
用于通过 BLE HID 鼠标和 iPhone 辅助触控指针执行固定位置点击流程。

## 文档导航

- [验证步骤](docs/验证步骤.md)：备份、编译烧录、配对和串口验证
- [统一方案设计](docs/DESIGN.md)：BLE HID 首选方案、物理触点备用方案、完整流程与验收
- [HID 模式实施计划](docs/IMPLEMENTATION-HID.md)：分阶段实施与验收清单
- [备份目录说明](docs/BACKUP.md)：仪表固件备份位置

## 编译与烧录

PlatformIO 工程配置位于本目录根部，固件源码在 `src/` 和 `include/`，不是 `firmware/` 子目录。

```powershell
cd IPHONE-TOUCH-SIMULATOR
pio run
pio run -t upload
pio device monitor
```

物理触点备用固件：

```powershell
cd IPHONE-TOUCH-SIMULATOR
pio run -e physical-pads
pio run -e physical-pads -t upload
```

首次刷写前，请先按[验证步骤中的 P0 备份与回滚](docs/验证步骤.md#p0备份与回滚先做)备份现有仪表固件。
配对及串口验证步骤见[验证步骤](docs/验证步骤.md)。

## 当前功能

- BLE HID 广播、加密配对和断线重广播；
- 屏幕轮数选择（1/3/5/10/20，模板默认 20）、播放/停止控制，以及运行状态、轮次、当前动作和耗时显示；
- 归一化坐标持久化到 NVS；
- 非阻塞固定时间轴回放；
- 串口命令可直接测试移动、点击和宏；
- 编译期可切换为五路 GPIO 物理触点备用方案。

常用串口命令：

```text
STATUS
SET <0..5> <x> <y>
TEST <0..5> [ms]
TEMPLATE
SAVE
LOAD
PLAY
STOP
LOOP <count>
COORDS
```
