#include "app/jobs.h"
#include <Arduino.h>
#include "app/commands.h"
#include "app/power.h"
#include "net/wifi_manager.h"

namespace jobs {

static const size_t LINE_MAX_LEN = 96;
static QueueHandle_t s_queue;
static volatile bool s_running;     // foreground job running
static volatile bool s_bg_running;  // background job running
static volatile bool s_cancel;
static volatile bool s_hold;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_bg[LINE_MAX_LEN];  // armed background command, "" if none
static volatile uint32_t s_last_end;
static void (*s_idle_hook)();

// Full speed for every job (TLS, gzip, uploads); the power idle hook lowers it again.
static void run_job(const char *line) {
  power::cpu(240);
  wifi_mgr::set_power_save(false);
  commands::run(line);
  wifi_mgr::set_power_save(true);  // modem sleep while connected and idle
  s_last_end = millis();
}

static void task(void *) {
  char line[LINE_MAX_LEN];
  for (;;) {
    if (xQueueReceive(s_queue, line, pdMS_TO_TICKS(1000)) == pdTRUE) {
      s_running = true;
      s_cancel = false;
      run_job(line);
      s_running = false;
      continue;
    }
    // Idle for a second: power housekeeping, then the background job if armed and not held
    if (s_idle_hook) s_idle_hook();
    char bg[LINE_MAX_LEN];
    portENTER_CRITICAL(&s_mux);
    strlcpy(bg, s_bg, sizeof(bg));
    portEXIT_CRITICAL(&s_mux);
    if (!bg[0] || s_hold || uxQueueMessagesWaiting(s_queue)) continue;
    s_cancel = false;
    s_bg_running = true;
    run_job(bg);
    s_bg_running = false;
    // Finished on its own: done. Pre-empted or held: stays armed and runs again later.
    // Stopped by the user: request_cancel() already disarmed it.
    if (!s_cancel) clear_background();
  }
}

void begin() {
  s_queue = xQueueCreate(1, LINE_MAX_LEN);
  // Core 1 alongside the Arduino loop (UI); Wi-Fi runs on core 0. HTTP + JSON need a roomy stack.
  xTaskCreatePinnedToCore(task, "jobs", 20480, nullptr, 1, nullptr, 1);  // TLS handshakes run here
}

bool submit(const char *cmdline) {
  if (busy()) return false;
  char line[LINE_MAX_LEN];
  strlcpy(line, cmdline, sizeof(line));
  if (xQueueSend(s_queue, line, 0) != pdTRUE) return false;
  if (s_bg_running) s_cancel = true;  // pre-empt: the background job stays armed
  return true;
}

void request_cancel() {
  if (s_bg_running && !busy()) clear_background();  // the user stopped the background download
  if (s_running || s_bg_running) s_cancel = true;
}
bool cancel_requested() { return s_cancel; }

bool busy() { return s_running || uxQueueMessagesWaiting(s_queue) > 0; }

void set_background(const char *cmdline) {
  portENTER_CRITICAL(&s_mux);
  strlcpy(s_bg, cmdline, sizeof(s_bg));
  portEXIT_CRITICAL(&s_mux);
}

void clear_background() {
  portENTER_CRITICAL(&s_mux);
  s_bg[0] = 0;
  portEXIT_CRITICAL(&s_mux);
}

bool background_armed() { return s_bg[0] != 0; }
bool background_running() { return s_bg_running; }
bool in_background() { return s_bg_running && !s_running; }

bool held() { return s_hold; }

uint32_t idle_ms() { return (s_running || s_bg_running) ? 0 : millis() - s_last_end; }
void set_idle_hook(void (*hook)()) { s_idle_hook = hook; }

void hold(bool on) {
  s_hold = on;
  if (on && s_bg_running) s_cancel = true;  // pause it now
}

}  // namespace jobs
