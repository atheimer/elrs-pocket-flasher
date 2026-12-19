#include "core/elrs_device.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <sys/stat.h>
#include "core/psram_json.h"
#include "board_config.h"

namespace elrs {

static String url(const char *path) { return String("http://") + DEVICE_IP + path; }

static int http_get(const char *path, String &body, uint32_t timeout_ms = 8000) {
  WiFiClient client;
  HTTPClient http;
  http.setConnectTimeout(4000);
  http.setTimeout(timeout_ms);
  http.setReuse(false);
  if (!http.begin(client, url(path))) return -1;
  int code = http.GET();
  if (code > 0) body = http.getString();
  http.end();
  return code;
}

static String js(JsonVariantConst v) { return v.isNull() ? String() : v.as<String>(); }

// 3.x reports version "3.3.1 (e051b8)" with an empty git-commit; keep "3.3.1" and move the hash.
static void split_version(DeviceInfo &info) {
  info.version.trim();
  int sp = info.version.indexOf(' ');
  if (sp < 0) return;
  String rest = info.version.substring(sp + 1);
  info.version = info.version.substring(0, sp);
  rest.replace("(", "");
  rest.replace(")", "");
  rest.trim();
  if (info.git_commit.isEmpty()) info.git_commit = rest;
}

static String uid_text(const uint8_t *u);
String Options::uid_str() const { return has_uid ? uid_text(uid) : String("none"); }

String Options::masked() const {
  JsonDocument doc(SpiRamAllocator::instance());
  if (deserializeJson(doc, raw)) return "(unparseable)";
  if (doc["wifi-password"].is<const char *>() && strlen(doc["wifi-password"]) > 0) doc["wifi-password"] = "***";
  String out;
  serializeJson(doc, out);
  return out;
}

bool identify(DeviceInfo &info, String &err) {
  info = DeviceInfo();
  String body;
  JsonDocument doc(SpiRamAllocator::instance());

  // 3.x: GET /target
  int code = http_get("/target", body);
  if (code == 200 && !deserializeJson(doc, body) && doc["version"].is<const char *>()) {
    info.api = 3;
    info.target = js(doc["target"]);
    info.version = js(doc["version"]);
    info.product_name = js(doc["product_name"]);
    info.lua_name = js(doc["lua_name"]);
    info.git_commit = js(doc["git-commit"]);
    info.module_type = js(doc["module-type"]);
    info.radio_type = js(doc["radio-type"]);
    info.reg_domain_low = js(doc["reg_domain"]);
    split_version(info);
    return true;
  }
  if (code < 0) {
    err = "no HTTP response from " + String(DEVICE_IP) + " (" + HTTPClient::errorToString(code) + ")";
    return false;
  }

  // 4.x: GET /config -> settings
  const int target_code = code;
  body = "";
  code = http_get("/config", body);
  if (code != 200) {
    err = "/target gave " + String(target_code) + ", /config gave " + String(code);
    return false;
  }
  JsonDocument filter;
  filter["settings"] = true;
  doc.clear();
  if (auto e = deserializeJson(doc, body, DeserializationOption::Filter(filter))) {
    err = String("/config JSON: ") + e.c_str();
    return false;
  }
  JsonObjectConst s = doc["settings"];
  if (s.isNull() || !s["version"].is<const char *>()) {
    err = "/config has no settings.version (unknown firmware)";
    return false;
  }
  info.api = 4;
  info.target = js(s["target"]);
  info.version = js(s["version"]);
  info.product_name = js(s["product_name"]);
  info.lua_name = js(s["lua_name"]);
  info.git_commit = js(s["git-commit"]);
  info.module_type = js(s["module-type"]);
  info.radio_type = js(s["radio-type"]);
  info.reg_domain_low = js(s["reg_domain_low"]);
  info.reg_domain_high = js(s["reg_domain_high"]);
  info.uidtype = js(s["uidtype"]);
  info.hardware_undefined = s["hardware_undefined"] | false;
  info.custom_hardware = s["custom_hardware"] | false;
  split_version(info);
  return true;
}

static String uid_text(const uint8_t *u) {
  char b[18];
  snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", u[0], u[1], u[2], u[3], u[4], u[5]);
  return b;
}

String BindInfo::uid_str() const { return known ? uid_text(uid) : String("unknown"); }

bool get_bind(BindInfo &bind, String &err) {
  bind = BindInfo();
  String body;  // also holds the options, with the home Wi-Fi password: never log it
  int code = http_get("/config", body);
  if (code != 200) return err = "/config gave " + String(code), false;
  JsonDocument filter;
  filter["config"]["uid"] = true;
  filter["config"]["uidtype"] = true;
  filter["settings"]["uidtype"] = true;
  JsonDocument doc(SpiRamAllocator::instance());
  DeserializationError e = deserializeJson(doc, body, DeserializationOption::Filter(filter));
  body = "";
  if (e) return err = String("/config JSON: ") + e.c_str(), false;
  JsonArrayConst uid = doc["config"]["uid"];
  if (uid.isNull() || uid.size() < 4 || uid.size() > 6) return err = "/config has no UID", false;
  for (size_t i = 0; i < uid.size(); i++) bind.uid[6 - uid.size() + i] = uid[i];
  bind.known = true;
  bind.bound = bind.uid[2] || bind.uid[3] || bind.uid[4] || bind.uid[5];
  bind.uidtype = js(doc["settings"]["uidtype"]);
  if (bind.uidtype.isEmpty()) bind.uidtype = js(doc["config"]["uidtype"]);
  return true;
}

bool get_options(Options &opt, String &err) {
  opt = Options();
  int code = http_get("/options.json", opt.raw);
  if (code != 200) {
    err = "/options.json gave " + String(code);
    return false;
  }
  JsonDocument doc(SpiRamAllocator::instance());
  if (auto e = deserializeJson(doc, opt.raw)) {
    err = String("/options.json JSON: ") + e.c_str();
    return false;
  }
  JsonArrayConst uid = doc["uid"];
  if (!uid.isNull() && uid.size() >= 6) {
    // 6-byte UID; older firmware may send fewer bytes, which are right-aligned like generateUID()
    for (int i = 0; i < 6; i++) opt.uid[i] = uid[uid.size() - 6 + i];
    opt.has_uid = true;
  } else if (!uid.isNull() && uid.size() >= 4) {
    for (size_t i = 0; i < uid.size(); i++) opt.uid[6 - uid.size() + i] = uid[i];
    opt.has_uid = true;
  }
  opt.domain = doc["domain"] | -1;
  opt.wifi_ssid = js(doc["wifi-ssid"]);
  opt.has_wifi_password = doc["wifi-password"].is<const char *>() && strlen(doc["wifi-password"]) > 0;
  opt.flash_discriminator = doc["flash-discriminator"] | 0UL;
  return true;
}

bool get_hardware(String &raw, String &err) {
  int code = http_get("/hardware.json", raw);
  if (code != 200) {
    err = "/hardware.json gave " + String(code);
    return false;
  }
  return true;
}

static String sanitize(const String &s) {
  String o;
  for (char c : s) o += (isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_') ? c : '_';
  return o.length() ? o : String("unknown");
}

bool backup_firmware(const DeviceInfo &info, const Options *opt, String &path_out, String &err, Progress progress) {
  mkdir(SD_MOUNT_POINT "/elrs/backups", 0775);
  String base = String(SD_MOUNT_POINT "/elrs/backups/") + sanitize(info.target) + "_" + sanitize(info.version);
  struct stat st;
  int n = 1;
  char suffix[8];
  do {
    snprintf(suffix, sizeof(suffix), "_%03d", n++);
  } while (stat((base + suffix + ".bin").c_str(), &st) == 0 && n < 1000);
  path_out = base + suffix + ".bin";

  WiFiClient client;
  HTTPClient http;
  http.setConnectTimeout(4000);
  http.setTimeout(10000);
  if (!http.begin(client, url("/firmware.bin"))) {
    err = "HTTP begin failed";
    return false;
  }
  int code = http.GET();
  if (code != 200) {
    err = "/firmware.bin gave " + String(code);
    http.end();
    return false;
  }
  int total = http.getSize();  // -1 if the server did not send a length
  FILE *f = fopen(path_out.c_str(), "wb");
  if (!f) {
    err = "cannot create " + path_out;
    http.end();
    return false;
  }
  const size_t BUF = 16 * 1024;
  uint8_t *buf = (uint8_t *)heap_caps_malloc(BUF, MALLOC_CAP_SPIRAM);
  WiFiClient *stream = http.getStreamPtr();
  size_t done = 0;
  uint32_t last_data = millis();
  bool ok = buf != nullptr;
  uint8_t first = 0;
  while (ok && (total < 0 || done < (size_t)total)) {
    size_t avail = stream->available();
    if (avail) {
      size_t want = std::min(avail, BUF);
      if (total > 0) want = std::min(want, (size_t)total - done);
      size_t got = stream->readBytes(buf, want);
      if (done == 0 && got) first = buf[0];
      if (fwrite(buf, 1, got, f) != got) {
        err = "SD write failed";
        ok = false;
      }
      done += got;
      last_data = millis();
      if (progress) progress(done, total < 0 ? 0 : total);
    } else if (!http.connected() && total < 0) {
      break;  // length unknown: the server closing the connection ends the file
    } else if (millis() - last_data > 10000) {
      err = "timed out after " + String(done) + " bytes";
      ok = false;
    } else {
      delay(2);
    }
  }
  fclose(f);
  heap_caps_free(buf);
  http.end();
  if (ok && total > 0 && done != (size_t)total) {
    err = "short download: " + String(done) + " of " + String(total);
    ok = false;
  }
  if (ok && first != 0xE9) {
    err = "file does not start with the ESP image magic 0xE9 (got 0x" + String(first, HEX) + ")";
    ok = false;
  }
  if (!ok) {
    remove(path_out.c_str());
    return false;
  }

  // Sidecar with what we know about the receiver (no secrets)
  String meta_path = path_out.substring(0, path_out.length() - 4) + ".json";
  JsonDocument meta(SpiRamAllocator::instance());
  meta["product_name"] = info.product_name;
  meta["lua_name"] = info.lua_name;
  meta["target"] = info.target;
  meta["version"] = info.version;
  meta["git_commit"] = info.git_commit;
  meta["radio_type"] = info.radio_type;
  meta["reg_domain_low"] = info.reg_domain_low;
  meta["reg_domain_high"] = info.reg_domain_high;
  meta["size"] = done;
  if (opt) meta["uid"] = opt->uid_str();
  String m;
  serializeJsonPretty(meta, m);
  if (FILE *mf = fopen(meta_path.c_str(), "wb")) {
    fwrite(m.c_str(), 1, m.length(), mf);
    fclose(mf);
  }
  return true;
}

}  // namespace elrs

// ---------------------------------------------------------------------------------------------
// Upload

namespace elrs {

static String plain_text(String s) {
  s.replace("<br/>", "\n");
  s.replace("<br>", "\n");
  String out;
  bool tag = false;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '<') tag = true;
    else if (c == '>') tag = false;
    else if (!tag) out += c;
  }
  out.trim();
  return out;
}

