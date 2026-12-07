# 备份目录

刷机前把特斯拉仪表固件复制到这里：

```powershell
cd ESP32-S3-ROUND-DISPLAY
pio run
Copy-Item .pio\build\waveshare_esp32_s3\firmware.bin `
          ..\IPHONE-TOUCH-SIMULATOR\backup\tesla-dashboard-baseline.bin
```

本目录内容不提交到 git（见仓库根 `.gitignore` 或保持手工管理）。
