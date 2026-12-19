#include "core/release_index.h"
#include <ArduinoJson.h>
#include <algorithm>
#include <stdio.h>
#include <sys/stat.h>
#include "core/psram_json.h"
#include "net/https.h"

namespace releases {

struct Ver {
  int major = 0, minor = 0, patch = 0;
  int pre = INT32_MAX;  // RC number; releases sort after every RC
};

static Ver parse(const String &s) {
  Ver v;
  sscanf(s.c_str(), "%d.%d.%d", &v.major, &v.minor, &v.patch);
  int dash = s.indexOf('-');
  if (dash >= 0) {
    v.pre = 0;
    const char *p = s.c_str() + dash + 1;
    while (*p && !isdigit((unsigned char)*p)) p++;
    if (*p) v.pre = atoi(p);
  }
  return v;
}

int compare(const String &a, const String &b) {
  Ver x = parse(a), y = parse(b);
  if (x.major != y.major) return x.major - y.major;
  if (x.minor != y.minor) return x.minor - y.minor;
  if (x.patch != y.patch) return x.patch - y.patch;
  return x.pre < y.pre ? -1 : x.pre > y.pre ? 1 : 0;
}

static bool parse_index(const String &json, std::vector<Release> &out, String &err) {
  JsonDocument doc(SpiRamAllocator::instance());
  if (auto e = deserializeJson(doc, json)) return err = String("index.json: ") + e.c_str(), false;
  out.clear();
  for (JsonPairConst kv : doc["tags"].as<JsonObjectConst>()) {
    Release r;
    r.version = kv.key().c_str();
    r.hash = kv.value().as<const char *>();
    r.rc = r.version.indexOf('-') >= 0;
    if (r.hash.length() == 40 && compare(r.version, "3.0.0") >= 0) out.push_back(r);  // 3.x unified and later
  }
  std::sort(out.begin(), out.end(), [](const Release &a, const Release &b) { return compare(a.version, b.version) > 0; });
  if (out.empty()) return err = "index.json has no usable tags", false;
  return true;
}

bool fetch(std::vector<Release> &out, String &err) {
  String json;
  if (!https::get_string(String(BASE_URL) + "index.json", json, err)) return false;
  if (!parse_index(json, out, err)) return false;
  mkdir("/sdcard/elrs/library", 0775);
  if (FILE *f = fopen(CACHE_PATH, "wb")) {
    fwrite(json.c_str(), 1, json.length(), f);
    fclose(f);
  }
  return true;
}

bool load_cached(std::vector<Release> &out, String &err) {
  FILE *f = fopen(CACHE_PATH, "rb");
  if (!f) return err = "no cached index (run 'lib index' online)", false;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  String json;
  json.reserve(n);
  char buf[512];
  size_t r;
  while ((r = fread(buf, 1, sizeof(buf), f)) > 0) json.concat(buf, r);
  fclose(f);
  return parse_index(json, out, err);
}

const Release *find(const std::vector<Release> &list, const String &version) {
  for (const auto &r : list)
    if (r.version == version) return &r;
  return nullptr;
}

}  // namespace releases