static bool parse_result(const String &body, UploadResult &res, String &err) {
  JsonDocument doc(SpiRamAllocator::instance());
  if (deserializeJson(doc, body)) {
    err = "unexpected answer: " + body.substring(0, 120);
    return false;
  }
  res.status = js(doc["status"]);
  res.msg = plain_text(js(doc["msg"]));
  return true;
}

static bool write_all(WiFiClient &c, const uint8_t *p, size_t n, String &err) {
  uint32_t last = millis();
  while (n) {
    size_t w = c.write(p, std::min<size_t>(n, 4096));
    if (w) {
      p += w;
      n -= w;
      last = millis();
    } else if (!c.connected()) {
      return err = "receiver closed the connection", false;
    } else if (millis() - last > 15000) {
      return err = "upload stalled", false;
    } else {
      delay(2);
    }
  }
  return true;
}

bool upload_firmware(const uint8_t *data, size_t len, bool gz, bool force, UploadResult &res, String &err,
                     Progress progress) {
  res = UploadResult();
  const String boundary = "----elrsPocketFlasher" + String(esp_random(), HEX);
  String force_part;
  if (force)
    force_part = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"force\"\r\n\r\n1\r\n";
  const String file_head = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"data\"; filename=\"" +
                           (gz ? "firmware.bin.gz" : "firmware.bin") +
                           "\"\r\nContent-Type: application/octet-stream\r\n\r\n";
  const String tail = "\r\n--" + boundary + "--\r\n";
  const size_t body_len = force_part.length() + file_head.length() + len + tail.length();

  WiFiClient c;
  if (!c.connect(DEVICE_IP, 80, 5000)) return err = "cannot connect to the receiver", false;
  c.setNoDelay(true);
  String head = String("POST /update HTTP/1.1\r\nHost: ") + DEVICE_IP +
                "\r\nUser-Agent: elrs-pocket-flasher\r\nX-FileSize: " + String(len) +
                "\r\nContent-Type: multipart/form-data; boundary=" + boundary +
                "\r\nContent-Length: " + String(body_len) + "\r\nConnection: close\r\n\r\n";
  bool ok = write_all(c, (const uint8_t *)head.c_str(), head.length(), err) &&
            write_all(c, (const uint8_t *)force_part.c_str(), force_part.length(), err) &&
            write_all(c, (const uint8_t *)file_head.c_str(), file_head.length(), err);
  const size_t CHUNK = 8192;
  for (size_t off = 0; ok && off < len; off += CHUNK) {
    ok = write_all(c, data + off, std::min(CHUNK, len - off), err);
    if (ok && progress) progress(std::min(off + CHUNK, len), len);
  }
  ok = ok && write_all(c, (const uint8_t *)tail.c_str(), tail.length(), err);
  if (!ok) {
    c.stop();
    return false;
  }

  // Answer: status line, headers, JSON body. The ESP32 verifies the image in Update.end() first.
  String resp;
  uint32_t t0 = millis(), last = millis();
  while (millis() - t0 < 60000 && millis() - last < 30000) {
    int a = c.available();
    if (a > 0) {
      char buf[256];
      int n = c.read((uint8_t *)buf, std::min(a, (int)sizeof(buf)));
      if (n > 0) resp.concat(buf, n);
      last = millis();
    } else if (!c.connected()) {
      break;
    } else {
      delay(5);
    }
  }
  c.stop();
  int body_at = resp.indexOf("\r\n\r\n");
  if (body_at < 0) return err = resp.length() ? "incomplete answer from the receiver" : "no answer from the receiver", false;
  int code = resp.substring(resp.indexOf(' ') + 1).toInt();
  if (code != 200) return err = "receiver answered HTTP " + String(code), false;
  return parse_result(resp.substring(body_at + 4), res, err);
}

static bool force_update(const char *action, UploadResult &res, String &err) {
  String body;
  int code = http_get((String("/forceupdate?action=") + action).c_str(), body, 30000);
  if (code != 200) return err = "forceupdate: HTTP " + String(code), false;
  return parse_result(body, res, err);
}

bool confirm_update(UploadResult &res, String &err) { return force_update("confirm", res, err); }
bool abort_update(UploadResult &res, String &err) { return force_update("abort", res, err); }

}  // namespace elrs
