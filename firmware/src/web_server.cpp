#include "web_server.h"

#include <Arduino.h>
#include <Update.h>
#include <WiFi.h>
#include <esp_http_server.h>
#include <mbedtls/base64.h>
#include <sys/time.h>
#include <time.h>

#include "camera_ctl.h"
#include "config.h"
#include "flash_led.h"
#include "net.h"
#include "storage.h"
#include "stream_server.h"
#include "system.h"
#include "timelapse.h"
#include "util.h"
#include "web_index.h"

static httpd_handle_t s_http = nullptr;
static char s_authHeader[112] = "";  // "Basic base64(admin:пароль)"; пусто — без пароля
static char s_token[20] = "";
static volatile bool s_ota = false;

bool webAuthEnabled() { return s_authHeader[0] != 0; }
bool webAuthHeaderOk(const char* v) { return !s_authHeader[0] || (v && strcmp(v, s_authHeader) == 0); }
const char* webStreamToken() { return s_token; }
bool webOtaActive() { return s_ota; }

static bool authOk(httpd_req_t* req) {
  if (!s_authHeader[0]) return true;
  char v[128];
  if (httpd_req_get_hdr_value_str(req, "Authorization", v, sizeof v) != ESP_OK) return false;
  return strcmp(v, s_authHeader) == 0;
}

static esp_err_t authFail(httpd_req_t* req) {
  httpd_resp_set_status(req, "401 Unauthorized");
  httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"ESP32-CAM\"");
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_sendstr(req, "401 Unauthorized");
}

#define REQUIRE_AUTH(req)                      \
  do {                                         \
    if (!authOk(req)) return authFail(req);    \
  } while (0)

// ---------------------------------------------------------------- страница

static esp_err_t h_index(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  return httpd_resp_send(req, reinterpret_cast<const char*>(INDEX_HTML_GZ), INDEX_HTML_GZ_LEN);
}

static esp_err_t h_favicon(httpd_req_t* req) {
  httpd_resp_set_status(req, "204 No Content");
  return httpd_resp_send(req, nullptr, 0);
}

// ---------------------------------------------------------------- состояние

static esp_err_t h_status(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  JsonOut j(2048);
  j.obj();
  sysJson(j);
  netJson(j);
  camStatusJson(j);
  streamJson(j);
  sdJson(j);
  ledJson(j);
  tlJson(j);
  j.bln("auth", webAuthEnabled());
  j.end();
  return sendJson(req, j);
}

// ---------------------------------------------------------------- камера

static esp_err_t h_camera(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  JsonOut j(1024);
  j.obj();
  camJson(j);
  j.end();
  return sendJson(req, j);
}

static esp_err_t h_camera_set(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  Params q;
  q.fromQuery(req);
  char var[24];
  if (!q.get("var", var, sizeof var) || !q.has("val")) return sendError(req, 400, "нужны var и val");
  if (!camSet(var, (int)q.getInt("val", 0))) return sendError(req, 400, "параметр не принят");
  return h_camera(req);
}

static esp_err_t h_camera_reset(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  camResetDefaults();
  return h_camera(req);
}

static esp_err_t h_capture(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  Params q;
  q.fromQuery(req);
  long flash = q.getInt("flash", -1);
  bool useFlash = flash < 0 ? ledSnapFlash() : flash > 0;
  bool save = q.getInt("save", 0) != 0;

  camera_fb_t* fb = camCapture(useFlash);
  if (!fb) return sendError(req, 503, "камера не дала кадр");

  if (save) {
    char path[96] = "";
    bool ok = sdSaveJpeg("photo", fb->buf, fb->len, path, sizeof path);
    size_t len = fb->len;
    esp_camera_fb_return(fb);
    if (!ok) return sendError(req, 503, sdLastError());
    JsonOut j(256);
    j.obj().bln("ok", true).str("path", path).num("size", len).end();
    return sendJson(req, j);
  }

  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=capture.jpg");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  esp_err_t e = httpd_resp_send(req, reinterpret_cast<const char*>(fb->buf), fb->len);
  esp_camera_fb_return(fb);
  return e;
}

// ---------------------------------------------------------------- вспышка и таймлапс

static esp_err_t h_led(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  Params q;
  q.fromQuery(req);
  ledApply(q);
  JsonOut j(256);
  j.obj();
  ledJson(j);
  j.end();
  return sendJson(req, j);
}

static esp_err_t h_timelapse(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  Params q;
  q.fromQuery(req);
  tlApply(q);
  JsonOut j(256);
  j.obj();
  tlJson(j);
  j.end();
  return sendJson(req, j);
}

// ---------------------------------------------------------------- карта

