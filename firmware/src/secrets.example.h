#pragma once

// Образец. Скопируйте в src/secrets.h (он в .gitignore) и впишите свою сеть:
//   cp src/secrets.example.h src/secrets.h
// После прошивки камера сразу подключится к этой сети, если на плате ещё нет сохранённой.

#define DEFAULT_WIFI_SSID  "имя_сети"
#define DEFAULT_WIFI_PASS  "пароль"   // "" — открытая сеть
