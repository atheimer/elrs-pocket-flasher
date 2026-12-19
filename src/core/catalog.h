#pragma once
#include <Arduino.h>
#include <vector>
#include "core/elrs_device.h"

class ZipReader;

// Slim per-version catalog of RX products, built from firmware/hardware/targets.json in the release
// zip (PLAN.md §2.6), so menus load without opening the zip.

namespace catalog {

struct Product {
  String id;  // "radiomaster.rx_2400.er6"
  String product_name, lua_name, layout_file, platform, firmware, min_version, prior_target_name;
  String overlay;  // JSON object text, or ""
  String logo_file;
  bool wifi = false;  // "wifi" in upload_methods
};

bool build(ZipReader &zip, const String &version, const String &out_path, int &count, String &err);
bool load(const String &path, std::vector<Product> &out, String &err);

// PLAN.md §2.3: 1 = product name + firmware, 2 = prior_target_name, 3 = firmware only,
// 4 = hardware undefined: everything for the firmware family. 0 = nothing matched.
std::vector<Product> match(const std::vector<Product> &all, const elrs::DeviceInfo &info, int &level);

}  // namespace catalog
