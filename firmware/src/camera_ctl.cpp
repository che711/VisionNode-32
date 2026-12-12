#include "camera_ctl.h"

#include <Arduino.h>
#include <Preferences.h>

#include "config.h"
#include "flash_led.h"
#include "util.h"

static bool s_ok = false;
static char s_err[48] = "";
static int s_maxFrame = FRAMESIZE_SVGA;
static int s_maxFps = 0;
static SemaphoreHandle_t s_flashMutex = nullptr;

typedef int (*SetFn)(sensor_t*, int);
typedef int (*GetFn)(const camera_status_t&);

struct CamVar {
  const char* key;
  int min, max, def;
  SetFn set;
  GetFn get;
};

#define CAM_VAR(name, mn, mx, df, setter, field)                     \
  {                                                                  \
    name, mn, mx, df,                                                \
        [](sensor_t* s, int v) { return s->setter(s, v); },          \
        [](const camera_status_t& st) { return (int)st.field; }      \
  }

// Порядок важен при загрузке: сначала переключатели автоматики, потом значения.
static const CamVar VARS[] = {
    {"framesize", 0, FRAMESIZE_UXGA, FRAMESIZE_SVGA,
     [](sensor_t* s, int v) { return s->set_framesize(s, (framesize_t)v); },
     [](const camera_status_t& st) { return (int)st.framesize; }},
    CAM_VAR("quality", 8, 63, 12, set_quality, quality),
    CAM_VAR("brightness", -2, 2, 0, set_brightness, brightness),
    CAM_VAR("contrast", -2, 2, 0, set_contrast, contrast),
    CAM_VAR("saturation", -2, 2, 0, set_saturation, saturation),
    CAM_VAR("special_effect", 0, 6, 0, set_special_effect, special_effect),
    CAM_VAR("awb", 0, 1, 1, set_whitebal, awb),
    CAM_VAR("awb_gain", 0, 1, 1, set_awb_gain, awb_gain),
    CAM_VAR("wb_mode", 0, 4, 0, set_wb_mode, wb_mode),
    CAM_VAR("aec", 0, 1, 1, set_exposure_ctrl, aec),
    CAM_VAR("aec2", 0, 1, 0, set_aec2, aec2),
    CAM_VAR("ae_level", -2, 2, 0, set_ae_level, ae_level),
    CAM_VAR("aec_value", 0, 1200, 300, set_aec_value, aec_value),
    CAM_VAR("agc", 0, 1, 1, set_gain_ctrl, agc),
    CAM_VAR("agc_gain", 0, 30, 0, set_agc_gain, agc_gain),
    {"gainceiling", 0, 6, 0,
     [](sensor_t* s, int v) { return s->set_gainceiling(s, (gainceiling_t)v); },
     [](const camera_status_t& st) { return (int)st.gainceiling; }},
    CAM_VAR("bpc", 0, 1, 0, set_bpc, bpc),
    CAM_VAR("wpc", 0, 1, 1, set_wpc, wpc),
    CAM_VAR("raw_gma", 0, 1, 1, set_raw_gma, raw_gma),
    CAM_VAR("lenc", 0, 1, 1, set_lenc, lenc),
    CAM_VAR("hmirror", 0, 1, 0, set_hmirror, hmirror),
    CAM_VAR("vflip", 0, 1, 0, set_vflip, vflip),
    CAM_VAR("dcw", 0, 1, 1, set_dcw, dcw),
    CAM_VAR("colorbar", 0, 1, 0, set_colorbar, colorbar),
};

static const char* sensorName(uint16_t pid) {
  if (pid == OV2640_PID) return "OV2640";
  if (pid == OV3660_PID) return "OV3660";
  if (pid == OV5640_PID) return "OV5640";
  return "?";
}

static int clampVar(const CamVar& v, int val) {
  int mx = (strcmp(v.key, "framesize") == 0) ? s_maxFrame : v.max;
  return constrain(val, v.min, mx);
}

