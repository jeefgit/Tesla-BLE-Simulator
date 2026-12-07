# Project-specific hardware reference

For the Waveshare ESP32-S3-Touch-AMOLED-1.75-B (SKU 31262), use
`../ESP32-S3-ROUND-DISPLAY/include/platform/boards/waveshare_esp32_s3_touch_amoled_175_b.h`
as the hardware pin-map source of truth. Check it before changing display or
board initialization; do not infer pin roles from positional initializer values.

The CO5300 QSPI mapping is:

- SIO0-SIO3: GPIO 4, 5, 6, 7
- PCLK: GPIO 38
- CS: GPIO 12
- RESET: GPIO 39
