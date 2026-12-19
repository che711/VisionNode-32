#include "net.h"

#include <Arduino.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <time.h>

#include "config.h"
#include "system.h"
#include "util.h"

struct NetCfg {
  char ssid[33];
  char pass[65];
  char host[32];
  char apPass[65];
  char tz[64];
  char webPass[65];
};

static NetCfg s_cfg;
static bool s_recovery = false;
static bool s_staEnabled = false;  // пытаться подключаться к роутеру
static bool s_apOn = false;
static bool s_staUp = false;
static bool s_mdnsOn = false;
static bool s_ntpOn = false;
static uint32_t s_attemptAt = 0;   // последняя попытка подключения
static uint32_t s_lostAt = 0;      // с какого момента нет связи с роутером
static uint8_t s_fails = 0;        // попыток подряд без успеха — для паузы между ними
// Пишутся из задачи событий Wi-Fi, читаются в netLoop.
static volatile bool s_failed = false;     // попытка закончилась отказом роутера
static volatile uint32_t s_failedAt = 0;
static uint32_t s_staUpAt = 0;
static uint32_t s_blinkAt = 0;
static bool s_blink = false;
static DNSServer s_dns;
static char s_apSsid[24] = "";
static char s_apIp[16] = "192.168.4.1";

// ---------------------------------------------------------------- настройки

static void loadStr(Preferences& p, const char* key, char* out, size_t len, const char* def) {
  if (p.isKey(key)) {
    p.getString(key, out, len);
  } else {
    strlcpy(out, def, len);
  }
}

static void loadConfig() {
  Preferences p;
  p.begin("net", true);
  loadStr(p, "ssid", s_cfg.ssid, sizeof s_cfg.ssid, DEFAULT_WIFI_SSID);
  loadStr(p, "pass", s_cfg.pass, sizeof s_cfg.pass, DEFAULT_WIFI_PASS);
  loadStr(p, "host", s_cfg.host, sizeof s_cfg.host, DEFAULT_HOSTNAME);
  loadStr(p, "appass", s_cfg.apPass, sizeof s_cfg.apPass, DEFAULT_AP_PASS);
  loadStr(p, "tz", s_cfg.tz, sizeof s_cfg.tz, DEFAULT_TZ);
  loadStr(p, "webpass", s_cfg.webPass, sizeof s_cfg.webPass, "");
  p.end();
  if (!s_cfg.host[0]) strlcpy(s_cfg.host, DEFAULT_HOSTNAME, sizeof s_cfg.host);
  if (strlen(s_cfg.apPass) < 8) strlcpy(s_cfg.apPass, DEFAULT_AP_PASS, sizeof s_cfg.apPass);
}

static void saveConfig(const NetCfg& c) {
  Preferences p;
  p.begin("net", false);
  p.putString("ssid", c.ssid);
  p.putString("pass", c.pass);
  p.putString("host", c.host);
  p.putString("appass", c.apPass);
  p.putString("tz", c.tz);
  p.putString("webpass", c.webPass);
  p.end();
}