static const char* mimeFor(const char* path) {
  const char* dot = strrchr(path, '.');
  if (!dot) return "application/octet-stream";
  if (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg")) return "image/jpeg";
  if (!strcasecmp(dot, ".avi")) return "video/x-msvideo";
  if (!strcasecmp(dot, ".txt") || !strcasecmp(dot, ".log")) return "text/plain; charset=utf-8";
  if (!strcasecmp(dot, ".json")) return "application/json";
  return "application/octet-stream";
}

static esp_err_t h_files(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  Params q;
  q.fromQuery(req);
  char dir[128] = "/";
  q.get("dir", dir, sizeof dir);
  JsonOut j(4096);
  char err[64];
  if (!sdList(dir, (int)q.getInt("offset", 0), (int)q.getInt("limit", 60), j, err, sizeof err)) {
    return sendError(req, 404, err);
  }
  return sendJson(req, j);
}

static esp_err_t h_sdfile(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  if (!sdReady(false)) return sendError(req, 503, "нет карты");
  char path[160];
  const char* u = req->uri + 3;  // после "/sd"
  size_t n = strcspn(u, "?");
  if (n == 0 || n >= sizeof path) return sendError(req, 400, "неверный путь");
  memcpy(path, u, n);
  path[n] = 0;
  urlDecode(path);
  char fs[200];
  if (!sdFsPath(path, fs, sizeof fs)) return sendError(req, 400, "неверный путь");
  FILE* f = fopen(fs, "rb");
  if (!f) return sendError(req, 404, "нет файла");

  httpd_resp_set_type(req, mimeFor(path));
  httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400");
  Params q;
  q.fromQuery(req);
  char disp[96];
  if (q.getInt("dl", 0)) {
    const char* base = strrchr(path, '/');
    snprintf(disp, sizeof disp, "attachment; filename=\"%s\"", base ? base + 1 : path);
    httpd_resp_set_hdr(req, "Content-Disposition", disp);
  }

  const size_t chunk = 8192;
  char* buf = static_cast<char*>(psAlloc(chunk));
  if (!buf) {
    fclose(f);
    return sendError(req, 500, "нет памяти");
  }
  esp_err_t e = ESP_OK;
  size_t r;
  while ((r = fread(buf, 1, chunk, f)) > 0) {
    if (httpd_resp_send_chunk(req, buf, r) != ESP_OK) {
      e = ESP_FAIL;
      break;
    }
  }
  fclose(f);
  free(buf);
  if (e == ESP_OK) e = httpd_resp_send_chunk(req, nullptr, 0);
  return e;
}

static esp_err_t h_delete(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  Params q;
  q.fromQuery(req);
  char path[160];
  if (!q.get("path", path, sizeof path)) return sendError(req, 400, "нужен path");
  char err[64];
  int r = sdDelete(path, err, sizeof err);
  if (r < 0) return sendError(req, 409, err);
  JsonOut j(64);
  j.obj().bln("ok", true).bln("job", r == 1).end();
  return sendJson(req, j);
}

// ---------------------------------------------------------------- сеть и время

static esp_err_t h_net_get(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  JsonOut j(512);
  j.obj();
  netConfigJson(j);
  netJson(j);
  j.end();
  return sendJson(req, j);
}

static esp_err_t h_net_post(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  Params p;
  if (!p.fromBody(req, 1024)) return sendError(req, 400, "не удалось прочитать форму");
  char err[96];
  if (!netSaveConfig(p, err, sizeof err)) return sendError(req, 400, err);
  JsonOut j(128);
  j.obj().bln("ok", true).str("host", netHostname()).end();
  sysScheduleReboot(1500);
  return sendJson(req, j);
}

static esp_err_t h_scan(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  Params q;
  q.fromQuery(req);
  if (q.getInt("start", 0)) netScanStart();
  JsonOut j(1024);
  netScanJson(j);
  return sendJson(req, j);
}

static esp_err_t h_time(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  Params q;
  q.fromQuery(req);
  long epoch = q.getInt("epoch", 0);
  if (epoch < 1700000000L) return sendError(req, 400, "нужен epoch");
  if (!timeValid() || q.getInt("force", 0)) {
    struct timeval tv;
    tv.tv_sec = epoch;
    tv.tv_usec = 0;
    settimeofday(&tv, nullptr);
  }
  JsonOut j(64);
  j.obj().bln("ok", timeValid()).num("now", (long long)time(nullptr)).end();
  return sendJson(req, j);
}

// ---------------------------------------------------------------- система

static esp_err_t h_ota(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  int remaining = req->content_len;
  if (remaining <= 0) return sendError(req, 400, "пустой файл");
  if (!Update.begin(remaining)) return sendError(req, 400, Update.errorString());

  s_ota = true;
  ledSetTorch(0);
  Serial.printf("[ota] приём %d байт\n", remaining);
  const size_t chunk = 4096;
  char* buf = static_cast<char*>(malloc(chunk));
  bool ok = buf != nullptr;
  int timeouts = 0;
  while (ok && remaining > 0) {
    int r = httpd_req_recv(req, buf, remaining < (int)chunk ? remaining : (int)chunk);
    if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
    if (r <= 0) {  // соединение оборвалось — ответить уже некому
      free(buf);
      Update.abort();
      s_ota = false;
      return ESP_FAIL;
    }
    if (Update.write(reinterpret_cast<uint8_t*>(buf), r) != (size_t)r) ok = false;
    remaining -= r;
  }
  free(buf);
  if (!ok || !Update.end(true)) {
    const char* e = Update.hasError() ? Update.errorString() : "нет памяти";
    Serial.printf("[ota] ошибка: %s\n", e);
    Update.abort();
    s_ota = false;
    return sendError(req, 500, e);
  }
  Serial.println("[ota] готово");
  JsonOut j(64);
  j.obj().bln("ok", true).end();
  sysScheduleReboot(1000);
  return sendJson(req, j);
}

static esp_err_t h_reboot(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  sysScheduleReboot(500);
  JsonOut j(32);
  j.obj().bln("ok", true).end();
  return sendJson(req, j);
}

static esp_err_t h_factory(httpd_req_t* req) {
  REQUIRE_AUTH(req);
  sysFactoryReset();
  sysScheduleReboot(500);
  JsonOut j(32);
  j.obj().bln("ok", true).end();
  return sendJson(req, j);
}

// Чужой адрес в режиме точки доступа — это проверка captive-портала телефона:
// отправляем на страницу камеры, и телефон сам предлагает её открыть.
static esp_err_t h_notfound(httpd_req_t* req, httpd_err_code_t) {
  char host[64] = "";
  httpd_req_get_hdr_value_str(req, "Host", host, sizeof host);
  if (netApActive() && !netIsOwnHost(host)) {
    static char loc[40];
    snprintf(loc, sizeof loc, "http://%s/", WiFi.softAPIP().toString().c_str());
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", loc);
    return httpd_resp_send(req, nullptr, 0);
  }
  httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
  return ESP_OK;
}

// ---------------------------------------------------------------- запуск

static void reg(const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*)) {
  httpd_uri_t u = {};
  u.uri = uri;
  u.method = method;
  u.handler = handler;
  u.user_ctx = nullptr;
  if (httpd_register_uri_handler(s_http, &u) != ESP_OK) Serial.printf("[web] не зарегистрирован %s\n", uri);
}

