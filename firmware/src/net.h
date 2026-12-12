#pragma once
#include <stddef.h>

class JsonOut;
class Params;

// Wi-Fi: подключение к роутеру; без роутера — своя точка доступа с captive-порталом.
void netInit(bool recovery);
void netLoop();
bool netApActive();
bool netStaConnected();
const char* netHostname();
const char* netTz();
const char* netWebPass();          // пустая строка — без пароля
void netJson(JsonOut& j);          // "net":{...} текущее состояние
void netConfigJson(JsonOut& j);    // сохранённые настройки без паролей
bool netSaveConfig(const Params& p, char* err, size_t errLen);
void netScanStart();
void netScanJson(JsonOut& j);
bool netIsOwnHost(const char* host);  // запрос пришёл на наш адрес, а не на чужой домен
