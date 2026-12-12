// ESP32-CAM (AI-Thinker, OV2640) + ESP32-CAM-MB
// Веб-интерфейс: http://esp32cam.local/ (или IP из монитора порта).
// Без настроенного Wi-Fi камера поднимает точку доступа ESP32-CAM-XXXX, пароль esp32cam.

#include <Arduino.h>

#include "camera_ctl.h"
#include "config.h"
#include "flash_led.h"
#include "net.h"
#include "storage.h"
#include "stream_server.h"
#include "system.h"
#include "timelapse.h"
#include "web_server.h"

void setup() {
  Serial.begin(115200);
  Serial.println();
  sysInit();

  camInit();   // первой: ей нужны большие буферы в PSRAM
  sdInit();
  ledInit();   // после карты: в однобитном режиме GPIO4 свободен для вспышки
  netInit(sysRecovery());
  webStart();
  streamStart();
  tlInit();
}

void loop() {
  netLoop();
  ledLoop();
  sysLoop();
  delay(5);
}
