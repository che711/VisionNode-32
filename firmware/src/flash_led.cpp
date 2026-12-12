#include "flash_led.h"

#include <Arduino.h>
#include <Preferences.h>

#include "config.h"
#include "util.h"

static bool s_avail = false;
static int s_torch = 0;          // текущая подсветка, %
static int s_level = 100;        // яркость вспышки, %
static int s_delayMs = 250;      // задержка между включением вспышки и кадром
static int s_autoOffS = 120;     // автовыключение подсветки, 0 — не выключать
static bool s_snap = false;      // вспышка при снимке
static uint32_t s_torchSince = 0;
static volatile bool s_pulse = false;

static void writePct(int pct) {
  if (!s_avail) return;
  pct = constrain(pct, 0, 100);
  const uint32_t maxDuty = (1u << FLASH_LEDC_BITS) - 1;
  // Квадратичная кривая: на глаз яркость растёт равномерно по ползунку.
  uint32_t duty = (uint32_t)(pct * pct) * maxDuty / 10000;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(FLASH_LED_PIN, duty);
#else
  ledcWrite(FLASH_LEDC_CH, duty);
#endif
}

void ledInit() {
  Preferences p;
  p.begin("led", true);
  s_snap = p.getBool("snap", false);
  s_level = p.getInt("level", 100);
  s_delayMs = p.getInt("delay", 250);
  s_autoOffS = p.getInt("autooff", 120);
  p.end();

#if SD_4BIT
  s_avail = false;  // GPIO4 занят линией DATA1 карты
  Serial.println("[led] SD в четырёхбитном режиме — вспышка отключена");
#else
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  s_avail = ledcAttachChannel(FLASH_LED_PIN, FLASH_LEDC_FREQ, FLASH_LEDC_BITS, FLASH_LEDC_CH);
#else
  ledcSetup(FLASH_LEDC_CH, FLASH_LEDC_FREQ, FLASH_LEDC_BITS);
  ledcAttachPin(FLASH_LED_PIN, FLASH_LEDC_CH);
  s_avail = true;
#endif
  writePct(0);
#endif
}

void ledLoop() {
  if (s_torch > 0 && s_autoOffS > 0 && millis() - s_torchSince > (uint32_t)s_autoOffS * 1000) {
    s_torch = 0;
    if (!s_pulse) writePct(0);
  }
}

bool ledAvailable() { return s_avail; }

void ledSetTorch(int pct) {
  s_torch = constrain(pct, 0, 100);
  s_torchSince = millis();
  if (!s_pulse) writePct(s_torch);
}

bool ledApply(const Params& p) {
  if (p.has("torch")) ledSetTorch(p.getInt("torch", 0));

  bool save = false;
  if (p.has("snap")) {
    s_snap = p.getInt("snap", 0) != 0;
    save = true;
  }
  if (p.has("level")) {
    s_level = constrain((int)p.getInt("level", 100), 5, 100);
    save = true;
  }
  if (p.has("delay")) {
    s_delayMs = constrain((int)p.getInt("delay", 250), 0, 2000);
    save = true;
  }
  if (p.has("autooff")) {
    s_autoOffS = constrain((int)p.getInt("autooff", 120), 0, 3600);
    s_torchSince = millis();
    save = true;
  }
  if (save) {
    Preferences pr;
    pr.begin("led", false);
    pr.putBool("snap", s_snap);
    pr.putInt("level", s_level);
    pr.putInt("delay", s_delayMs);
    pr.putInt("autooff", s_autoOffS);
    pr.end();
  }
  return true;
}

bool ledSnapFlash() { return s_avail && s_snap; }
int ledFlashDelayMs() { return s_delayMs; }

void ledPulseOn() {
  s_pulse = true;
  writePct(s_level);
}

void ledPulseOff() {
  s_pulse = false;
  writePct(s_torch);
}

void ledJson(JsonOut& j) {
  j.obj("led");
  j.bln("ok", s_avail).num("torch", s_torch).bln("snap", s_snap);
  j.num("level", s_level).num("delay", s_delayMs).num("autooff", s_autoOffS);
  int left = 0;
  if (s_torch > 0 && s_autoOffS > 0) {
    int32_t ms = (int32_t)s_autoOffS * 1000 - (int32_t)(millis() - s_torchSince);
    left = ms > 0 ? ms / 1000 : 0;
  }
  j.num("off_in", left);
  j.end();
}
