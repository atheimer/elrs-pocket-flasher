#include "app/power.h"
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include "board_config.h"
#include "board/backlight.h"
#include "board/battery.h"
#include "board/lcd_st77922.h"
#include "board/lvgl_port.h"
#include "board/rgb_led.h"
#include "board/touch_st77922.h"
#include "app/jobs.h"
#include "app/log.h"
#include "core/settings.h"
#include "net/wifi_manager.h"

namespace power {

static const uint32_t DIM_MS = 30 * 1000;
static const uint32_t SCREEN_OFF_MS = 2 * 60 * 1000;
static const uint32_t SLOW_CPU_MS = 30 * 1000;
static const uint32_t RADIO_IDLE_MS = 60 * 1000;      // after the last job
static const uint32_t LIGHT_SLEEP_MS = 5 * 60 * 1000;
static const uint32_t POWER_OFF_MS = 30 * 60 * 1000;
static const uint8_t DIM_PCT = 20;
static const float EMPTY_V = 3.30f;
static const uint32_t EMPTY_MS = 15 * 1000;           // below EMPTY_V this long: power off
static const float FULL_ON_CHARGER_V = 4.15f;
static const int DOWNLOAD_MIN_PCT = 60;
static const uint32_t SLEEP_POLL_MS = 300;            // light sleep: how often touch is checked

static volatile uint32_t s_last_activity;
static bool s_screen_off;
static bool s_swallow;  // the touch that woke the screen does nothing else, until released
static bool s_was_external;
static const char *s_wake = "power on";

void activity() { s_last_activity = millis(); }

// Changed from the UI thread (touch) and the jobs task (job start, idle): one at a time
void cpu(uint32_t mhz) {
  static SemaphoreHandle_t mx = xSemaphoreCreateMutex();
  xSemaphoreTake(mx, portMAX_DELAY);
  if (getCpuFrequencyMhz() != mhz) setCpuFrequencyMhz(mhz);
  xSemaphoreGive(mx);
}
uint32_t idle_ms() { return millis() - s_last_activity; }

// USB presence comes from the USB-JTAG start-of-frame check, which can miss for a moment: it must be
// absent for a few seconds before we count as on battery (updated in loop)
static volatile bool s_ext = true;
static const uint32_t EXT_DEBOUNCE_MS = 5000;

bool external() { return s_ext; }

static void update_external() {
  static uint32_t last_seen;
  if (HWCDC::isPlugged() || battery::voltage() >= FULL_ON_CHARGER_V) {
    last_seen = millis();
    s_ext = true;
  } else if (millis() - last_seen >= EXT_DEBOUNCE_MS) {
    s_ext = false;
  }
}

void print_status() {
  applog::printf("Power: %s, battery %.2f V (~%d%%), idle %lu s, screen %u%%, CPU %lu MHz, Wi-Fi %s, woke by %s",
                 external() ? "USB" : "battery", battery::voltage(), battery::percent(),
                 (unsigned long)(idle_ms() / 1000), (unsigned)backlight_get(), (unsigned long)getCpuFrequencyMhz(),
                 wifi_mgr::radio_is_on() ? "on" : "off", s_wake);
}

bool downloads_allowed() { return external() || battery::percent() >= DOWNLOAD_MIN_PCT; }

const char *wake_reason() { return s_wake; }

static uint8_t s_bright = 70;

static uint8_t brightness() {
  static uint32_t version = UINT32_MAX;
  uint8_t &pct = s_bright;
  // Prefs live in NVS: re-read only when the settings screen saved them (cheap check every call)
  if (version != settings::prefs_version()) {
    version = settings::prefs_version();
    pct = constrain(settings::prefs().brightness, 10, 100);
  }
  return pct;
}

void preview_brightness(uint8_t pct) {
  brightness();  // settle the cached value first, so a pending prefs re-read does not undo this
  s_bright = constrain(pct, 10, 100);
  backlight_set(s_bright);
  s_last_activity = millis();
}

static void screen_on() {
  if (!s_screen_off) return;
  s_screen_off = false;
  backlight_set(brightness());
  cpu(240);
}

static void screen_off() {
  if (s_screen_off) return;
  s_screen_off = true;
  backlight_set(0);  // the panel keeps scanning: its touch controller is part of it (TDDI)
}

// Runs inside LVGL's touch read, on the UI thread
static bool touch_filter(bool pressed) {
  if (pressed) {
    s_last_activity = millis();
    cpu(240);  // snappy while in use
  }
  if (s_swallow) {
    if (!pressed) s_swallow = false;
    return true;
  }
  if (pressed && s_screen_off) {
    screen_on();
    s_swallow = true;
    return true;
  }
  return false;
}

// Jobs task, between jobs: nothing can start a job while this runs
static void on_jobs_idle() {
  const bool bg_next = jobs::background_armed() && !jobs::held();
  // A UI flow (read -> versions -> flash) holds the receiver connection; give it up once the user
  // has walked away
  const bool flow = jobs::held() && idle_ms() < SCREEN_OFF_MS;
  if (wifi_mgr::radio_is_on() && !bg_next && !flow && jobs::idle_ms() >= RADIO_IDLE_MS)
    wifi_mgr::radio_off();
  if (getCpuFrequencyMhz() > 80 && idle_ms() >= SLOW_CPU_MS && !bg_next) cpu(80);
}

void begin() {
  // Deep sleep left these pins held (backlight low, amp off): release them for normal use
  gpio_hold_dis((gpio_num_t)LCD_PIN_BL);
  gpio_hold_dis((gpio_num_t)AUDIO_EN_PIN);
  gpio_deep_sleep_hold_dis();
  rtc_gpio_deinit(GPIO_NUM_0);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  // No sound yet: keep the speaker amp off (enable is active LOW)
  pinMode(AUDIO_EN_PIN, OUTPUT);
  digitalWrite(AUDIO_EN_PIN, HIGH);

  switch (esp_sleep_get_wakeup_cause()) {
    case ESP_SLEEP_WAKEUP_EXT0: s_wake = "BOOT button (after power off)"; break;
    case ESP_SLEEP_WAKEUP_UNDEFINED: s_wake = "power on / reset"; break;
    default: s_wake = "other"; break;
  }
  s_last_activity = millis();
}

// After ui/lvgl are up (needs the touch indev and the jobs task)
static void late_begin() {
  lvgl_set_touch_filter(touch_filter);
  jobs::set_idle_hook(on_jobs_idle);
  backlight_set(brightness());
  s_ext = HWCDC::isPlugged() || battery::voltage() >= FULL_ON_CHARGER_V;  // no debounce at boot
  update_external();
  s_was_external = external();
  applog::printf("Power: woke by %s, %s, battery %.2f V", s_wake, s_was_external ? "USB power" : "on battery",
                 battery::voltage());
}

void power_off(const char *why) {
  applog::printf("Power off: %s (press BOOT to start again)", why);
  wifi_mgr::radio_off();
  rgb_led_off();
  backlight_set(0);
  lcd_sleep(true);  // the panel stays powered in deep sleep; next boot re-initialises it
  applog::flush_sd();
  Serial.flush();
  delay(50);

  // Hold the backlight off and the amp disabled through deep sleep
  ledcDetach(LCD_PIN_BL);
  pinMode(LCD_PIN_BL, OUTPUT);
  digitalWrite(LCD_PIN_BL, LOW);
  gpio_hold_en((gpio_num_t)LCD_PIN_BL);
  digitalWrite(AUDIO_EN_PIN, HIGH);
  gpio_hold_en((gpio_num_t)AUDIO_EN_PIN);
  gpio_deep_sleep_hold_en();

  // Wait for BOOT to be released (when it was the way in), then arm it as the wake source
  while (digitalRead(BOOT_BTN_PIN) == LOW) delay(10);
  delay(50);
  esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);
  rtc_gpio_pullup_en(GPIO_NUM_0);
  rtc_gpio_pulldown_dis(GPIO_NUM_0);
  esp_deep_sleep_start();
}

