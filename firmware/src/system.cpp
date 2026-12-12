#include "system.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_system.h>
#include <time.h>

#include "config.h"
#include "net.h"
#include "util.h"

static bool s_recovery = false;
static uint32_t s_boots = 0;
static uint32_t s_rebootAt = 0;
static bool s_rebootPending = false;
static bool s_rstCleared = false;

static const char* resetReasonText(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:   return "питание / RST";
    case ESP_RST_EXT:       return "внешний сброс";
    case ESP_RST_SW:        return "программный";
    case ESP_RST_PANIC:     return "сбой (panic)";
    case ESP_RST_INT_WDT:   return "сторож прерываний";
    case ESP_RST_TASK_WDT:  return "сторож задач";
    case ESP_RST_WDT:       return "сторожевой таймер";
    case ESP_RST_DEEPSLEEP: return "выход из сна";
    case ESP_RST_BROWNOUT:  return "просадка питания";
    case ESP_RST_SDIO:      return "SDIO";
    default:                return "неизвестно";
  }
}

void statusLed(bool on) { digitalWrite(STATUS_LED_PIN, on ? LOW : HIGH); }

void sysInit() {
  pinMode(STATUS_LED_PIN, OUTPUT);
  statusLed(true);

  Preferences p;
  p.begin("sys", false);
  s_boots = p.getUInt("boots", 0) + 1;
  p.putUInt("boots", s_boots);

  // Считаем только «ручные» сбросы: кнопка RST на MB и включение питания.
  esp_reset_reason_t r = esp_reset_reason();
  uint8_t cnt = 0;
  if (r == ESP_RST_POWERON || r == ESP_RST_EXT) cnt = p.getUChar("rst", 0) + 1;
  if (cnt >= RECOVERY_RESETS) {
    s_recovery = true;
    cnt = 0;
  }
  p.putUChar("rst", cnt);
  p.end();

  Serial.printf("[sys] %s %s, загрузка #%u, сброс: %s%s\n", FW_NAME, FW_VERSION, (unsigned)s_boots,
                resetReasonText(r), s_recovery ? ", РЕЖИМ ВОССТАНОВЛЕНИЯ" : "");
}

void sysLoop() {
  if (!s_rstCleared && millis() > RECOVERY_WINDOW_MS) {
    Preferences p;
    p.begin("sys", false);
    p.putUChar("rst", 0);
    p.end();
    s_rstCleared = true;
  }
  if (s_rebootPending && (int32_t)(millis() - s_rebootAt) >= 0) {
    Serial.println("[sys] перезагрузка");
    Serial.flush();
    delay(50);
    ESP.restart();
  }
}

bool sysRecovery() { return s_recovery; }
uint32_t sysBootCount() { return s_boots; }

void sysScheduleReboot(uint32_t ms) {
  s_rebootAt = millis() + ms;
  s_rebootPending = true;
}

void sysFactoryReset() {
  const char* spaces[] = {"net", "cam", "led", "tl", "sys"};
  for (const char* ns : spaces) {
    Preferences p;
    if (p.begin(ns, false)) {
      p.clear();
      p.end();
    }
  }
}

void sysJson(JsonOut& j) {
  j.obj("sys");
  j.str("name", FW_NAME).str("fw", FW_VERSION).str("built", __DATE__ " " __TIME__);
  j.num("uptime", millis() / 1000);
  j.num("heap", ESP.getFreeHeap()).num("heap_min", ESP.getMinFreeHeap());
  j.num("psram", ESP.getFreePsram()).num("psram_total", ESP.getPsramSize());
  j.str("reset", resetReasonText(esp_reset_reason()));
  j.num("boots", s_boots).bln("recovery", s_recovery);
  j.obj("time");
  j.bln("ok", timeValid()).num("now", (long long)time(nullptr)).str("tz", netTz());
  j.end();
  j.end();
}
