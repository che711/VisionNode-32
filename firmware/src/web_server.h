#pragma once

// HTTP-сервер на HTTP_PORT: веб-интерфейс и JSON API.
bool webStart();
bool webAuthEnabled();
bool webAuthHeaderOk(const char* value);  // значение заголовка Authorization
const char* webStreamToken();             // случайный токен потока, новый на каждой загрузке
bool webOtaActive();                      // идёт обновление прошивки
