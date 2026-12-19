#include "core/catalog.h"
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include "core/psram_json.h"
#include "core/zip_reader.h"

namespace catalog {

bool build(ZipReader &zip, const String &version, const String &out_path, int &count, String &err) {
  uint8_t *data;
  size_t len;
  if (!zip.extract("firmware/hardware/targets.json", data, len, err)) return false;
  JsonDocument targets(SpiRamAllocator::instance());
  DeserializationError e = deserializeJson(targets, (const char *)data, len);
  heap_caps_free(data);
  if (e) return err = String("targets.json: ") + e.c_str(), false;

  JsonDocument out(SpiRamAllocator::instance());
  out["version"] = version;
  JsonArray products = out["products"].to<JsonArray>();
  count = 0;
  for (JsonPairConst vendor : targets.as<JsonObjectConst>()) {
    if (!vendor.value().is<JsonObjectConst>()) continue;
    for (JsonPairConst type : vendor.value().as<JsonObjectConst>()) {
      if (strncmp(type.key().c_str(), "rx_", 3) != 0 || !type.value().is<JsonObjectConst>()) continue;
      for (JsonPairConst model : type.value().as<JsonObjectConst>()) {
        JsonObjectConst m = model.value();
        if (m.isNull()) continue;
        JsonObject p = products.add<JsonObject>();
        p["id"] = String(vendor.key().c_str()) + "." + type.key().c_str() + "." + model.key().c_str();
        p["product_name"] = m["product_name"];
        p["lua_name"] = m["lua_name"];
        p["layout_file"] = m["layout_file"];
        p["platform"] = m["platform"];
        p["firmware"] = m["firmware"];
        p["min_version"] = m["min_version"];
        if (!m["prior_target_name"].isNull()) p["prior_target_name"] = m["prior_target_name"];
        if (!m["overlay"].isNull()) p["overlay"] = m["overlay"];
        if (!m["logo_file"].isNull()) p["logo_file"] = m["logo_file"];
        bool wifi = false;
        for (JsonVariantConst u : m["upload_methods"].as<JsonArrayConst>()) wifi |= u == "wifi";
        p["wifi"] = wifi;
        count++;
      }
    }
  }
  String s;
  serializeJson(out, s);
  FILE *f = fopen(out_path.c_str(), "wb");
  if (!f) return err = "cannot write " + out_path, false;
  bool ok = fwrite(s.c_str(), 1, s.length(), f) == s.length();
  fclose(f);
  return ok || (err = "SD write failed", false);
}

bool load(const String &path, std::vector<Product> &out, String &err) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return err = "no catalog at " + path, false;
  fseek(f, 0, SEEK_END);
  size_t n = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *buf = (char *)heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM);
  if (!buf) {
    fclose(f);
    return err = "out of memory", false;
  }
  size_t got = fread(buf, 1, n, f);
  fclose(f);
  JsonDocument doc(SpiRamAllocator::instance());
  DeserializationError e = deserializeJson(doc, buf, got);
  heap_caps_free(buf);
  if (e) return err = String("catalog: ") + e.c_str(), false;
  out.clear();
  for (JsonObjectConst p : doc["products"].as<JsonArrayConst>()) {
    Product q;
    q.id = p["id"] | "";
    q.product_name = p["product_name"] | "";
    q.lua_name = p["lua_name"] | "";
    q.layout_file = p["layout_file"] | "";
    q.platform = p["platform"] | "";
    q.firmware = p["firmware"] | "";
    q.min_version = p["min_version"] | "";
    q.prior_target_name = p["prior_target_name"] | "";
    q.logo_file = p["logo_file"] | "";
    if (!p["overlay"].isNull()) serializeJson(p["overlay"], q.overlay);
    q.wifi = p["wifi"] | false;
    out.push_back(q);
  }
  return true;
}

std::vector<Product> match(const std::vector<Product> &all, const elrs::DeviceInfo &info, int &level) {
  std::vector<Product> r;
  const String &t = info.target;  // "UNIFIED_ESP32_2400_RX" or a legacy name
  for (const auto &p : all)  // 1: product name and firmware
    if (p.product_name == info.product_name && p.firmware.equalsIgnoreCase(t)) r.push_back(p);
  if (!r.empty()) return level = 1, r;
  for (const auto &p : all)  // 2: legacy (pre-unified) target name
    if (p.prior_target_name.length() && p.prior_target_name.equalsIgnoreCase(t)) r.push_back(p);
  if (!r.empty()) return level = 2, r;
  if (!info.hardware_undefined && info.product_name != "Unified") {
    for (const auto &p : all)  // 3: same firmware family, product unknown
      if (p.firmware.equalsIgnoreCase(t)) r.push_back(p);
    if (!r.empty()) return level = 3, r;
  }
  for (const auto &p : all)  // 4: bare/undefined hardware: whole family
    if (p.firmware.equalsIgnoreCase(t)) r.push_back(p);
  level = r.empty() ? 0 : 4;
  return r;
}

}  // namespace catalog