static bool validHost(const char* h) {
  size_t n = strlen(h);
  if (n == 0 || n > 31 || h[0] == '-' || h[n - 1] == '-') return false;
  for (size_t i = 0; i < n; ++i) {
    char c = h[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  }
  return true;
}

// ---------------------------------------------------------------- Wi-Fi

static void startMdns() {
  if (s_mdnsOn) return;
  if (MDNS.begin(s_cfg.host)) {
    MDNS.addService("http", "tcp", HTTP_PORT);
    s_mdnsOn = true;
  }
}

static void startAp() {
  WiFi.mode(WIFI_AP_STA);  // STA нужен и для поиска сетей из веб-интерфейса
  WiFi.softAP(s_apSsid, s_cfg.apPass);
  IPAddress ip = WiFi.softAPIP();
  strlcpy(s_apIp, ip.toString().c_str(), sizeof s_apIp);
  s_dns.setErrorReplyCode(DNSReplyCode::NoError);
  s_dns.start(53, "*", ip);
  s_apOn = true;
  startMdns();
  Serial.printf("[net] точка доступа %s, http://%s/\n", s_apSsid, s_apIp);
}

static void stopAp() {
  s_dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  s_apOn = false;
  Serial.println("[net] точка доступа выключена");
}

static void beginSta() {
  s_attemptAt = millis();
  s_failed = false;
  if (s_fails < 255) ++s_fails;
  WiFi.begin(s_cfg.ssid, s_cfg.pass[0] ? s_cfg.pass : nullptr);
}

// Пауза перед следующей попыткой после отказа: 2, 4, 8 с… до потолка.
static uint32_t retryDelay() {
  uint32_t cap = s_apOn ? WIFI_RETRY_AP_MS : WIFI_ATTEMPT_MS;
  uint32_t d = 1000u << (s_fails < 5 ? s_fails : 5);
  return d < cap ? d : cap;
}

static void onWifiEvent(arduino_event_id_t ev, arduino_event_info_t info) {
  switch (ev) {
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
      Serial.printf("[net] %lu мс: связь с роутером, канал %u, жду IP\n", millis(),
                    info.wifi_sta_connected.channel);
      break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED: {
      uint8_t r = info.wifi_sta_disconnected.reason;
      Serial.printf("[net] %lu мс: отказ, причина %u (%s)\n", millis(), r,
                    WiFi.disconnectReasonName((wifi_err_reason_t)r));
      // ASSOC_LEAVE — отключились сами (WiFi.disconnect), это не отказ роутера.
      if (r != WIFI_REASON_ASSOC_LEAVE) {
        s_failedAt = millis();
        s_failed = true;
      }
      break;
    }
    default:
      break;
  }
}

static void onStaUp() {
  Serial.printf("[net] %lu мс: %s, http://%s/ (http://%s.local/), RSSI %d\n", millis(), s_cfg.ssid,
                WiFi.localIP().toString().c_str(), s_cfg.host, WiFi.RSSI());
  startMdns();
  if (!s_ntpOn) {
    configTzTime(s_cfg.tz, NTP_SERVER_1, NTP_SERVER_2);
    s_ntpOn = true;
  }
}

void netInit(bool recovery) {
  s_recovery = recovery;
  loadConfig();
  setenv("TZ", s_cfg.tz, 1);
  tzset();

  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(s_apSsid, sizeof s_apSsid, "ESP32-CAM-%02X%02X", mac[4], mac[5]);

  WiFi.persistent(false);  // свои настройки храним сами, в NVS прошивки
  WiFi.setHostname(s_cfg.host);
  WiFi.onEvent(onWifiEvent);

  // В режиме восстановления роутер тоже ищем: камеру, которую несколько раз подряд
  // передёрнули по питанию, иначе было не найти в домашней сети до следующей перезагрузки.
  s_staEnabled = s_cfg.ssid[0] != 0;
  if (s_staEnabled) {
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);  // повторы делает netLoop, чтобы не мешать точке доступа
  }
  if (recovery || !s_staEnabled) startAp();
  if (s_staEnabled) {
    Serial.printf("[net] %lu мс: подключаюсь к %s\n", millis(), s_cfg.ssid);
    beginSta();
  }
  WiFi.setSleep(false);  // без энергосбережения поток идёт ровнее
  s_lostAt = millis();
}

void netLoop() {
  uint32_t now = millis();
  if (s_apOn) s_dns.processNextRequest();

  bool up = s_staEnabled && WiFi.status() == WL_CONNECTED;

  // Красный светодиод: часто мигает — ищет роутер, редко — работает точка доступа.
  if (up) {
    if (s_blink) {
      s_blink = false;
      statusLed(false);
    }
  } else if (now - s_blinkAt > (s_apOn ? 1000u : 200u)) {
    s_blinkAt = now;
    s_blink = !s_blink;
    statusLed(s_blink);
  }

  if (!s_staEnabled) return;

  if (up && !s_staUp) {
    s_staUp = true;
    s_staUpAt = now;
    s_fails = 0;
    onStaUp();
  } else if (!up && s_staUp) {
    s_staUp = false;
    s_lostAt = now;
    Serial.println("[net] связь с роутером потеряна");
  }

  if (up) {
    // Роутер есть, к своей точке никто не подключён — гасим её.
    if (s_apOn && WiFi.softAPgetStationNum() == 0 && now - s_staUpAt > 10000) stopAp();
    return;
  }

  if (!s_apOn && now - s_lostAt > WIFI_FALLBACK_MS) startAp();

  // Попытка подключения перебирает каналы и рвёт связь клиентам точки доступа,
  // поэтому, пока на точке кто-то есть, роутер не ищем.
  bool apBusy = s_apOn && WiFi.softAPgetStationNum() > 0;
  if (apBusy) return;

  if (s_failed) {
    // Роутер отказал — повторяем скоро, а не через полный период.
    if (now - s_failedAt > retryDelay()) beginSta();
  } else if (now - s_attemptAt > WIFI_CONNECT_TIMEOUT_MS) {
    // Попытка не закончилась ни IP, ни отказом (связь есть, а DHCP молчит) —
    // рвём её и начинаем заново. Раньше здесь WiFi.begin звался поверх идущей попытки.
    Serial.printf("[net] %lu мс: за %u с нет IP, переподключаюсь\n", now,
                  (unsigned)(WIFI_CONNECT_TIMEOUT_MS / 1000));
    WiFi.disconnect(false);
    beginSta();
  }
}

bool netApActive() { return s_apOn; }
bool netStaConnected() { return s_staUp; }
const char* netHostname() { return s_cfg.host; }
const char* netTz() { return s_cfg.tz; }
const char* netWebPass() { return s_cfg.webPass; }

