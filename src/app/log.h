#pragma once
#include <stdint.h>
#include <string>
#include <Arduino.h>

// Thread-safe log: every line goes to Serial, into a short history the UI shows, and (with a
// timestamp) to /sdcard/elrs/log.txt, rotated to log.1.txt at 1 MB.
// Call from any task. Keep lines ASCII (the UI font has no symbols).

namespace applog {

void begin();
void printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// Long text (JSON documents): printed whole to Serial, shortened to max_ui chars for the screen.
void long_text(const char *label, const String &text, size_t max_ui = 160);
// If the history changed since `version`, copy it into `out`, update `version` and return true.
bool snapshot(uint32_t &version, std::string &out);
// Write pending lines to the SD card now (before power-off; normally a task does it every 3 s).
void flush_sd();

}  // namespace applog
