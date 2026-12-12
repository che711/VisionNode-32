#pragma once
#include <stddef.h>
#include <stdint.h>

class JsonOut;

// microSD через SD_MMC, файлы — POSIX-вызовами по пути SD_MOUNT.
// Пути в API — от корня карты: "/photo/20261211/153700.jpg".
void sdInit();
bool sdReady(bool tryMount);   // tryMount: попробовать смонтировать (не чаще раза в 10 с)
void sdJson(JsonOut& j);       // "sd":{...}
bool sdSaveJpeg(const char* folder, const uint8_t* data, size_t len, char* path, size_t pathLen);
const char* sdLastError();
bool sdList(const char* dir, int offset, int limit, JsonOut& j, char* err, size_t errLen);
int sdDelete(const char* path, char* err, size_t errLen);  // 0 — файл удалён, 1 — запущено удаление папки, -1 — ошибка
bool sdFsPath(const char* apiPath, char* out, size_t outLen);
