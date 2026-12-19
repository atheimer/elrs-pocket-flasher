// Adapted from AndyGJorgensen/hosyond-esp32-s3-3.5-touchscreen-starter (MIT), src/drivers/backlight.cpp. See THIRD_PARTY.md.
#include "board/backlight.h"
#include <Arduino.h>
#include "board_config.h"

static uint8_t s_pct;

void backlight_begin() {
  ledcAttachChannel(LCD_PIN_BL, BACKLIGHT_PWM_FREQ, 8, BACKLIGHT_PWM_CHANNEL);  // Arduino core 3.x API
  backlight_set(BACKLIGHT_DEFAULT_PCT);
}

void backlight_set(uint8_t pct) {
  s_pct = min<uint8_t>(pct, 100);
  ledcWrite(LCD_PIN_BL, s_pct * 255 / 100);
}

uint8_t backlight_get() { return s_pct; }
