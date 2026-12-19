#pragma once
#include <Arduino.h>

// Battery management (PLAN.md M7). Runs on the UI thread (power::loop from ui::loop); the Wi-Fi and
// CPU-clock decisions run on the jobs task between jobs, so they never race a job starting.
//
//   screen     prefs brightness; dim to 20% after 30 s idle; off after 2 min (first touch only wakes)
//   CPU        240 MHz for jobs and while touched, 80 MHz after 30 s idle
//   Wi-Fi      radio off 60 s after the last job (left on while a UI flow holds the receiver)
//   sleep      light sleep after 5 min idle on battery (touch or BOOT wakes); power off after 30 min
//   battery    power off below 3.30 V; background downloads only on USB or above 60%
//
// "Idle" means no touch and no serial input. Nothing sleeps while a job runs or on external power.

namespace power {

void begin();  // first thing in setup(): releases pin holds left by deep sleep, amp off
void loop();
void activity();  // user did something (serial input, synthetic tap)
uint32_t idle_ms();
void cpu(uint32_t mhz);     // CPU clock (240 for work, 80 idle); safe from any task
void preview_brightness(uint8_t pct);  // while the settings slider moves (saved with settings::set_prefs)
bool external();            // on USB (or a charger keeps the cell at full)
bool downloads_allowed();   // background library downloads: USB power or >= 60% battery
void power_off(const char *why);  // deep sleep; BOOT button wakes (a fresh boot)
const char *wake_reason();  // why this boot happened
void print_status();        // console "power" (runs on the UI thread: reading it changes nothing)

}  // namespace power