bool camInit() {
  s_flashMutex = xSemaphoreCreateMutex();

  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer = LEDC_TIMER_0;
  c.pin_d0 = Y2_GPIO_NUM;
  c.pin_d1 = Y3_GPIO_NUM;
  c.pin_d2 = Y4_GPIO_NUM;
  c.pin_d3 = Y5_GPIO_NUM;
  c.pin_d4 = Y6_GPIO_NUM;
  c.pin_d5 = Y7_GPIO_NUM;
  c.pin_d6 = Y8_GPIO_NUM;
  c.pin_d7 = Y9_GPIO_NUM;
  c.pin_xclk = XCLK_GPIO_NUM;
  c.pin_pclk = PCLK_GPIO_NUM;
  c.pin_vsync = VSYNC_GPIO_NUM;
  c.pin_href = HREF_GPIO_NUM;
  c.pin_sccb_sda = SIOD_GPIO_NUM;
  c.pin_sccb_scl = SIOC_GPIO_NUM;
  c.pin_pwdn = PWDN_GPIO_NUM;
  c.pin_reset = RESET_GPIO_NUM;
  c.xclk_freq_hz = CAM_XCLK_HZ;
  c.pixel_format = PIXFORMAT_JPEG;

  if (psramFound()) {
    // Буферы выделяются под размер кадра при инициализации — берём наибольший.
    c.frame_size = FRAMESIZE_UXGA;
    c.jpeg_quality = 10;
    c.fb_count = CAM_FB_COUNT;
    c.fb_location = CAMERA_FB_IN_PSRAM;
    c.grab_mode = CAMERA_GRAB_LATEST;
    s_maxFrame = FRAMESIZE_UXGA;
  } else {
    c.frame_size = FRAMESIZE_SVGA;
    c.jpeg_quality = 12;
    c.fb_count = 1;
    c.fb_location = CAMERA_FB_IN_DRAM;
    c.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
    s_maxFrame = FRAMESIZE_SVGA;
  }

  esp_err_t e = esp_camera_init(&c);
  if (e != ESP_OK) {
    snprintf(s_err, sizeof s_err, "esp_camera_init: 0x%x", (unsigned)e);
    Serial.printf("[cam] %s\n", s_err);
    return false;
  }
  sensor_t* s = esp_camera_sensor_get();
  if (!s) {
    strlcpy(s_err, "сенсор не найден", sizeof s_err);
    Serial.printf("[cam] %s\n", s_err);
    return false;
  }

  Preferences p;
  p.begin("cam", true);
  for (const CamVar& v : VARS) {
    int val = p.isKey(v.key) ? p.getInt(v.key, v.def) : v.def;
    v.set(s, clampVar(v, val));
  }
  s_maxFps = p.isKey("max_fps") ? constrain((int)p.getInt("max_fps", 0), 0, 30) : 0;
  p.end();

  s_ok = true;
  Serial.printf("[cam] %s готов, PSRAM %s\n", sensorName(s->id.PID), psramFound() ? "есть" : "нет");
  return true;
}

bool camOk() { return s_ok; }
int camMaxFps() { return s_maxFps; }

bool camSet(const char* key, int val) {
  if (strcmp(key, "max_fps") == 0) {
    s_maxFps = constrain(val, 0, 30);
    Preferences p;
    p.begin("cam", false);
    p.putInt("max_fps", s_maxFps);
    p.end();
    return true;
  }
  if (!s_ok) return false;
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return false;
  for (const CamVar& v : VARS) {
    if (strcmp(v.key, key) != 0) continue;
    val = clampVar(v, val);
    if (v.set(s, val) != 0) return false;
    Preferences p;
    p.begin("cam", false);
    p.putInt(v.key, val);
    p.end();
    return true;
  }
  return false;
}

void camResetDefaults() {
  Preferences p;
  p.begin("cam", false);
  p.clear();
  p.end();
  s_maxFps = 0;
  if (!s_ok) return;
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return;
  for (const CamVar& v : VARS) v.set(s, clampVar(v, v.def));
}

camera_fb_t* camCapture(bool flash) {
  if (!s_ok) return nullptr;
  if (!flash || !ledAvailable()) return esp_camera_fb_get();

  xSemaphoreTake(s_flashMutex, portMAX_DELAY);
  ledPulseOn();
  delay(ledFlashDelayMs());  // автоэкспозиция успевает подстроиться под вспышку
  // Кадр из очереди мог начаться до вспышки — выбрасываем его.
  camera_fb_t* fb = esp_camera_fb_get();
  if (fb) esp_camera_fb_return(fb);
  fb = esp_camera_fb_get();
  ledPulseOff();
  xSemaphoreGive(s_flashMutex);
  return fb;
}

void camJson(JsonOut& j) {
  j.obj("cam");
  j.bln("ok", s_ok);
  if (!s_ok) j.str("err", s_err);
  sensor_t* s = s_ok ? esp_camera_sensor_get() : nullptr;
  if (s) {
    j.str("sensor", sensorName(s->id.PID));
    for (const CamVar& v : VARS) j.num(v.key, v.get(s->status));
  }
  j.num("max_frame", s_maxFrame).num("max_fps", s_maxFps);
  j.end();
}

void camStatusJson(JsonOut& j) {
  j.obj("cam");
  j.bln("ok", s_ok);
  if (!s_ok) j.str("err", s_err);
  sensor_t* s = s_ok ? esp_camera_sensor_get() : nullptr;
  if (s) j.str("sensor", sensorName(s->id.PID)).num("framesize", s->status.framesize);
  j.end();
}
