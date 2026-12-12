#include "util.h"

#include <time.h>

#include <cmath>

// ---------------------------------------------------------------- память

void* psAlloc(size_t n) {
  void* p = psramFound() ? ps_malloc(n) : nullptr;
  return p ? p : malloc(n);
}

void* psRealloc(void* p, size_t n) {
  void* q = psramFound() ? ps_realloc(p, n) : nullptr;
  return q ? q : realloc(p, n);
}

bool timeValid() { return time(nullptr) > 1700000000; }

// ---------------------------------------------------------------- JsonOut

JsonOut::JsonOut(size_t reserve) {
  cap_ = reserve < 64 ? 64 : reserve;
  buf_ = static_cast<char*>(psAlloc(cap_));
  if (!buf_) {
    cap_ = 0;
    oom_ = true;
  } else {
    buf_[0] = 0;
  }
  close_[0] = 0;
  first_[0] = true;
}

JsonOut::~JsonOut() { free(buf_); }

void JsonOut::put(const char* s, size_t n) {
  if (oom_) return;
  if (len_ + n + 1 > cap_) {
    size_t want = cap_ * 2;
    if (want < len_ + n + 64) want = len_ + n + 64;
    char* nb = static_cast<char*>(psRealloc(buf_, want));
    if (!nb) {
      oom_ = true;
      return;
    }
    buf_ = nb;
    cap_ = want;
  }
  memcpy(buf_ + len_, s, n);
  len_ += n;
  buf_[len_] = 0;
}

void JsonOut::quoted(const char* s) {
  ch('"');
  if (s) {
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
      switch (*p) {
        case '"':  put("\\\"", 2); break;
        case '\\': put("\\\\", 2); break;
        case '\n': put("\\n", 2); break;
        case '\r': put("\\r", 2); break;
        case '\t': put("\\t", 2); break;
        default:
          if (*p < 0x20) {
            char u[8];
            snprintf(u, sizeof u, "\\u%04x", *p);
            put(u);
          } else {
            ch(static_cast<char>(*p));
          }
      }
    }
  }
  ch('"');
}

void JsonOut::item(const char* key) {
  if (!first_[depth_]) ch(',');
  first_[depth_] = false;
  if (key) {
    quoted(key);
    ch(':');
  }
}

JsonOut& JsonOut::obj(const char* key) {
  item(key);
  ch('{');
  if (depth_ < kMaxDepth) {
    ++depth_;
    close_[depth_] = '}';
    first_[depth_] = true;
  }
  return *this;
}

JsonOut& JsonOut::arr(const char* key) {
  item(key);
  ch('[');
  if (depth_ < kMaxDepth) {
    ++depth_;
    close_[depth_] = ']';
    first_[depth_] = true;
  }
  return *this;
}

JsonOut& JsonOut::end() {
  if (depth_ > 0) {
    ch(close_[depth_]);
    --depth_;
  }
  return *this;
}

JsonOut& JsonOut::num(const char* key, long long v) {
  item(key);
  char b[24];
  snprintf(b, sizeof b, "%lld", v);
  put(b);
  return *this;
}

JsonOut& JsonOut::real(const char* key, double v, int digits) {
  item(key);
  if (!std::isfinite(v)) v = 0;
  char b[32];
  snprintf(b, sizeof b, "%.*f", digits, v);
  put(b);
  return *this;
}

JsonOut& JsonOut::bln(const char* key, bool v) {
  item(key);
  put(v ? "true" : "false");
  return *this;
}

JsonOut& JsonOut::str(const char* key, const char* v) {
  item(key);
  quoted(v ? v : "");
  return *this;
}

// ---------------------------------------------------------------- Params

Params::~Params() { free(buf_); }

bool Params::fromQuery(httpd_req_t* req) {
  size_t n = httpd_req_get_url_query_len(req);
  buf_ = static_cast<char*>(malloc(n + 1));
  if (!buf_) return false;
  buf_[0] = 0;
  if (n > 0 && httpd_req_get_url_query_str(req, buf_, n + 1) != ESP_OK) buf_[0] = 0;
  return true;
}

bool Params::fromBody(httpd_req_t* req, size_t maxLen) {
  size_t n = req->content_len;
  if (n > maxLen) return false;
  buf_ = static_cast<char*>(malloc(n + 1));
  if (!buf_) return false;
  size_t got = 0;
  int timeouts = 0;
  while (got < n) {
    int r = httpd_req_recv(req, buf_ + got, n - got);
    if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) continue;
    if (r <= 0) {
      buf_[0] = 0;
      return false;
    }
    got += r;
  }
  buf_[n] = 0;
  return true;
}

bool Params::has(const char* key) const {
  if (!buf_) return false;
  char t[2];
  esp_err_t e = httpd_query_key_value(buf_, key, t, sizeof t);
  return e == ESP_OK || e == ESP_ERR_HTTPD_RESULT_TRUNC;
}

bool Params::get(const char* key, char* out, size_t outLen) const {
  if (!buf_ || !outLen) return false;
  char tmp[256];  // значение в URL-кодировке длиннее декодированного
  if (httpd_query_key_value(buf_, key, tmp, sizeof tmp) != ESP_OK) return false;
  urlDecode(tmp);
  if (strlen(tmp) >= outLen) return false;
  strcpy(out, tmp);
  return true;
}

long Params::getInt(const char* key, long def) const {
  char t[24];
  if (!get(key, t, sizeof t) || !t[0]) return def;
  char* e = nullptr;
  long v = strtol(t, &e, 10);
  return (e && *e == 0) ? v : def;
}

// ---------------------------------------------------------------- строки

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void urlDecode(char* s) {
  char* w = s;
  for (char* r = s; *r; ++r) {
    if (*r == '+') {
      *w++ = ' ';
    } else if (*r == '%' && r[1] && r[2] && hexVal(r[1]) >= 0 && hexVal(r[2]) >= 0) {
      *w++ = static_cast<char>(hexVal(r[1]) * 16 + hexVal(r[2]));
      r += 2;
    } else {
      *w++ = *r;
    }
  }
  *w = 0;
}

bool isSafePath(const char* p) {
  if (!p || p[0] != '/') return false;
  if (strlen(p) > 120) return false;
  if (strstr(p, "..") || strchr(p, '\\')) return false;
  return true;
}

// ---------------------------------------------------------------- ответы

esp_err_t sendJson(httpd_req_t* req, const JsonOut& j) {
  if (!j.ok()) return sendError(req, 500, "out of memory");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, j.c_str(), j.length());
}

esp_err_t sendError(httpd_req_t* req, int code, const char* msg) {
  const char* line;
  switch (code) {
    case 400: line = "400 Bad Request"; break;
    case 404: line = "404 Not Found"; break;
    case 409: line = "409 Conflict"; break;
    case 503: line = "503 Service Unavailable"; break;
    default:  line = "500 Internal Server Error"; break;
  }
  httpd_resp_set_status(req, line);
  JsonOut j(128);
  j.obj().bln("ok", false).str("err", msg).end();
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, j.c_str(), j.length());
}