bool webStart() {
  const char* pw = sysRecovery() ? "" : netWebPass();
  if (pw[0]) {
    char plain[80];
    snprintf(plain, sizeof plain, "%s:%s", WEB_USER, pw);
    unsigned char b64[128];
    size_t olen = 0;
    if (mbedtls_base64_encode(b64, sizeof b64, &olen, reinterpret_cast<const unsigned char*>(plain),
                              strlen(plain)) == 0) {
      snprintf(s_authHeader, sizeof s_authHeader, "Basic %.*s", (int)olen, reinterpret_cast<char*>(b64));
    }
  }
  snprintf(s_token, sizeof s_token, "%08x%08x", (unsigned)esp_random(), (unsigned)esp_random());

  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.server_port = HTTP_PORT;
  cfg.ctrl_port = 32768;
  cfg.max_uri_handlers = 24;
  cfg.max_open_sockets = 5;
  cfg.lru_purge_enable = true;
  cfg.stack_size = 8192;
  cfg.recv_wait_timeout = 10;
  cfg.send_wait_timeout = 10;
  cfg.uri_match_fn = httpd_uri_match_wildcard;
  if (httpd_start(&s_http, &cfg) != ESP_OK) {
    Serial.println("[web] сервер не запустился");
    return false;
  }

  reg("/", HTTP_GET, h_index);
  reg("/favicon.ico", HTTP_GET, h_favicon);
  reg("/api/status", HTTP_GET, h_status);
  reg("/api/camera", HTTP_GET, h_camera);
  reg("/api/camera/set", HTTP_POST, h_camera_set);
  reg("/api/camera/reset", HTTP_POST, h_camera_reset);
  reg("/capture", HTTP_GET, h_capture);
  reg("/api/led", HTTP_POST, h_led);
  reg("/api/timelapse", HTTP_POST, h_timelapse);
  reg("/api/files", HTTP_GET, h_files);
  reg("/sd/*", HTTP_GET, h_sdfile);
  reg("/api/delete", HTTP_POST, h_delete);
  reg("/api/net", HTTP_GET, h_net_get);
  reg("/api/net", HTTP_POST, h_net_post);
  reg("/api/scan", HTTP_GET, h_scan);
  reg("/api/time", HTTP_POST, h_time);
  reg("/api/ota", HTTP_POST, h_ota);
  reg("/api/reboot", HTTP_POST, h_reboot);
  reg("/api/factory", HTTP_POST, h_factory);
  httpd_register_err_handler(s_http, HTTPD_404_NOT_FOUND, h_notfound);

  Serial.printf("[web] порт %d%s\n", HTTP_PORT, s_authHeader[0] ? ", с паролем" : "");
  return true;
}
