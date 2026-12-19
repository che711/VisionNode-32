#pragma once

// ---------------- Прошивка ----------------
#define FW_NAME     "ESP32-CAM"
#define FW_VERSION  "1.0.0"

// ---------------- Значения по умолчанию ----------------
// Меняются в веб-интерфейсе и хранятся в NVS; здесь — только первый запуск.
#define DEFAULT_HOSTNAME  "esp32cam"                    // http://esp32cam.local
#define DEFAULT_AP_PASS   "esp32cam"                    // пароль своей точки доступа, 8..63 символа
#define DEFAULT_TZ        "CET-1CEST,M3.5.0,M10.5.0/3"  // Europe/Warsaw
#define NTP_SERVER_1      "pool.ntp.org"
#define NTP_SERVER_2      "time.google.com"
#define WEB_USER          "admin"                       // логин веб-интерфейса (пароль задаётся в UI)

// ---------------- microSD ----------------
// 0 — однобитный режим: линии CLK 14, CMD 15, D0 2. GPIO4 остаётся за вспышкой,
//     GPIO12/13 свободны.
// 1 — четырёхбитный: запись быстрее, но GPIO4 становится линией DATA1 карты,
//     поэтому управление вспышкой отключается.
#ifndef SD_4BIT
#define SD_4BIT 0
#endif
#ifndef SD_MOUNT
#define SD_MOUNT           "/sdcard"
#endif
#define SD_MIN_FREE_BYTES  (8ULL * 1024 * 1024)  // меньше — снимки не пишутся

// ---------------- Сетевые порты ----------------
#define HTTP_PORT           80
#define STREAM_PORT         81
#define STREAM_MAX_CLIENTS  3

// ---------------- Камера ----------------
#define CAM_XCLK_HZ   20000000
#define CAM_FB_COUNT  3   // поток, снимок и таймлапс могут держать кадр одновременно

// ---------------- Выводы AI-Thinker ESP32-CAM ----------------
#define PWDN_GPIO_NUM   32
#define RESET_GPIO_NUM  -1
#define XCLK_GPIO_NUM    0   // GPIO0 — тактовый сигнал камеры, кнопку IO0 в работе не используем
#define SIOD_GPIO_NUM   26
#define SIOC_GPIO_NUM   27
#define Y9_GPIO_NUM     35
#define Y8_GPIO_NUM     34
#define Y7_GPIO_NUM     39
#define Y6_GPIO_NUM     36
#define Y5_GPIO_NUM     21
#define Y4_GPIO_NUM     19
#define Y3_GPIO_NUM     18
#define Y2_GPIO_NUM      5
#define VSYNC_GPIO_NUM  25
#define HREF_GPIO_NUM   23
#define PCLK_GPIO_NUM   22

#define FLASH_LED_PIN     4
#define STATUS_LED_PIN   33   // красный светодиод на плате, горит при LOW
#define FLASH_LEDC_CH     2   // канал 2 → таймер 1; XCLK камеры занимает таймер 0
#define FLASH_LEDC_FREQ   5000
#define FLASH_LEDC_BITS   8

// ---------------- Wi-Fi ----------------
// Сеть по умолчанию — в src/secrets.h (его нет в git; образец — src/secrets.example.h).
// Берётся, только пока на плате не сохранена своя сеть: первый запуск, после сброса настроек
// или после `pio run -t erase`. Сеть, сохранённая в веб-интерфейсе, важнее.
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef DEFAULT_WIFI_SSID
#define DEFAULT_WIFI_SSID  ""   // пусто — первый запуск в своей точке доступа
#endif
#ifndef DEFAULT_WIFI_PASS
#define DEFAULT_WIFI_PASS  ""
#endif

#define WIFI_FALLBACK_MS   30000  // сколько ждать роутер, прежде чем включить свою точку доступа
#define WIFI_CONNECT_TIMEOUT_MS 20000  // попытка без IP и без отказа дольше этого — начать заново
#define WIFI_ATTEMPT_MS    15000  // наибольшая пауза между попытками, пока точка выключена
#define WIFI_RETRY_AP_MS   30000  // она же при включённой точке (и без клиентов на ней)

// ---------------- Таймлапс ----------------
#define TL_MIN_INTERVAL_S  2
#define TL_MAX_INTERVAL_S  86400

// ---------------- Восстановление ----------------
// Три сброса кнопкой RST подряд (каждый раньше чем через 10 с после старта) —
// загрузка в точку доступа без пароля веб-интерфейса. Настройки не стираются.
#define RECOVERY_RESETS     3
#define RECOVERY_WINDOW_MS  10000