// Light sleep until touch, BOOT, USB, a low battery or the power-off time. Only called with no job
// running; the jobs task is held so the background job does not start in the wake-up slices.
static void light_sleep() {
  applog::printf("Sleeping (touch or BOOT wakes; power off after %u min idle)", (unsigned)(POWER_OFF_MS / 60000));
  const bool was_held = jobs::held();
  jobs::hold(true);
  wifi_mgr::radio_off();
  screen_off();
  rgb_led_off();
  applog::flush_sd();
  cpu(80);

  gpio_wakeup_enable(GPIO_NUM_0, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_sleep_enable_timer_wakeup(SLEEP_POLL_MS * 1000ULL);
  const char *why = nullptr;
  uint32_t low_since = 0;
  for (;;) {
    esp_light_sleep_start();
    int16_t x, y;
    if (touch_read(&x, &y)) why = "touch";
    else if (digitalRead(BOOT_BTN_PIN) == LOW) why = "BOOT";
    else if (HWCDC::isPlugged()) why = "USB";
    if (why) break;
    battery::loop();  // samples at most once a second (millis keeps counting through light sleep)
    if (battery::voltage() < EMPTY_V) {
      if (!low_since) low_since = millis() | 1;
      if (millis() - low_since >= EMPTY_MS) break;
    } else {
      low_since = 0;
    }
    if (idle_ms() >= POWER_OFF_MS) break;
  }
  gpio_wakeup_disable(GPIO_NUM_0);
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);

  if (!why) power_off(idle_ms() >= POWER_OFF_MS ? "idle" : "battery empty");
  applog::printf("Awake (%s)", why);
  jobs::hold(was_held);
  s_last_activity = millis();
  screen_on();
  s_swallow = true;  // the waking touch (or the BOOT press) does nothing else
}

