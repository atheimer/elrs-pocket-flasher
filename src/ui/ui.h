#pragma once

// Touch UI (PLAN.md §3.1), 320x480 portrait. Screens read app/session state and start work by
// submitting commands to the jobs task; LVGL is only touched from the Arduino loop.

namespace ui {

void begin();  // after the display and touch are up
void loop();   // from the Arduino loop, after lv_timer_handler()

// Debug: stream the current screen (and any open dialog) over Serial as base64 RGB565 between
// "SHOT <w> <h>" and "SHOT END" lines. Call from the Arduino loop only.
void screenshot();

}  // namespace ui
