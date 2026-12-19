#pragma once
#include <Arduino.h>
#include <functional>
#include "core/release_index.h"

// Local copy of ELRS releases on the SD card (PLAN.md §2.6):
//   /sdcard/elrs/library/<version>/firmware.zip    exactly as published (.part while downloading)
//   /sdcard/elrs/library/<version>/catalog.json    slim RX catalog
//   /sdcard/elrs/library/<version>/meta.json       hash, size, product count, complete flag, time

namespace library {

static constexpr const char *ROOT = "/sdcard/elrs/library";

String dir(const String &version);
String zip_path(const String &version);
String catalog_path(const String &version);

enum class State { None, Partial, Complete };
struct Status {
  State state = State::None;
  size_t bytes = 0;  // downloaded so far (zip or .part)
  int products = 0;
};
Status status(const String &version);

// Download (resuming any .part), verify the zip, build the catalog and write meta.json.
bool download(const releases::Release &rel, String &err,
              std::function<void(size_t done, size_t total)> progress = nullptr);
// Verify an already downloaded zip and (re)build its catalog and meta.json.
bool index(const releases::Release &rel, String &err);

// Which releases the library keeps (rels newest first, as releases:: gives them):
//   every stable release of the newest major version, the release candidates newer than the newest
//   stable (all of the newest major's with all_rcs), and only the last stable of the major before.
// Older versions are still offered by the version list and downloaded when picked.
bool wanted(const std::vector<releases::Release> &rels, const releases::Release &r, bool all_rcs);
// Delete a stored version (zip, .part, catalog, meta).
bool erase(const String &version, String &err);

}  // namespace library