void netJson(JsonOut& j) {
  j.obj("net");
  j.str("mode", s_apOn ? (s_staEnabled ? "ap+sta" : "ap") : "sta");
  j.bln("sta", s_staUp).str("ssid", s_cfg.ssid).str("host", s_cfg.host);
  j.str("mac", WiFi.macAddress().c_str());
  if (s_staUp) {
    j.str("ip", WiFi.localIP().toString().c_str()).num("rssi", WiFi.RSSI()).num("ch", WiFi.channel());
  }
  if (s_apOn) {
    j.str("ap_ssid", s_apSsid).str("ap_ip", s_apIp).num("ap_clients", WiFi.softAPgetStationNum());
  }
  j.end();
}

void netConfigJson(JsonOut& j) {
  j.obj("cfg");
  j.str("ssid", s_cfg.ssid).bln("has_pass", s_cfg.pass[0] != 0);
  j.str("host", s_cfg.host).str("tz", s_cfg.tz);
  j.str("ap_ssid", s_apSsid).bln("web_auth", s_cfg.webPass[0] != 0);
  j.end();
}

static bool fail(char* err, size_t errLen, const char* msg) {
  strlcpy(err, msg, errLen);
  return false;
}

// Строковый параметр: нет — true без изменений; есть, но длиннее maxLen — ошибка.
static bool takeStr(const Params& p, const char* key, char* out, size_t maxLen, bool& present) {
  present = p.has(key);
  if (!present) return true;
  return p.get(key, out, maxLen + 1);
}

bool netSaveConfig(const Params& p, char* err, size_t errLen) {
  NetCfg c = s_cfg;
  char v[80];
  bool present;

  if (!takeStr(p, "ssid", v, 32, present)) return fail(err, errLen, "Имя сети длиннее 32 символов");
  if (present) {
    if (strcmp(v, c.ssid) != 0) c.pass[0] = 0;  // новая сеть — старый пароль не подходит
    strlcpy(c.ssid, v, sizeof c.ssid);
  }

  if (!takeStr(p, "pass", v, 63, present)) return fail(err, errLen, "Пароль Wi-Fi длиннее 63 символов");
  if (present && v[0]) {
    if (strlen(v) < 8) return fail(err, errLen, "Пароль Wi-Fi короче 8 символов");
    strlcpy(c.pass, v, sizeof c.pass);
  }

  if (!takeStr(p, "host", v, 31, present)) return fail(err, errLen, "Имя устройства длиннее 31 символа");
  if (present) {
    for (char* q = v; *q; ++q) *q = tolower(*q);
    if (!validHost(v)) return fail(err, errLen, "Имя устройства: латиница, цифры, дефис");
    strlcpy(c.host, v, sizeof c.host);
  }

  if (!takeStr(p, "appass", v, 63, present)) return fail(err, errLen, "Пароль точки доступа длиннее 63 символов");
  if (present && v[0]) {
    if (strlen(v) < 8) return fail(err, errLen, "Пароль точки доступа короче 8 символов");
    strlcpy(c.apPass, v, sizeof c.apPass);
  }

  if (!takeStr(p, "tz", v, sizeof c.tz - 1, present)) return fail(err, errLen, "Слишком длинный часовой пояс");
  if (present && v[0]) strlcpy(c.tz, v, sizeof c.tz);

  if (p.getInt("webpass_clear", 0)) {
    c.webPass[0] = 0;
  } else {
    if (!takeStr(p, "webpass", v, 64, present)) return fail(err, errLen, "Пароль интерфейса длиннее 64 символов");
    if (present && v[0]) strlcpy(c.webPass, v, sizeof c.webPass);
  }

  saveConfig(c);
  s_cfg = c;
  return true;
}

void netScanStart() {
  if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) return;
  WiFi.scanDelete();
  WiFi.scanNetworks(true, false);
}

void netScanJson(JsonOut& j) {
  int n = WiFi.scanComplete();
  j.obj().bln("running", n == WIFI_SCAN_RUNNING).arr("nets");
  for (int i = 0; i < n; ++i) {
    String s = WiFi.SSID(i);
    if (!s.length()) continue;
    j.obj().str("ssid", s.c_str()).num("rssi", WiFi.RSSI(i)).num("ch", WiFi.channel(i));
    j.bln("open", WiFi.encryptionType(i) == WIFI_AUTH_OPEN).end();
  }
  j.end().end();
}

bool netIsOwnHost(const char* host) {
  if (!host || !host[0]) return true;
  char h[64];
  strlcpy(h, host, sizeof h);
  char* colon = strchr(h, ':');
  if (colon) *colon = 0;
  if (strcasecmp(h, s_apIp) == 0) return true;
  if (s_staUp && strcasecmp(h, WiFi.localIP().toString().c_str()) == 0) return true;
  char local[48];
  snprintf(local, sizeof local, "%s.local", s_cfg.host);
  return strcasecmp(h, local) == 0 || strcasecmp(h, s_cfg.host) == 0;
}
