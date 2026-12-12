#include "storage.h"

#include <Arduino.h>
#include <SD_MMC.h>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include "config.h"
#include "system.h"
#include "util.h"

static bool s_mounted = false;
static uint32_t s_lastTry = 0;
static char s_err[64] = "";
static SemaphoreHandle_t s_mutex = nullptr;
static uint32_t s_seq = 0;

// Кэш объёма: f_getfree не нужен на каждый опрос статуса.
static uint64_t s_total = 0, s_used = 0;
static uint32_t s_infoAt = 0;
static bool s_infoValid = false;

// Фоновое удаление папки.
static volatile bool s_jobBusy = false;
static volatile uint32_t s_jobDone = 0;
static char s_jobPath[128] = "";

static void setErr(const char* e) { strlcpy(s_err, e, sizeof s_err); }

static bool mountNow() {
  s_lastTry = millis();
#if SD_4BIT
  bool ok = SD_MMC.begin(SD_MOUNT, false);
#else
  bool ok = SD_MMC.begin(SD_MOUNT, true);
#endif
  if (ok && SD_MMC.cardType() == CARD_NONE) {
    SD_MMC.end();
    ok = false;
  }
  s_mounted = ok;
  s_infoValid = false;
  if (ok) {
    s_err[0] = 0;
    Serial.printf("[sd] карта %llu МБ, режим %s\n", SD_MMC.cardSize() / (1024ULL * 1024),
                  SD_4BIT ? "4 бит" : "1 бит");
  } else {
    setErr("карта не найдена");
    Serial.println("[sd] карта не найдена");
  }
  return ok;
}

static void unmount() {
  SD_MMC.end();
  s_mounted = false;
  s_infoValid = false;
}

void sdInit() {
  s_mutex = xSemaphoreCreateMutex();
  mountNow();
}

bool sdReady(bool tryMount) {
  if (s_mounted) return true;
  if (tryMount && (s_lastTry == 0 || millis() - s_lastTry > 10000)) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool ok = s_mounted || mountNow();
    xSemaphoreGive(s_mutex);
    return ok;
  }
  return false;
}

const char* sdLastError() { return s_err; }

static void refreshInfo() {
  if (!s_mounted) return;
  if (s_infoValid && millis() - s_infoAt < 5000) return;
  s_total = SD_MMC.totalBytes();
  s_used = SD_MMC.usedBytes();
  s_infoAt = millis();
  s_infoValid = true;
}

static const char* cardTypeName() {
  switch (SD_MMC.cardType()) {
    case CARD_MMC:  return "MMC";
    case CARD_SD:   return "SD";
    case CARD_SDHC: return "SDHC/SDXC";
    default:        return "";
  }
}

void sdJson(JsonOut& j) {
  j.obj("sd");
  j.bln("ok", s_mounted).num("bus", SD_4BIT ? 4 : 1);
  if (s_mounted) {
    refreshInfo();
    j.str("type", cardTypeName()).num("total", s_total).num("used", s_used);
  } else {
    j.str("err", s_err);
  }
  j.obj("job").bln("busy", s_jobBusy).num("done", s_jobDone).str("path", s_jobPath).end();
  j.end();
}

bool sdFsPath(const char* apiPath, char* out, size_t outLen) {
  if (!isSafePath(apiPath)) return false;
  int n = snprintf(out, outLen, "%s%s", SD_MOUNT, apiPath);
  return n > 0 && (size_t)n < outLen;
}

static bool exists(const char* fs) {
  struct stat st;
  return stat(fs, &st) == 0;
}

static bool ensureDir(const char* fs) {
  if (mkdir(fs, 0775) == 0 || errno == EEXIST) return true;
  return exists(fs);
}

// ---------------------------------------------------------------- запись снимка