void loop() {
  static bool started;
  if (!started) {
    started = true;
    late_begin();
  }
  static uint32_t last;
  const uint32_t now = millis();
  if (now - last < 250) return;
  last = now;

  const bool fg = jobs::busy();
  const bool bg = jobs::background_running();
  battery::set_loaded(fg || bg || wifi_mgr::radio_is_on());

  // USB plugged in: a chance to finish the library download
  update_external();
  const bool ext = external();
  if (ext && !s_was_external) {
    applog::printf("Power: external power");
    if (!jobs::background_armed()) jobs::set_background("lib auto");
  } else if (!ext && s_was_external) {
    applog::printf("Power: on battery (%.2f V)", battery::voltage());
  }
  s_was_external = ext;

  // Screen: a flash in progress (a UI flow job) stays bright; other jobs stay at least dim
  const uint32_t idle = idle_ms();
  const bool flashing = fg && jobs::held();
  if (flashing || idle < DIM_MS) {
    screen_on();
    if (backlight_get() != brightness()) backlight_set(brightness());
  } else if (fg || idle < SCREEN_OFF_MS) {
    screen_on();
    const uint8_t dim = min(DIM_PCT, brightness());
    if (backlight_get() != dim) backlight_set(dim);
  } else {
    screen_off();
  }

  // Empty cell: power off before the LiPo is over-discharged (never in the middle of a job)
  static uint32_t low_since;
  if (!ext && battery::voltage() < EMPTY_V && !fg) {
    if (!low_since) low_since = now | 1;
    if (now - low_since >= EMPTY_MS) power_off("battery empty");
  } else {
    low_since = 0;
  }

  if (fg || bg || ext) return;  // no sleeping on USB (the console stays up) or mid-job
  if (idle >= POWER_OFF_MS) power_off("idle");
  if (idle >= LIGHT_SLEEP_MS) light_sleep();
}

}  // namespace power
