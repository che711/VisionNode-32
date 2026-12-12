#include "timelapse.h"

#include <Arduino.h>
#include <Preferences.h>

#include "camera_ctl.h"
#include "config.h"
#include "storage.h"
#include "util.h"

static volatile bool s_on = false;
static volatile int s_interval = 60;
static volatile bool s_flash = false;
static volatile uint32_t s_next = 0;
static volatile uint32_t s_count = 0;
static char s_last[96] = "";
static char s_err[64] = "";

static void save() {
  Preferences p;
  p.begin("tl", false);
  p.putBool("on", s_on);
  p.putInt("interval", s_interval);
  p.putBool("flash", s_flash);
  p.end();
}

static void tlTask(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(200));
    if (!s_on || !camOk()) continue;
    // После старта даём часам синхронизироваться, чтобы снимки легли в папку с датой.
    if (!timeValid() && millis() < 30000) continue;
    uint32_t now = millis();
    if ((int32_t)(now - s_next) < 0) continue;
    s_next = now + (uint32_t)s_interval * 1000;

    camera_fb_t* fb = camCapture(s_flash);
    if (!fb) {
      strlcpy(s_err, "камера не дала кадр", sizeof s_err);
      continue;
    }
    char path[96];
    if (sdSaveJpeg("timelapse", fb->buf, fb->len, path, sizeof path)) {
      ++s_count;
      strlcpy(s_last, path, sizeof s_last);
      s_err[0] = 0;
    } else {
      strlcpy(s_err, sdLastError(), sizeof s_err);
    }
    esp_camera_fb_return(fb);
  }
}

void tlInit() {
  Preferences p;
  p.begin("tl", true);
  s_on = p.getBool("on", false);
  s_interval = constrain((int)p.getInt("interval", 60), TL_MIN_INTERVAL_S, TL_MAX_INTERVAL_S);
  s_flash = p.getBool("flash", false);
  p.end();
  s_next = millis();
  xTaskCreatePinnedToCore(tlTask, "timelapse", 4096, nullptr, 2, nullptr, 1);
  if (s_on) Serial.printf("[tl] продолжаю таймлапс, интервал %d с\n", (int)s_interval);
}

bool tlApply(const Params& p) {
  if (p.has("interval")) {
    s_interval = constrain((int)p.getInt("interval", 60), TL_MIN_INTERVAL_S, TL_MAX_INTERVAL_S);
    s_next = millis() + (uint32_t)s_interval * 1000;
  }
  if (p.has("flash")) s_flash = p.getInt("flash", 0) != 0;
  if (p.has("on")) {
    bool on = p.getInt("on", 0) != 0;
    if (on && !s_on) {
      s_count = 0;
      s_err[0] = 0;
      s_next = millis();  // первый кадр сразу
    }
    s_on = on;
  }
  save();
  return true;
}

void tlJson(JsonOut& j) {
  j.obj("tl");
  j.bln("on", s_on).num("interval", s_interval).bln("flash", s_flash).num("count", s_count);
  int32_t left = (int32_t)(s_next - millis());
  j.num("next_in", s_on && left > 0 ? left / 1000 : 0);
  j.str("last", s_last).str("err", s_err);
  j.end();
}
