#pragma once
#include <Arduino.h>
#include <vector>

// ELRS release list from https://artifactory.expresslrs.org/ExpressLRS/index.json (tags -> commit hash).
// Cached on the SD card so the version list works offline.

namespace releases {

static constexpr const char *BASE_URL = "https://artifactory.expresslrs.org/ExpressLRS/";
static constexpr const char *CACHE_PATH = "/sdcard/elrs/library/index.json";

struct Release {
  String version;  // "4.1.0", "4.2.0-RC1"
  String hash;
  bool rc = false;
  String zip_url() const { return String(BASE_URL) + hash + "/firmware.zip"; }
};

bool fetch(std::vector<Release> &out, String &err);        // online; refreshes the cache
bool load_cached(std::vector<Release> &out, String &err);  // offline
// Version order: 3.5.3 < 3.6.0 < 4.0.0-RC1 < 4.0.0-RC4 < 4.0.0. Returns <0, 0, >0.
int compare(const String &a, const String &b);
const Release *find(const std::vector<Release> &list, const String &version);

}  // namespace releases
