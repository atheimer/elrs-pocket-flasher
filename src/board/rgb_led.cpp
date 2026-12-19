// Adapted from AndyGJorgensen/hosyond-esp32-s3-3.5-touchscreen-starter (MIT), src/drivers/rgb_led.cpp. See THIRD_PARTY.md.
#include "board/rgb_led.h"
#include <Arduino.h>
#include "board_config.h"

void rgb_led_set(uint8_t r, uint8_t g, uint8_t b) { rgbLedWrite(RGB_LED_PIN, r, g, b); }

void rgb_led_off() { rgb_led_set(0, 0, 0); }
