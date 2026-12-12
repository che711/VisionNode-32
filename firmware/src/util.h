#pragma once
#include <Arduino.h>
#include <esp_http_server.h>

// Построитель JSON без внешних библиотек. Буфер растёт в PSRAM (если она есть).
//   JsonOut j; j.obj().num("a", 1).obj("b").str("c", "x").end().end();
class JsonOut {
 public:
  explicit JsonOut(size_t reserve = 1024);
  ~JsonOut();
  JsonOut(const JsonOut&) = delete;
  JsonOut& operator=(const JsonOut&) = delete;

  JsonOut& obj(const char* key = nullptr);
  JsonOut& arr(const char* key = nullptr);
  JsonOut& end();
  JsonOut& num(const char* key, long long v);
  JsonOut& real(const char* key, double v, int digits = 1);
  JsonOut& bln(const char* key, bool v);
  JsonOut& str(const char* key, const char* v);

  const char* c_str() const { return buf_ ? buf_ : ""; }
  size_t length() const { return len_; }
  bool ok() const { return !oom_; }

 private:
  void item(const char* key);
  void put(const char* s, size_t n);
  void put(const char* s) { put(s, strlen(s)); }
  void ch(char c) { put(&c, 1); }
  void quoted(const char* s);

  static const int kMaxDepth = 12;
  char* buf_ = nullptr;
  size_t len_ = 0;
  size_t cap_ = 0;
  bool oom_ = false;
  int depth_ = 0;
  char close_[kMaxDepth + 1];
  bool first_[kMaxDepth + 1];
};

// Параметры из строки запроса (?a=1&b=2) или тела application/x-www-form-urlencoded.
class Params {
 public:
  Params() = default;
  ~Params();
  Params(const Params&) = delete;
  Params& operator=(const Params&) = delete;

  bool fromQuery(httpd_req_t* req);
  bool fromBody(httpd_req_t* req, size_t maxLen = 2048);
  bool has(const char* key) const;
  bool get(const char* key, char* out, size_t outLen) const;  // с URL-декодированием
  long getInt(const char* key, long def) const;

 private:
  char* buf_ = nullptr;
};

void urlDecode(char* s);
bool isSafePath(const char* p);  // абсолютный путь без ".." и обратных слешей
void* psAlloc(size_t n);         // PSRAM, если есть; иначе обычная куча
void* psRealloc(void* p, size_t n);
bool timeValid();                // часы установлены (NTP или из браузера)

esp_err_t sendJson(httpd_req_t* req, const JsonOut& j);
esp_err_t sendError(httpd_req_t* req, int code, const char* msg);
