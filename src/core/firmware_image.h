#pragma once
#include <Arduino.h>
#include <stdio.h>

// ESP firmware image layout as ELRS uses it (port of findFirmwareEnd() in
// ExpressLRS src/python/UnifiedConfiguration.py, see PLAN.md §1.4).
//
// After the app image ends (16-byte aligned, plus the 32-byte SHA-256 digest on ESP32 targets),
// ELRS appends: product name (128 B), lua name (16 B), options JSON (512 B), hardware JSON (2048 B),
// all NUL-padded, then optional logo bytes and an optional prior-target marker.

namespace fwimage {

static constexpr size_t PRODUCT_LEN = 128;
static constexpr size_t LUA_LEN = 16;
static constexpr size_t OPTIONS_LEN = 512;
static constexpr size_t HARDWARE_LEN = 2048;

struct Layout {
  bool is8285 = false;  // two-segment header at 0: ESP8266/8285 image with eboot, app at 0x1000
  uint8_t segments = 0;
  size_t end = 0;       // offset where the ELRS trailer starts
};

// Walk the image header in f. Returns false (with err) if it isn't an ESP image.
bool find_end(FILE *f, Layout &layout, String &err);
bool find_end(const uint8_t *data, size_t len, Layout &layout, String &err);

struct Info {
  size_t file_size = 0;
  Layout layout;
  String product, lua, options, hardware;  // trailer fields ("" if empty/0xFF)
  // ESP32 images: SHA-256 over [0, end-32) and whether it equals the digest stored at [end-32, end),
  // i.e. the image is intact. ESP8266/8285 images have no digest: sha256 is over [0, end), digest_checked false.
  uint8_t sha256[32] = {};
  bool digest_checked = false, digest_ok = false;
  String sha256_hex() const;
};

bool inspect(const char *path, Info &info, String &err);

}  // namespace fwimage