bool sdSaveJpeg(const char* folder, const uint8_t* data, size_t len, char* path, size_t pathLen) {
  if (!sdReady(true)) {
    setErr("нет карты");
    return false;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  bool ok = false;
  do {
    refreshInfo();
    if (s_total && s_total - s_used < SD_MIN_FREE_BYTES) {
      setErr("карта заполнена");
      break;
    }

    char sub[16], base[24];
    if (timeValid()) {
      time_t now = time(nullptr);
      struct tm t;
      localtime_r(&now, &t);
      strftime(sub, sizeof sub, "%Y%m%d", &t);
      strftime(base, sizeof base, "%H%M%S", &t);
    } else {
      strlcpy(sub, "nodate", sizeof sub);
      snprintf(base, sizeof base, "b%u_%u", (unsigned)sysBootCount(), (unsigned)++s_seq);
    }

    char dir[64], fs[128];
    snprintf(dir, sizeof dir, "%s/%s", SD_MOUNT, folder);
    if (!ensureDir(dir)) {
      setErr("не создать папку");
      unmount();
      break;
    }
    snprintf(dir, sizeof dir, "%s/%s/%s", SD_MOUNT, folder, sub);
    if (!ensureDir(dir)) {
      setErr("не создать папку");
      unmount();
      break;
    }

    snprintf(fs, sizeof fs, "%s/%s.jpg", dir, base);
    for (int i = 1; exists(fs) && i < 100; ++i) snprintf(fs, sizeof fs, "%s/%s_%d.jpg", dir, base, i);

    FILE* f = fopen(fs, "wb");
    if (!f) {
      setErr("не открыть файл");
      unmount();
      break;
    }
    size_t w = fwrite(data, 1, len, f);
    bool closed = fclose(f) == 0;
    if (w != len || !closed) {
      unlink(fs);
      setErr("ошибка записи");
      unmount();
      break;
    }
    s_used += len;
    strlcpy(path, fs + strlen(SD_MOUNT), pathLen);
    s_err[0] = 0;
    ok = true;
  } while (false);
  xSemaphoreGive(s_mutex);
  return ok;
}

// ---------------------------------------------------------------- список файлов

struct Ent {
  char name[48];
  uint8_t dir;
};

static int entCmp(const void* a, const void* b) {
  const Ent* x = static_cast<const Ent*>(a);
  const Ent* y = static_cast<const Ent*>(b);
  if (x->dir != y->dir) return x->dir ? -1 : 1;  // папки первыми
  return strcmp(y->name, x->name);                 // новые сверху
}

static bool skipName(const char* n) {
  return n[0] == '.' || strcmp(n, "System Volume Information") == 0;
}

bool sdList(const char* dir, int offset, int limit, JsonOut& j, char* err, size_t errLen) {
  char fs[160];
  if (!sdFsPath(dir, fs, sizeof fs)) {
    strlcpy(err, "неверный путь", errLen);
    return false;
  }
  if (!sdReady(true)) {
    strlcpy(err, "нет карты", errLen);
    return false;
  }
  size_t fl = strlen(fs);
  if (fl > 1 && fs[fl - 1] == '/' && strcmp(dir, "/") != 0) fs[fl - 1] = 0;

  DIR* d = opendir(fs);
  if (!d) {
    strlcpy(err, "папка не найдена", errLen);
    return false;
  }
  size_t cap = 256, n = 0;
  Ent* e = static_cast<Ent*>(psAlloc(cap * sizeof(Ent)));
  struct dirent* de;
  while (e && (de = readdir(d)) != nullptr) {
    if (skipName(de->d_name) || strlen(de->d_name) >= sizeof(Ent::name)) continue;
    if (n == cap) {
      if (cap >= 32768) break;
      Ent* ne = static_cast<Ent*>(psRealloc(e, cap * 2 * sizeof(Ent)));
      if (!ne) break;
      e = ne;
      cap *= 2;
    }
    strlcpy(e[n].name, de->d_name, sizeof(Ent::name));
    e[n].dir = de->d_type == DT_DIR;
    ++n;
  }
  closedir(d);
  if (!e) {
    strlcpy(err, "нет памяти", errLen);
    return false;
  }
  qsort(e, n, sizeof(Ent), entCmp);

  if (offset < 0) offset = 0;
  if (limit <= 0 || limit > 500) limit = 500;
  j.obj().str("dir", dir).num("total", n).num("offset", offset).arr("items");
  for (size_t i = offset; i < n && i < (size_t)offset + limit; ++i) {
    j.obj().str("n", e[i].name).bln("d", e[i].dir).end();
  }
  j.end().end();
  free(e);
  return true;
}

// ---------------------------------------------------------------- удаление

static bool rmTree(const std::string& p, int depth) {
  struct stat st;
  if (stat(p.c_str(), &st) != 0) return false;
  if (!S_ISDIR(st.st_mode)) {
    bool ok = unlink(p.c_str()) == 0;
    if (ok) ++s_jobDone;
    return ok;
  }
  if (depth > 4) return false;

  // Имена читаются пачками: удалять во время обхода readdir ненадёжно.
  const int batch = 64;
  Ent* e = static_cast<Ent*>(malloc(batch * sizeof(Ent)));
  if (!e) return false;
  bool ok = true;
  for (;;) {
    DIR* d = opendir(p.c_str());
    if (!d) {
      ok = false;
      break;
    }
    int n = 0;
    struct dirent* de;
    while (n < batch && (de = readdir(d)) != nullptr) {
      if (de->d_name[0] == '.' || strlen(de->d_name) >= sizeof(Ent::name)) continue;
      strlcpy(e[n].name, de->d_name, sizeof(Ent::name));
      e[n].dir = de->d_type == DT_DIR;
      ++n;
    }
    closedir(d);
    if (n == 0) break;
    int removed = 0;
    for (int i = 0; i < n; ++i) {
      if (rmTree(p + "/" + e[i].name, depth + 1)) ++removed;
    }
    if (removed == 0) {  // ничего не удаляется — не крутимся вечно
      ok = false;
      break;
    }
    vTaskDelay(1);
  }
  free(e);
  return (rmdir(p.c_str()) == 0) && ok;
}

static void jobTask(void*) {
  char fs[160];
  snprintf(fs, sizeof fs, "%s%s", SD_MOUNT, s_jobPath);
  // Без общего мьютекса: удаление большой папки идёт минутами, а FatFs сама
  // разделяет доступ между задачами. Снимки и таймлапс в это время пишутся.
  bool ok = rmTree(fs, 0);
  s_infoValid = false;
  Serial.printf("[sd] удаление %s: %s, файлов %u\n", s_jobPath, ok ? "готово" : "с ошибками",
                (unsigned)s_jobDone);
  s_jobBusy = false;
  vTaskDelete(nullptr);
}

int sdDelete(const char* path, char* err, size_t errLen) {
  char fs[160];
  if (!sdFsPath(path, fs, sizeof fs) || strcmp(path, "/") == 0) {
    strlcpy(err, "неверный путь", errLen);
    return -1;
  }
  if (!sdReady(false)) {
    strlcpy(err, "нет карты", errLen);
    return -1;
  }
  struct stat st;
  if (stat(fs, &st) != 0) {
    strlcpy(err, "не найдено", errLen);
    return -1;
  }
  if (!S_ISDIR(st.st_mode)) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool ok = unlink(fs) == 0;
    s_infoValid = false;
    xSemaphoreGive(s_mutex);
    if (!ok) strlcpy(err, "не удалось удалить", errLen);
    return ok ? 0 : -1;
  }
  if (s_jobBusy) {
    strlcpy(err, "уже идёт удаление", errLen);
    return -1;
  }
  strlcpy(s_jobPath, path, sizeof s_jobPath);
  s_jobDone = 0;
  s_jobBusy = true;
  if (xTaskCreatePinnedToCore(jobTask, "sd_rm", 6144, nullptr, 2, nullptr, 1) != pdPASS) {
    s_jobBusy = false;
    strlcpy(err, "нет памяти", errLen);
    return -1;
  }
  return 1;
}
