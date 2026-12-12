#pragma once

class JsonOut;
class Params;

// Светодиод вспышки на GPIO4 (через транзистор на плате), ШИМ на LEDC.
void ledInit();
void ledLoop();                // автовыключение подсветки
bool ledAvailable();           // false при SD_4BIT=1
void ledSetTorch(int pct);     // постоянная подсветка 0..100 %
bool ledApply(const Params& p);  // torch, snap, level, delay, autooff
bool ledSnapFlash();           // вспышка при снимке по умолчанию
int ledFlashDelayMs();
void ledPulseOn();             // вспышка на уровне «level»
void ledPulseOff();            // вернуть уровень подсветки
void ledJson(JsonOut& j);      // "led":{...}
