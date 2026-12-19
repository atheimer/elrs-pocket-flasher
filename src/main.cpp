// ELRS Pocket Flasher (see PLAN.md). M5: touch UI (src/ui/) over the same commands the serial
// console uses (115200, one command per line; type "help"). Commands run on a background task so the
// UI never blocks; app/session carries their state to the screens.

#include <Arduino.h>
#include <Wire.h>
#include <lvgl.h>
#include <string>
#include "board_config.h"
#include "version.h"
#include "board/lvgl_port.h"
#include "board/backlight.h"
#include "board/rgb_led.h"
#include "board/sd_card.h"
#include "board/battery.h"
#include "app/log.h"
#include "app/jobs.h"
#include "app/power.h"
#include "app/commands.h"
#include "net/wifi_manager.h"
#include "core/settings.h"
#include "core/zip_reader.h"
#include "app/session.h"
#include "ui/ui.h"

static void handle_serial() {
  static char line[96];
  static size_t len;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r' || c == '\n') {
      if (len) {
        line[len] = 0;
        len = 0;
        int tx, ty;
        // Console use keeps the flasher awake, except for status reads (they must not reset the idle timers)
        if (strcmp(line, "power") && strcmp(line, "shot")) power::activity();
        if (!strcmp(line, "power")) {
          power::print_status();
        } else if (!strcmp(line, "shot")) {
          ui::screenshot();
        } else if (sscanf(line, "tap %d %d", &tx, &ty) == 2) {
          lvgl_inject_tap(tx, ty);
        } else if (!strcmp(line, "stop")) {
          jobs::request_cancel();
          applog::printf("Stop requested");
        } else if (!jobs::submit(line)) {
          applog::printf("Busy: command ignored (type 'stop' to cancel the running one)");
        }
      }
    } else if (len < sizeof(line) - 1) {
      line[len++] = c;
    }
  }
}

// ---------------------------------------------------------------------------------------------
void setup() {
  power::begin();  // before anything drives the backlight or amp pins
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 1500) delay(10);
  applog::begin();
  rgb_led_set(0, 0, RGB_LED_LEVEL);
  applog::printf("ELRS Pocket Flasher " FLASHER_VERSION " (type 'help')");

  Wire.begin(I2C_PIN_SDA, I2C_PIN_SCL, I2C_BUS_HZ);
  settings::begin();
  if (!zip_crc32_selftest()) applog::printf("ERROR: CRC-32 self-test failed (zip checks unreliable)");
  battery::begin();
  sd_card::begin();

  lv_init();
  lv_tick_set_cb([]() -> uint32_t { return millis(); });
  bool display_ok = lvgl_display_init();
  bool touch_ok = lvgl_touch_init();
  session::begin();
  ui::begin();
  if (!display_ok || !touch_ok)
    applog::printf("ERROR display %s, touch %s", display_ok ? "ok" : "FAILED", touch_ok ? "ok" : "FAILED");

  wifi_mgr::begin();
  jobs::begin();
  jobs::set_background("lib auto");  // quiet library check once idle (PLAN.md §2.1)
  applog::printf("Ready. %u saved Wi-Fi networks, %u binding phrases. Read a receiver, or sync the firmware library.",
                 (unsigned)settings::wifi_list().size(), (unsigned)settings::phrase_list().size());
}

void loop() {
  lv_timer_handler();
  ui::loop();
  battery::loop();
  power::loop();
  handle_serial();
  delay(5);
}
