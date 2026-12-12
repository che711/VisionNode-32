#pragma once
#include "esp_camera.h"

class JsonOut;

bool camInit();
bool camOk();
bool camSet(const char* key, int val);   // имена как в CameraWebServer + max_fps
void camResetDefaults();
int camMaxFps();                         // 0 — без ограничения
camera_fb_t* camCapture(bool flash);     // вернуть через esp_camera_fb_return()
void camJson(JsonOut& j);                // "cam":{...все настройки}
void camStatusJson(JsonOut& j);          // "cam":{ok, sensor, framesize, ...}
