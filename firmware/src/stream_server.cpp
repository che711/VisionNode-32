#include "stream_server.h"

#include <Arduino.h>
#include <lwip/sockets.h>
#include <unistd.h>

#include "camera_ctl.h"
#include "config.h"
#include "util.h"
#include "web_server.h"

#define BOUNDARY "esp32camframe"

static const char HDR_STREAM[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: multipart/x-mixed-replace;boundary=" BOUNDARY "\r\n"
    "Access-Control-Allow-Origin: *\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n\r\n";

static int s_listen = -1;
static int s_clients[STREAM_MAX_CLIENTS];
static volatile int s_count = 0;
static volatile float s_fps = 0;

static bool sendAll(int fd, const void* data, size_t len) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  while (len > 0) {
    int r = send(fd, p, len, 0);
    if (r <= 0) return false;
    p += r;
    len -= r;
  }
  return true;
}

static void replyAndClose(int fd, const char* status, const char* extra, const char* body) {
  char b[320];
  int n = snprintf(b, sizeof b,
                   "HTTP/1.1 %s\r\nContent-Type: text/plain; charset=utf-8\r\n"
                   "Connection: close\r\n%s\r\n%s",
                   status, extra, body);
  if (n > 0) sendAll(fd, b, (size_t)n < sizeof b ? n : sizeof b - 1);
  close(fd);
}

// Значение заголовка (без учёта регистра имени) из блока заголовков запроса.
static bool findHeader(const char* headers, const char* name, char* out, size_t outLen) {
  size_t nl = strlen(name);
  for (const char* line = headers; line && *line;) {
    if (strncasecmp(line, name, nl) == 0 && line[nl] == ':') {
      const char* v = line + nl + 1;
      while (*v == ' ') ++v;
      size_t len = strcspn(v, "\r\n");
      if (len >= outLen) return false;
      memcpy(out, v, len);
      out[len] = 0;
      return true;
    }
    line = strstr(line, "\r\n");
    if (line) line += 2;
  }
  return false;
}

// Параметр t=<токен> в строке запроса.
static bool tokenOk(const char* path) {
  const char* q = strchr(path, '?');
  if (!q) return false;
  const char* tok = webStreamToken();
  size_t tl = strlen(tok);
  for (const char* p = q + 1; p && *p;) {
    if (strncmp(p, "t=", 2) == 0) {
      const char* v = p + 2;
      size_t vl = strcspn(v, "&");
      return vl == tl && strncmp(v, tok, tl) == 0;
    }
    p = strchr(p, '&');
    if (p) ++p;
  }
  return false;
}

static void acceptClient() {
  sockaddr_in addr;
  socklen_t al = sizeof addr;
  int fd = accept(s_listen, reinterpret_cast<sockaddr*>(&addr), &al);
  if (fd < 0) return;

  timeval rt = {2, 0};
  timeval st = {5, 0};
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rt, sizeof rt);
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &st, sizeof st);
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);

  char req[768];
  int got = 0;
  req[0] = 0;
  while (got < (int)sizeof req - 1) {
    int r = recv(fd, req + got, sizeof req - 1 - got, 0);
    if (r <= 0) break;
    got += r;
    req[got] = 0;
    if (strstr(req, "\r\n\r\n")) break;
  }
  if (strncmp(req, "GET ", 4) != 0) {
    close(fd);
    return;
  }

  char path[160];
  const char* p = req + 4;
  size_t pl = strcspn(p, " \r\n");
  if (pl >= sizeof path) pl = sizeof path - 1;
  memcpy(path, p, pl);
  path[pl] = 0;
  const char* headers = strstr(req, "\r\n");
  headers = headers ? headers + 2 : "";

  if (strncmp(path, "/stream", 7) != 0 || (path[7] != 0 && path[7] != '?')) {
    replyAndClose(fd, "404 Not Found", "", "Not found. Use /stream\n");
    return;
  }
  if (webAuthEnabled()) {
    char auth[128];
    bool ok = tokenOk(path) || (findHeader(headers, "Authorization", auth, sizeof auth) && webAuthHeaderOk(auth));
    if (!ok) {
      replyAndClose(fd, "401 Unauthorized", "WWW-Authenticate: Basic realm=\"ESP32-CAM\"\r\n", "401 Unauthorized\n");
      return;
    }
  }
  if (!camOk() || webOtaActive()) {
    replyAndClose(fd, "503 Service Unavailable", "", "Camera is not available\n");
    return;
  }
  if (s_count >= STREAM_MAX_CLIENTS) {
    replyAndClose(fd, "503 Service Unavailable", "Retry-After: 5\r\n", "Too many stream clients\n");
    return;
  }
  if (!sendAll(fd, HDR_STREAM, sizeof HDR_STREAM - 1)) {
    close(fd);
    return;
  }
  s_clients[s_count] = fd;
  s_count = s_count + 1;
}

static void dropClient(int i) {
  close(s_clients[i]);
  s_clients[i] = s_clients[s_count - 1];
  s_count = s_count - 1;
}

static void streamTask(void*) {
  uint32_t fpsT0 = millis(), fpsN = 0, last = 0;
  for (;;) {
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(s_listen, &rf);
    timeval tv = {0, s_count ? 0 : 250000};
    if (select(s_listen + 1, &rf, nullptr, nullptr, &tv) > 0 && FD_ISSET(s_listen, &rf)) acceptClient();

    if (webOtaActive()) {
      while (s_count > 0) dropClient(s_count - 1);
    }
    if (s_count == 0) {
      s_fps = 0;
      fpsN = 0;
      fpsT0 = millis();
      continue;
    }

    int maxFps = camMaxFps();
    if (maxFps > 0) {
      uint32_t gap = 1000 / maxFps, el = millis() - last;
      if (el < gap) vTaskDelay(pdMS_TO_TICKS(gap - el));
    }
    last = millis();

    camera_fb_t* fb = camCapture(false);
    if (!fb) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    char hdr[112];
    int hl = snprintf(hdr, sizeof hdr, "--" BOUNDARY "\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n",
                      (unsigned)fb->len);
    // С конца: dropClient переносит последнего клиента на место выбывшего.
    for (int i = s_count - 1; i >= 0; --i) {
      int fd = s_clients[i];
      if (!sendAll(fd, hdr, hl) || !sendAll(fd, fb->buf, fb->len) || !sendAll(fd, "\r\n", 2)) dropClient(i);
    }
    esp_camera_fb_return(fb);

    ++fpsN;
    uint32_t now = millis();
    if (now - fpsT0 >= 2000) {
      s_fps = fpsN * 1000.0f / (now - fpsT0);
      fpsN = 0;
      fpsT0 = now;
    }
  }
}

bool streamStart() {
  s_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
  if (s_listen < 0) return false;
  int one = 1;
  setsockopt(s_listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons(STREAM_PORT);
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(s_listen, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(s_listen, 4) != 0) {
    close(s_listen);
    s_listen = -1;
    Serial.println("[stream] не удалось открыть порт");
    return false;
  }
  xTaskCreatePinnedToCore(streamTask, "stream", 6144, nullptr, 4, nullptr, 1);
  Serial.printf("[stream] порт %d\n", STREAM_PORT);
  return true;
}

void streamJson(JsonOut& j) {
  j.obj("stream");
  j.num("port", STREAM_PORT).num("clients", s_count).num("max", STREAM_MAX_CLIENTS);
  j.real("fps", s_fps, 1).str("token", webStreamToken());
  j.end();
}
