#include <Arduino.h>

#include "app/HidApp.h"

HidApp app;

void setup() {
  // 串口命令与固件状态输出共用 USB CDC；放大接收队列避免长命令丢字符。
  Serial.setRxBufferSize(2048);
  Serial.begin(115200);
  delay(200);
  Serial.println("ESP32-S3 HID controller starting");
  app.begin();
}

void loop() {
  app.loop();
  delay(5);
}
