#pragma once

class JsonOut;
class Params;

// Таймлапс: снимок на карту каждые N секунд в /timelapse/YYYYMMDD/.
// Включённый таймлапс продолжается после перезагрузки.
void tlInit();
bool tlApply(const Params& p);   // on, interval, flash
void tlJson(JsonOut& j);         // "tl":{...}
