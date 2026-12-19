#include "board/battery.h"
#include <Arduino.h>
#include "board_config.h"

namespace battery {

static float s_voltage;
static float s_quiet;          // last voltage while the board was quiet (drives the percentage)
static volatile bool s_loaded;

static float read_voltage() {
  uint32_t sum = 0;
  for (int i = 0; i < 64; i++) sum += analogReadMilliVolts(BAT_ADC_PIN);
  return sum / 64.0f / 1000.0f * BAT_ADC_RATIO + BAT_CAL_OFFSET_V;
}

void begin() {
  analogReadResolution(12);
  analogReadMilliVolts(BAT_ADC_PIN);  // core 3.x: the pin must be set up as ADC before its attenuation is set
  analogSetPinAttenuation(BAT_ADC_PIN, ADC_11db);  // pin sees up to ~2.1 V (4.2 V / 2)
  s_voltage = s_quiet = read_voltage();
}

void set_loaded(bool loaded) { s_loaded = loaded; }

void loop() {
  static uint32_t last;
  if (millis() - last < 1000) return;
  last = millis();
  s_voltage += (read_voltage() - s_voltage) * 0.3f;
  // Under load (Wi-Fi, bright screen) the cell sags and would read low: keep the last quiet value,
  // but follow it down if the loaded voltage drops below it by a lot (a really empty cell)
  if (!s_loaded) s_quiet += (s_voltage - s_quiet) * 0.2f;
  else if (s_voltage < s_quiet - 0.25f) s_quiet = s_voltage + 0.25f;
}

float quiet_voltage() { return s_quiet; }

float voltage() { return s_voltage; }

int percent() {
  // Typical resting LiPo curve (V -> %)
  static const float v[] = {3.30f, 3.50f, 3.60f, 3.70f, 3.75f, 3.80f, 3.85f, 3.90f, 4.00f, 4.10f, 4.20f};
  static const int p[] = {0, 5, 10, 20, 30, 40, 50, 60, 75, 90, 100};
  const float x = s_quiet;
  if (x <= v[0]) return 0;
  for (size_t i = 1; i < sizeof(v) / sizeof(v[0]); i++)
    if (x <= v[i]) return p[i - 1] + (int)((x - v[i - 1]) / (v[i] - v[i - 1]) * (p[i] - p[i - 1]));
  return 100;
}

}  // namespace battery
