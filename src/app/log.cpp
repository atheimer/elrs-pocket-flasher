#include "app/log.h"
#include <stdarg.h>
#include <deque>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include "board/sd_card.h"

namespace applog {

static SemaphoreHandle_t s_mx;
static std::deque<std::string> s_lines;
static uint32_t s_version;
static const size_t MAX_LINES = 60;

// ---- copy to /sdcard/elrs/log.txt (PLAN.md M6) --------------------------------------------------
static const char *LOG_PATH = "/sdcard/elrs/log.txt", *LOG_OLD = "/sdcard/elrs/log.1.txt";
static const long LOG_MAX = 1024 * 1024;
static std::string s_pending;  // lines not yet on the card (guarded by s_mx)

static void stamp(std::string &out) {
  char b[32];
  time_t now = time(nullptr);
  if (now > 1700000000) {  // clock set over NTP
    struct tm tm;
    gmtime_r(&now, &tm);
    strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S ", &tm);
  } else {
    snprintf(b, sizeof(b), "+%.1fs ", millis() / 1000.0f);
  }
  out += b;
}

static void queue_for_sd(const char *text) {  // caller holds s_mx
  if (s_pending.size() > 64 * 1024) return;  // card missing for a long time: drop
  stamp(s_pending);
  s_pending += text;
  s_pending += '\n';
}

static SemaphoreHandle_t s_sd_mx;  // one writer at a time (the task, or flush_sd before power-off)

void flush_sd() {
  static bool first = true;
  if (!sd_card::mounted() || !s_sd_mx) return;
  xSemaphoreTake(s_sd_mx, portMAX_DELAY);
  std::string chunk;
  xSemaphoreTake(s_mx, portMAX_DELAY);
  chunk.swap(s_pending);
  xSemaphoreGive(s_mx);
  if (!chunk.empty()) {
    mkdir("/sdcard/elrs", 0775);
    struct stat st;
    if (stat(LOG_PATH, &st) == 0 && st.st_size > LOG_MAX) {
      remove(LOG_OLD);
      rename(LOG_PATH, LOG_OLD);
    }
    if (FILE *f = fopen(LOG_PATH, "ab")) {
      if (first) fputs("---- boot ----\n", f), first = false;
      fwrite(chunk.data(), 1, chunk.size(), f);
      fclose(f);
    }
  }
  xSemaphoreGive(s_sd_mx);
}

static void sd_task(void *) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(3000));
    flush_sd();
  }
}

void begin() {
  s_mx = xSemaphoreCreateMutex();
  s_sd_mx = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(sd_task, "logsd", 4096, nullptr, 1, nullptr, 0);
}

static void add_lines(const char *text) {  // caller holds s_mx
  const char *p = text;
  while (*p) {
    const char *e = strchr(p, '\n');
    size_t n = e ? (size_t)(e - p) : strlen(p);
    s_lines.emplace_back(p, n);
    p += n + (e ? 1 : 0);
  }
  while (s_lines.size() > MAX_LINES) s_lines.pop_front();
  s_version++;
}

void printf(const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  xSemaphoreTake(s_mx, portMAX_DELAY);
  Serial.println(buf);
  add_lines(buf);
  queue_for_sd(buf);
  xSemaphoreGive(s_mx);
}

void long_text(const char *label, const String &text, size_t max_ui) {
  xSemaphoreTake(s_mx, portMAX_DELAY);
  Serial.printf("%s %s\n", label, text.c_str());
  queue_for_sd((std::string(label) + " " + text.c_str()).c_str());
  std::string ui = std::string(label) + " " + std::string(text.c_str(), std::min((size_t)text.length(), max_ui));
  if (text.length() > max_ui) ui += "...";
  add_lines(ui.c_str());
  xSemaphoreGive(s_mx);
}

bool snapshot(uint32_t &version, std::string &out) {
  xSemaphoreTake(s_mx, portMAX_DELAY);
  bool changed = version != s_version;
  if (changed) {
    version = s_version;
    out.clear();
    for (const auto &l : s_lines) {
      out += l;
      out += '\n';
    }
    if (!out.empty()) out.pop_back();
  }
  xSemaphoreGive(s_mx);
  return changed;
}

}  // namespace applog
