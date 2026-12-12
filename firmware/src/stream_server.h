#pragma once

class JsonOut;

// MJPEG-поток на STREAM_PORT: один кадр с камеры рассылается всем клиентам (до STREAM_MAX_CLIENTS).
// http://<адрес>:81/stream — при пароле на интерфейсе нужен ?t=<токен> или Basic-авторизация.
bool streamStart();
void streamJson(JsonOut& j);   // "stream":{...}
