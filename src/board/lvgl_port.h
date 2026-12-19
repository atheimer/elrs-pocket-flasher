// Adapted from AndyGJorgensen/hosyond-esp32-s3-3.5-touchscreen-starter (MIT), src/drivers/lvgl_port.h. See THIRD_PARTY.md.
#pragma once

// LVGL port for the ES3C35P board: ST77922 display + touch.

// Registers the ST77922 panel as the LVGL display (rotation, 4-px alignment, flush).
// Call after lv_init(). Returns false if the panel or buffers could not be set up.
bool lvgl_display_init();

// Registers the ST77922 touch controller as an LVGL pointer. Call after lvgl_display_init().
bool lvgl_touch_init();

// Debug: press at (x, y) for a few input reads, then release (serial console "tap x y").
void lvgl_inject_tap(int x, int y);

// Called on every touch read with whether the panel is touched; returning true hides the touch from
// LVGL (power management uses it so the touch that wakes the screen does not press a button).
void lvgl_set_touch_filter(bool (*filter)(bool pressed));
