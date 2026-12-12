#pragma once
#include <stdint.h>

class JsonOut;

void sysInit();                       // счётчик загрузок, режим восстановления
void sysLoop();
bool sysRecovery();                   // загрузка после трёх сбросов подряд
uint32_t sysBootCount();
void sysScheduleReboot(uint32_t ms);
void sysFactoryReset();               // стирает все настройки прошивки в NVS
void sysJson(JsonOut& j);             // "sys":{...}
void statusLed(bool on);
