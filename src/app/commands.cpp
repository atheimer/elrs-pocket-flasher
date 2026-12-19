#include "app/commands.h"
#include <Arduino.h>
#include <esp_chip_info.h>
#include <esp_heap_caps.h>
#include <mbedtls/sha256.h>
#include <sys/stat.h>
#include <algorithm>
#include <vector>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_app_desc.h>
#include <esp_ota_ops.h>
#include <esp_image_format.h>
#include <Update.h>
#include <ArduinoJson.h>
#include "version.h"
#include "app/log.h"
#include "board/battery.h"
#include "board/sd_card.h"
#include "core/binding.h"
#include "core/elrs_device.h"
#include "core/firmware_image.h"
#include "core/catalog.h"
#include "core/firmware_library.h"
#include "core/firmware_patcher.h"
#include "core/release_index.h"
#include "core/settings.h"
#include "core/version_picker.h"
#include "core/zip_reader.h"
#include "app/jobs.h"
#include "app/session.h"
#include "app/power.h"
#include "net/https.h"
#include "net/wifi_manager.h"

namespace commands {

static constexpr float BATTERY_MIN_V = 3.5f;  // PLAN.md M6: no flashing below this

// Current receiver session (kept in RAM only)
static wifi_mgr::Ap s_ap;
static bool s_have_ap;
static elrs::DeviceInfo s_info;
static bool s_have_info;
static elrs::Options s_opts;
static String s_hw;  // the receiver's hardware.json from the last read ("" if none)
static bool s_have_opts;
static elrs::BindInfo s_bind;     // in-use UID from /config (known == false if not readable)
static volatile bool s_last_ok = true;
static String s_last_backup;  // full /sdcard path of the last backup

bool last_ok() { return s_last_ok; }

static bool fail(const char *what, const String &err) {
  applog::printf("ERROR %s: %s", what, err.c_str());
  if (!jobs::in_background()) session::set_stage(session::Stage::Failed, err);
  return false;
}

static bool cmd_scan(bool quiet = false) {
  std::vector<wifi_mgr::Ap> aps;
  wifi_mgr::scan_elrs(aps, quiet);
  s_have_ap = false;
  for (const auto &ap : aps) {
    applog::printf("  %-14s %4ld dBm  ch %2ld  %s  %s", ap.ssid.c_str(), (long)ap.rssi, (long)ap.channel,
                   ap.auth.c_str(), ap.bssid_str().c_str());
    if (!s_have_ap && ap.ssid == wifi_mgr::RX_SSID) {
      s_ap = ap;
      s_have_ap = true;
    }
  }
  if (!s_have_ap) {
    if (!quiet) applog::printf("No receiver found. Power it with the radio OFF; its Wi-Fi starts after ~60 s.");
    return false;
  }
  int rx_count = 0;
  for (const auto &ap : aps) rx_count += ap.ssid == wifi_mgr::RX_SSID;
  if (rx_count > 1) applog::printf("Note: %d receivers in Wi-Fi mode; using the strongest.", rx_count);
  return true;
}

static bool cmd_connect() {
  if (!s_have_ap && !cmd_scan()) return false;
  return wifi_mgr::connect(s_ap) || fail("connect", "could not join " + s_ap.ssid);
}

static bool ensure_connected() { return wifi_mgr::on_receiver() || cmd_connect(); }

static bool cmd_id() {
  if (!ensure_connected()) return false;
  String err;
  uint32_t t0 = millis();
  s_have_info = elrs::identify(s_info, err);
  if (!s_have_info) return fail("identify", err);
  const auto &i = s_info;
  applog::printf("Receiver (%s API, %lu ms):", i.api == 3 ? "3.x /target" : "4.x /config", millis() - t0);
  applog::printf("  Product: %s", i.product_name.c_str());
  applog::printf("  Version: %s (%s)", i.version.c_str(), i.git_commit.c_str());
  applog::printf("  Target:  %s", i.target.c_str());
  applog::printf("  Lua:     %s", i.lua_name.c_str());
  if (i.radio_type.length()) applog::printf("  Radio:   %s", i.radio_type.c_str());
  {
    String d = i.reg_domain_low;
    if (i.reg_domain_high.length()) d += (d.length() ? " / " : "") + i.reg_domain_high;
    applog::printf("  Domain:  %s", d.length() ? d.c_str() : "(not reported)");
  }
  if (i.module_type.length() && i.module_type != "RX")
    applog::printf("  WARNING: module type is %s, not RX", i.module_type.c_str());
  if (i.hardware_undefined) applog::printf("  WARNING: hardware layout undefined");
  if (i.custom_hardware) applog::printf("  Note: custom hardware layout");
  if (i.uidtype.length()) applog::printf("  UID type: %s", i.uidtype.c_str());
  return true;
}

static bool cmd_opts() {
  if (!ensure_connected()) return false;
  String err;
  s_have_opts = elrs::get_options(s_opts, err);
  if (!s_have_opts) return fail("options", err);
  applog::printf("Options: UID %s, domain %d, home Wi-Fi %s%s, discriminator %lu", s_opts.uid_str().c_str(),
                 s_opts.domain, s_opts.wifi_ssid.length() ? s_opts.wifi_ssid.c_str() : "(none)",
                 s_opts.has_wifi_password ? " (password set)" : "", (unsigned long)s_opts.flash_discriminator);
  applog::long_text("options.json:", s_opts.masked());
  return true;
}

static bool cmd_hw() {
  if (!ensure_connected()) return false;
  String raw, err;
  s_hw = "";
  if (!elrs::get_hardware(raw, err)) return fail("hardware", err);
  s_hw = raw;
  applog::printf("hardware.json: %u bytes", raw.length());
  applog::long_text("hardware.json:", raw, 120);
  return true;
}

static void print_binding() {
  auto phrases = settings::phrase_list();
  auto r = binding::assess(s_opts, &s_bind, phrases);
  applog::printf("Binding: %s", r.line.c_str());
  applog::printf("  in use %s%s%s, flashed %s", r.live ? r.uid_str().c_str() : "(not reported)",
                 r.uidtype.length() ? " " : "", r.uidtype.length() ? ("[" + r.uidtype + "]").c_str() : "",
                 r.flashed ? binding::uid_text(r.flashed_uid).c_str() : "none");
}

// Bind state from /config. Older firmware may not report it; that is not an error.
static bool cmd_bind_state() {
  if (!ensure_connected()) return false;
  String err;
  if (!elrs::get_bind(s_bind, err)) applog::printf("Bind state: %s (using the flashed UID only)", err.c_str());
  if (s_have_opts) print_binding();
  return true;
}

static bool wants_lbt(const elrs::DeviceInfo &i);
static bool publish_versions(const String &current, bool prereleases, bool print);

// read [wait]: find the receiver (with "wait": keep scanning until it appears or 'stop'), read it,
// and publish it and its version list for the UI
static bool cmd_read(bool wait) {
  uint32_t t0 = millis();
  session::set_binding(binding::Selection());
  session::clear_receiver();
  s_have_info = s_have_opts = false;
  s_bind = elrs::BindInfo();
  session::set_stage(session::Stage::Waiting, "Power the receiver with the radio OFF. Its Wi-Fi starts after about 60 s.");
  if (wait) {
    if (wifi_mgr::on_receiver() || wifi_mgr::on_internet()) wifi_mgr::disconnect();
    int scans = 0;
    while (!cmd_scan(scans++ > 0)) {
      for (int i = 0; i < 20 && !jobs::cancel_requested(); i++) delay(100);
      if (jobs::cancel_requested()) {
        session::set_stage(session::Stage::Idle);
        return false;
      }
    }
  } else if (!cmd_scan()) {
    return fail("read", "no receiver found. Power it with the radio OFF; its Wi-Fi starts after ~60 s.");
  }
  session::set_stage(session::Stage::Connecting, s_ap.ssid + ", " + String(s_ap.rssi) + " dBm");
  if (!cmd_connect()) return false;
  session::set_stage(session::Stage::Reading);
  bool ok = cmd_id() && cmd_opts() && cmd_bind_state() && cmd_hw();
  if (!ok) return false;
  applog::printf("Read complete in %.1f s", (millis() - t0) / 1000.0f);
  session::Receiver r;
  r.valid = true;
  r.info = s_info;
  r.rssi = s_ap.rssi;
  r.home_wifi = s_opts.wifi_ssid.length() > 0;
  r.bind = binding::assess(s_opts, &s_bind, settings::phrase_list());
  r.lbt = wants_lbt(s_info);
  session::set_receiver(r);
  publish_versions(s_info.version, settings::prefs().prereleases, false);
  session::set_stage(session::Stage::Idle);
  return true;
}

static bool cmd_backup() {
  if (!sd_card::mounted()) return fail("backup", "no SD card");
  if (!s_have_info && !cmd_id()) return false;
  if (!s_have_opts) cmd_opts();
  String path, err;
  uint32_t t0 = millis();
  int last_pct = -1;
  applog::printf("Backing up firmware...");
  session::set_stage(session::Stage::Backup, "Saving the receiver's current firmware", 0);
  bool ok = elrs::backup_firmware(s_info, s_have_opts ? &s_opts : nullptr, path, err, [&](size_t done, size_t total) {
    if (total) session::set_pct(done * 100 / total);
    int pct = total ? (int)(done * 100 / total) : -1;
    if (pct >= 0 && pct / 25 != last_pct / 25) {
      last_pct = pct;
      applog::printf("  %d%% (%u KB)", pct, (unsigned)(done / 1024));
    }
  });
  if (!ok) return fail("backup", err);
  float secs = (millis() - t0) / 1000.0f;
  s_last_backup = path;
  applog::printf("Saved %s (%.1f s)", path.c_str() + strlen("/sdcard"), secs);
  return true;
}

static bool cmd_away(int seconds) {
  if (!s_have_ap && !cmd_scan()) return false;
  applog::printf("Hop test: leaving the receiver for %d s...", seconds);
  wifi_mgr::disconnect();
  for (int s = seconds; s > 0; s -= 5) {
    applog::printf("  away, %d s left", s);
    delay(std::min(s, 5) * 1000);
  }
  // Rescan: the receiver may have rebooted (and its Wi-Fi only returns after ~60 s)
  if (!cmd_scan()) return fail("hop test", "receiver AP gone after the hop");
  if (!cmd_connect() || !cmd_id()) return false;
  applog::printf("Hop test OK: the receiver stayed in Wi-Fi mode while we were away.");
  return true;
}

static bool cmd_info() {
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  applog::printf("ESP32-S3 rev %d, %u MHz, flash %u MB", chip.revision, ESP.getCpuFreqMHz(),
                 ESP.getFlashChipSize() / (1024 * 1024));
  applog::printf("PSRAM free %u KB, internal free %u KB (min %u KB)", ESP.getFreePsram() / 1024,
                 heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
                 heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024);
  applog::printf("SD: %s  Battery: %.2f V (~%d%%)", sd_card::status_text(), battery::voltage(), battery::percent());
  char id[9];
  applog::printf("App: %s build %s, slot %s", FLASHER_VERSION, build_id(esp_app_get_description(), id),
                 esp_ota_get_running_partition()->label);
  applog::printf("%s", wifi_mgr::status_line().c_str());
  return true;
}

static bool cmd_sdtest() {
  char msg[64];
  bool ok = sd_card::self_test(msg, sizeof(msg));
  applog::printf("SD test: %s", msg);
  return ok;
}

// nettest [dBm]: time a 1 MB HTTPS range read into PSRAM (no SD involved), optionally after raising
// the TX power, and print link details. Isolates network speed from SD speed.
static bool ensure_internet();
static bool cmd_nettest(int dbm) {
  if (!ensure_internet()) return false;
  if (dbm > 0) {
    esp_wifi_set_max_tx_power(dbm * 4);
    delay(200);
  }
  int8_t pwr = 0;
  esp_wifi_get_max_tx_power(&pwr);
  wifi_ap_record_t ap{};
  esp_wifi_sta_get_ap_info(&ap);
  uint8_t proto = 0;
  esp_wifi_get_protocol(WIFI_IF_STA, &proto);
  wifi_bandwidth_t bw = WIFI_BW_HT20;
  esp_wifi_get_bandwidth(WIFI_IF_STA, &bw);
  applog::printf("Link: RSSI %d dBm, ch %u, TX %.1f dBm, proto %s%s%s, %s, PS %s", ap.rssi, ap.primary, pwr / 4.0f,
                 proto & WIFI_PROTOCOL_11B ? "b" : "", proto & WIFI_PROTOCOL_11G ? "g" : "",
                 proto & WIFI_PROTOCOL_11N ? "n" : "", bw == WIFI_BW_HT40 ? "HT40" : "HT20",
                 WiFi.getSleep() ? "on" : "off");
  String err;
  std::vector<releases::Release> rels;
  if (!releases::load_cached(rels, err) && !releases::fetch(rels, err)) return fail("nettest", err);
  const releases::Release *r = releases::find(rels, "3.3.1");
  if (!r) return fail("nettest", "3.3.1 not in index");
  const size_t LEN = 1024 * 1024;
  uint8_t *buf = (uint8_t *)heap_caps_malloc(LEN, MALLOC_CAP_SPIRAM);
  if (!buf) return fail("nettest", "out of memory");
  uint32_t t0 = millis();
  bool ok = https::get_range(r->zip_url(), 0, LEN, buf, err);
  uint32_t dt = millis() - t0;
  heap_caps_free(buf);
  if (!ok) return fail("nettest", err);
  applog::printf("1 MB over HTTPS in %u ms = %u KB/s (incl. TLS handshake)", (unsigned)dt,
                 (unsigned)(1024000ULL / std::max<uint32_t>(dt, 1)));
  return true;
}

// inspect [path]: path relative to the SD root (e.g. /elrs/backups/x.bin); default = last backup
static bool cmd_inspect(const char *arg) {
  String path = (arg && *arg) ? String("/sdcard") + arg : s_last_backup;
  if (path.isEmpty()) return fail("inspect", "no path and no backup yet");
  fwimage::Info info;
  String err;
  if (!fwimage::inspect(path.c_str(), info, err)) return fail("inspect", err);
  applog::printf("%s: %u bytes, %s image, %u segments", path.c_str() + strlen("/sdcard"), (unsigned)info.file_size,
                 info.layout.is8285 ? "ESP8266/8285" : "ESP32", info.layout.segments);
  applog::printf("  App image ends at %u (0x%X), sha256 %s", (unsigned)info.layout.end, (unsigned)info.layout.end,
                 info.sha256_hex().c_str());
  if (info.digest_checked)
    applog::printf("  Image digest: %s", info.digest_ok ? "OK (image intact)" : "MISMATCH (image corrupt)");
  applog::printf("  Product: '%s'  Lua: '%s'", info.product.c_str(), info.lua.c_str());
  applog::long_text("  Options:", info.options);
  applog::long_text("  Hardware:", info.hardware, 100);
  return true;
}

// ---- wifi: saved internet networks --------------------------------------------------------------
static bool ensure_internet() {
  return wifi_mgr::join_internet(settings::wifi_list()) || fail("internet", "no internet connection");
}

static bool cmd_wifi(const String &sub, const String &arg) {
  if (sub == "add") {
    int bar = arg.indexOf('|');
    if (bar <= 0) return fail("wifi add", "usage: wifi add <ssid>|<password>");
    String ssid = arg.substring(0, bar), pass = arg.substring(bar + 1);
    if (!settings::wifi_add(ssid, pass)) return fail("wifi add", "could not save");
    applog::printf("Saved network '%s' (password %u chars)", ssid.c_str(), pass.length());
    return true;
  }
  if (sub == "del") {
    if (!settings::wifi_remove(arg.toInt())) return fail("wifi del", "no such entry");
    applog::printf("Removed network %d", (int)arg.toInt());
    return true;
  }
  if (sub == "join") return ensure_internet();
  if (sub == "scan") {  // every visible 2.4 GHz network (the ESP32-S3 has no 5 GHz radio)
    int n = WiFi.scanNetworks(false, false, false, 300);
    applog::printf("%d networks:", n);
    for (int i = 0; i < n; i++)
      applog::printf("  %4ld dBm ch %2ld  '%s'", (long)WiFi.RSSI(i), (long)WiFi.channel(i), WiFi.SSID(i).c_str());
    WiFi.scanDelete();
    return n >= 0;
  }
  auto list = settings::wifi_list();  // "wifi" / "wifi list"
  applog::printf("%u saved networks:", (unsigned)list.size());
  for (size_t i = 0; i < list.size(); i++)
    applog::printf("  %u: '%s' (password %u chars)", (unsigned)i, list[i].ssid.c_str(), list[i].pass.length());
  return true;
}

// ---- lib: firmware library -----------------------------------------------------------------------
static bool load_index(std::vector<releases::Release> &rels, bool online) {
  String err;
  if (online) {
    if (!ensure_internet()) return false;
    if (releases::fetch(rels, err)) return true;
    applog::printf("Index fetch failed (%s), using cached copy", err.c_str());
  }
  return releases::load_cached(rels, err) || fail("index", err);
}

static const char *state_name(library::State s) {
  return s == library::State::Complete ? "stored" : s == library::State::Partial ? "partial" : "-";
}

static bool cmd_lib_list(bool online) {
  std::vector<releases::Release> rels;
  if (!load_index(rels, online)) return false;
  size_t total_kb = 0;
  int stored = 0;
  applog::printf("%u releases (newest first):", (unsigned)rels.size());
  for (const auto &r : rels) {
    auto st = library::status(r.version);
    total_kb += st.bytes / 1024;
    stored += st.state == library::State::Complete;
    const char *old = library::wanted(rels, r, settings::prefs().prereleases) ? "" : "  (old: not kept)";
    if (st.state == library::State::Complete)
      applog::printf("  %-10s stored   %6u KB  %d RX%s", r.version.c_str(), (unsigned)(st.bytes / 1024), st.products, old);
    else
      applog::printf("  %-10s %-8s %6u KB%s", r.version.c_str(), state_name(st.state), (unsigned)(st.bytes / 1024), old);
  }
  applog::printf("%d of %u stored, %.1f MB on SD", stored, (unsigned)rels.size(), total_kb / 1024.0f);
  return true;
}

static bool cmd_lib_get(const String &version) {
  std::vector<releases::Release> rels;
  if (!load_index(rels, true)) return false;
  const releases::Release *r = releases::find(rels, version);
  if (!r) return fail("lib get", "unknown version " + version);
  String err;
  applog::printf("Downloading %s ...", version.c_str());
  return library::download(*r, err) || fail("lib get", err);
}

// Stable releases, plus RCs newer than the newest stable (or all RCs with "rc"); newest first.
static bool cmd_lib_sync(bool all_rcs) {
  std::vector<releases::Release> rels;
  if (!load_index(rels, true)) return false;
  String newest_stable;
  for (const auto &r : rels)
    if (!r.rc) {
      newest_stable = r.version;
      break;
    }
  std::vector<const releases::Release *> todo;
  for (const auto &r : rels)
    if (library::wanted(rels, r, all_rcs) && library::status(r.version).state != library::State::Complete)
      todo.push_back(&r);
  applog::printf("Sync: %u to download (newest stable %s)", (unsigned)todo.size(), newest_stable.c_str());
  int done = 0, failed = 0;
  uint32_t t0 = millis();
  int stored = 0;  // kept versions already complete
  for (const auto &r : rels)
    stored += library::wanted(rels, r, all_rcs) && library::status(r.version).state == library::State::Complete;
  bool low_battery = false;
  for (const auto *r : todo) {
    if (jobs::cancel_requested()) break;
    if (jobs::in_background() && !power::downloads_allowed()) {
      low_battery = true;
      break;
    }
    if (sd_card::free_gb() < 1.0f) {
      applog::printf("Sync: SD card nearly full, stopping");
      session::set_library("Library: SD card nearly full");
      return false;
    }
    const int n = done + failed + 1;
    applog::printf("[%d/%u] %s", n, (unsigned)todo.size(), r->version.c_str());
    const String what = "Downloading " + r->version + " (" + n + " of " + todo.size() + ")";
    session::set_library(what);
    String err;
    int last_pct = -1;
    if (library::download(*r, err, [&](size_t d, size_t t) {
          int pct = t ? (int)(d * 100 / t) : 0;
          if (pct != last_pct) session::set_library(what + " " + (last_pct = pct) + "%");
        }))
      done++;
    else if (jobs::cancel_requested()) {
      applog::printf("  %s paused (resumes later)", r->version.c_str());
      break;
    } else {
      failed++;
      applog::printf("  ERROR %s: %s", r->version.c_str(), err.c_str());
      if (!wifi_mgr::on_internet() && !ensure_internet()) break;  // connection lost
    }
  }
  applog::printf("Sync %s: %d downloaded, %d failed, %.1f min", jobs::cancel_requested() ? "stopped" : "finished",
                 done, failed, (millis() - t0) / 60000.0f);
  const int left = (int)todo.size() - done;
  if (low_battery) applog::printf("Sync: battery below %d%%, downloads wait for USB power", 60);
  if (left == 0) session::set_library("Library up to date: " + String(stored + done) + " versions");
  else if (low_battery)
    session::set_library("Library: " + String(left) + " to download (waits for USB or 60% battery)");
  else if (jobs::cancel_requested())
    session::set_library("Library: paused, " + String(left) + " to download");
  else
    session::set_library("Library: " + String(left) + " not downloaded (" + failed + " failed)");
  return failed == 0 && !jobs::cancel_requested();
}

// lib auto: the quiet power-on check (PLAN.md §2.1). If a saved network is in range, refresh the
// release list and download what is missing; otherwise just report the stored state.
// lib prune [go]: list (or with "go", delete) stored versions the library no longer keeps
static bool cmd_lib_prune(bool go) {
  std::vector<releases::Release> rels;
  String err;
  if (!releases::load_cached(rels, err)) return fail("lib prune", err);
  int n = 0;
  float mb = 0;
  for (const auto &r : rels) {
    const auto st = library::status(r.version);
    if (st.state == library::State::None || library::wanted(rels, r, settings::prefs().prereleases)) continue;
    n++;
    mb += st.bytes / 1048576.0f;
    if (!go) {
      applog::printf("  %-10s %6.1f MB", r.version.c_str(), st.bytes / 1048576.0f);
    } else if (!library::erase(r.version, err)) {
      applog::printf("  ERROR %s: %s", r.version.c_str(), err.c_str());
    } else {
      applog::printf("  removed %s (%.1f MB)", r.version.c_str(), st.bytes / 1048576.0f);
    }
  }
  if (!go && n) applog::printf("%d old versions (%.0f MB). 'lib prune go' deletes them.", n, mb);
  else applog::printf(go ? "Removed %d old versions, %.0f MB freed" : "Nothing to remove", n, mb);
  return true;
}

static bool cmd_lib_auto() {
  std::vector<releases::Release> rels;
  String err;
  auto stored_line = [&]() {
    int n = 0, want = 0;
    for (const auto &r : rels)
      if (library::wanted(rels, r, false)) {
        want++;
        n += library::status(r.version).state == library::State::Complete;
      }
    return String(n) + " of " + want + " versions stored";
  };
  releases::load_cached(rels, err);
  if (settings::wifi_list().empty()) {
    session::set_library("Library: " + stored_line() + " (no Wi-Fi network saved)");
    return true;
  }
  if (!power::downloads_allowed()) {
    session::set_library("Library: " + stored_line() + " (updates wait for USB or 60% battery)");
    return true;
  }
  session::set_library("Library: checking for new releases");
  if (!wifi_mgr::on_internet() && !wifi_mgr::join_internet(settings::wifi_list())) {
    applog::printf("Library check: no saved network in range");
    session::set_library("Library: " + stored_line() + " (offline)");
    return true;
  }
  return cmd_lib_sync(false);
}

static bool cmd_lib_index(const String &version) {
  std::vector<releases::Release> rels;
  if (!load_index(rels, false)) return false;
  const releases::Release *r = releases::find(rels, version);
  if (!r) return fail("lib reindex", "unknown version " + version);
  String err;
  return library::index(*r, err) || fail("lib reindex", err);
}

// Newest version whose catalog is stored, or "".
static String newest_stored() {
  std::vector<releases::Release> rels;
  String err;
  if (!releases::load_cached(rels, err)) return "";
  for (const auto &r : rels)
    if (library::status(r.version).state == library::State::Complete) return r.version;
  return "";
}

static bool cmd_lib_match(String version) {
  if (!s_have_info) return fail("lib match", "read a receiver first ('read')");
  if (version.isEmpty()) version = newest_stored();
  if (version.isEmpty()) return fail("lib match", "no stored release (lib get <version>)");
  std::vector<catalog::Product> all;
  String err;
  if (!catalog::load(library::catalog_path(version), all, err)) return fail("lib match", err);
  int level = 0;
  auto m = catalog::match(all, s_info, level);
  static const char *levels[] = {"no match", "product + firmware", "legacy target name", "firmware family only",
                                 "hardware undefined: whole family"};
  applog::printf("Catalog %s (%u RX products): %u candidates, %s", version.c_str(), (unsigned)all.size(),
                 (unsigned)m.size(), levels[level]);
  for (size_t i = 0; i < m.size() && i < 12; i++)
    applog::printf("  %s: '%s' fw %s min %s%s", m[i].id.c_str(), m[i].product_name.c_str(), m[i].firmware.c_str(),
                   m[i].min_version.c_str(), m[i].wifi ? "" : " (no wifi upload)");
  if (m.size() > 12) applog::printf("  ... and %u more", (unsigned)(m.size() - 12));
  return level > 0;
}

// Network-hop path: read only what is needed from the remote zip with Range requests.
static bool cmd_lib_remote(const String &version) {
  std::vector<releases::Release> rels;
  if (!load_index(rels, true)) return false;
  const releases::Release *r = releases::find(rels, version);
  if (!r) return fail("lib remote", "unknown version " + version);
  String err;
  uint32_t t0 = millis();
  HttpZipSource src;
  if (!src.open(r->zip_url(), err)) return fail("lib remote", err);
  ZipReader zip;
  if (!zip.open(&src, err)) return fail("lib remote", err);
  applog::printf("Remote %s: %u KB, %u entries, directory read in %lu ms", version.c_str(),
                 (unsigned)(src.size() / 1024), (unsigned)zip.count(), millis() - t0);
  String fw = "Unified_ESP32_2400_RX";
  if (s_have_info) fw = s_info.target;  // zip folders use the catalog's case; find it below
  String entry;
  zip.for_each([&](const ZipEntry &e) {
    if (entry.isEmpty() && e.name.startsWith("firmware/FCC/") && e.name.endsWith("/firmware.bin") &&
        e.name.substring(13, e.name.length() - 13).equalsIgnoreCase(fw))
      entry = e.name;
  });
  if (entry.isEmpty()) return fail("lib remote", "no FCC firmware for " + fw);
  for (const char *name : {"firmware/hardware/targets.json", entry.c_str()}) {
    uint8_t *data;
    size_t len;
    uint32_t t1 = millis();
    if (!zip.extract(name, data, len, err)) return fail("lib remote", err);
    heap_caps_free(data);
    applog::printf("  %s: %u bytes, CRC OK, %lu ms", name, (unsigned)len, millis() - t1);
  }
  applog::printf("Remote fetch OK in %.1f s", (millis() - t0) / 1000.0f);
  return true;
}

// ---- M3: prepare an image for the receiver, flash it, verify -------------------------------------
static patcher::Image s_img;  // patched image, kept in PSRAM until flashed
static patcher::Image s_gz;   // its gzip (ESP8285 receivers)
static String s_img_version, s_img_target, s_img_product, s_img_path;
static bool s_img_names_target = false;  // image carries BEEFCAFE + the receiver's target name
static bool s_mismatch_pending = false;

static String sha256_hex(const uint8_t *d, size_t n) {
  uint8_t h[32];
  mbedtls_sha256(d, n, h, 0);
  char b[65];
  for (int i = 0; i < 32; i++) sprintf(b + i * 2, "%02x", h[i]);
  return b;
}

static bool wants_lbt(const elrs::DeviceInfo &i) {
  return i.reg_domain_low.indexOf("LBT") >= 0 || i.reg_domain_high.indexOf("LBT") >= 0;
}

static bool save_file(const String &path, const uint8_t *d, size_t n, String &err) {
  mkdir("/sdcard/elrs", 0775);
  mkdir("/sdcard/elrs/out", 0775);
  FILE *f = fopen(path.c_str(), "wb");
  if (!f) return err = "cannot write " + path, false;
  bool ok = fwrite(d, 1, n, f) == n;
  ok = fclose(f) == 0 && ok;
  return ok || (err = "SD write failed", false);
}

// uid <phrase>: the 6-byte UID a binding phrase gives (to compare with a receiver's)
static bool cmd_uid(const char *phrase) {
  uint8_t u[6];
  patcher::phrase_uid(phrase, u);
  applog::printf("UID %02X:%02X:%02X:%02X:%02X:%02X  [%u,%u,%u,%u,%u,%u]", u[0], u[1], u[2], u[3], u[4], u[5], u[0],
                 u[1], u[2], u[3], u[4], u[5]);
  return true;
}

// ---- M4: binding phrases, binding choice, version list -----------------------------------------
static String phrase_name(const std::vector<settings::Phrase> &list, size_t i) {
  return list[i].label.length() ? list[i].label : "#" + String(i);
}

// phrase [list] | phrase add <label>|<phrase> | phrase del <n>. Phrases are never printed.
static bool cmd_phrase(const String &sub, const String &arg) {
  if (sub == "add") {
    int bar = arg.indexOf('|');
    if (bar < 0) return fail("phrase", "usage: phrase add <label>|<phrase>");
    String label = arg.substring(0, bar), phrase = arg.substring(bar + 1);
    label.trim();
    if (!settings::phrase_add(label, phrase))
      return fail("phrase", "not saved (empty, over 128 chars, label over 32, or list full)");
    uint8_t u[6];
    patcher::phrase_uid(phrase, u);
    applog::printf("Saved '%s' (UID %s)", label.c_str(), binding::uid_text(u).c_str());
  } else if (sub == "del") {
    if (!settings::phrase_remove(arg.toInt())) return fail("phrase", "no entry " + arg);
  } else if (sub.length() && sub != "list") {
    return fail("phrase", "usage: phrase [list|add <label>|<phrase>|del <n>]");
  }
  auto list = settings::phrase_list();
  applog::printf("%u saved binding phrases:", (unsigned)list.size());
  for (size_t i = 0; i < list.size(); i++) {
    uint8_t u[6];
    patcher::phrase_uid(list[i].phrase, u);
    applog::printf("  %u: %-20s UID %s (%u chars)", (unsigned)i, phrase_name(list, i).c_str(),
                   binding::uid_text(u).c_str(), list[i].phrase.length());
  }
  return true;
}

static const char *choice_name(binding::Choice c) {
  switch (c) {
    case binding::Choice::Keep: return "keep";
    case binding::Choice::Saved: return "saved";
    case binding::Choice::New: return "new";
    case binding::Choice::None: return "none";
  }
  return "?";
}

// binding [keep | none | saved <n> | new <phrase>]: show the status and choose what 'prep' writes
static bool cmd_binding(const String &sub, const String &arg) {
  if (!s_have_opts) return fail("binding", "read a receiver first ('read')");
  auto phrases = settings::phrase_list();
  auto r = binding::assess(s_opts, &s_bind, phrases);
  binding::Selection sel = session::binding_choice();
  if (sub == "keep") sel = {binding::Choice::Keep, -1, ""};
  else if (sub == "none") sel = {binding::Choice::None, -1, ""};
  else if (sub == "saved") sel = {binding::Choice::Saved, (int)arg.toInt(), ""};
  else if (sub == "new") sel = {binding::Choice::New, -1, arg};
  else if (sub.length()) return fail("binding", "usage: binding [keep|none|saved <n>|new <phrase>]");
  if (sub == "saved" && (arg.isEmpty() || !isdigit((unsigned char)arg[0])))
    return fail("binding", "usage: binding saved <n> (see 'phrase')");

  applog::printf("Binding: %s", r.line.c_str());
  patcher::UidMode mode;
  uint8_t uid[6];
  String what, err;
  if (!binding::resolve(sel, r, phrases, mode, uid, what, err)) return fail("binding", err);
  session::set_binding(sel);
  applog::printf("Choice: %s -> %s", choice_name(sel.choice), what.c_str());
  String opts = "keep";
  if (binding::allowed(binding::Choice::None, r)) opts += " | none";
  opts += phrases.empty() ? " | new <phrase>" : " | saved <n> | new <phrase>";
  applog::printf("  options: %s", opts.c_str());
  return true;
}

// The receiver's product in a stored or remote catalog, when exactly one matches.
static bool product_in(const String &catalog_path, catalog::Product &out) {
  std::vector<catalog::Product> all;
  String err;
  if (!catalog::load(catalog_path, all, err)) return false;
  int level = 0;
  auto m = catalog::match(all, s_info, level);
  if (m.size() != 1) return false;
  out = m[0];
  return true;
}

// Version list for `current` (PLAN.md §2.4), published for the UI; printed on the console with `print`.
static bool publish_versions(const String &current, bool prereleases, bool print) {
  std::vector<releases::Release> rels;
  String err;
  if (!releases::load_cached(rels, err)) {
    if (!print) return false;  // the UI flow never goes online just for the list
    if (!load_index(rels, true)) return false;
  }

  // Identify the product once: from the current version's catalog, else the newest stored one,
  // else the catalog of the last remote 'prep'
  catalog::Product prod;
  bool have_prod = false;
  String from;
  std::vector<String> tries;
  if (s_have_info && library::status(s_info.version).state == library::State::Complete) tries.push_back(s_info.version);
  String newest = s_have_info ? newest_stored() : String();
  if (newest.length()) tries.push_back(newest);
  for (const auto &v : tries)
    if (!have_prod && product_in(library::catalog_path(v), prod)) have_prod = true, from = v;
  if (!have_prod && s_have_info && product_in("/sdcard/elrs/out/catalog_remote.json", prod)) have_prod = true, from = "remote";

  picker::Input in;
  in.releases = &rels;
  in.current = current;
  in.show_prereleases = prereleases;
  if (have_prod) in.min_version = prod.min_version;
  in.stored = [](const String &v) { return library::status(v).state == library::State::Complete; };
  in.has_product = [&](const String &v) {
    if (!have_prod || library::status(v).state != library::State::Complete) return picker::Has::Unknown;
    std::vector<catalog::Product> all;
    String e;
    if (!catalog::load(library::catalog_path(v), all, e)) return picker::Has::Unknown;
    for (const auto &p : all)
      if (p.id == prod.id) return picker::Has::Yes;
    return picker::Has::No;
  };
  session::Versions out;
  out.valid = true;
  out.product = have_prod ? prod.product_name : String();
  out.list = picker::build(in);
  if (s_have_info && current == s_info.version) session::set_versions(out);
  if (!print) return true;

  if (have_prod)
    applog::printf("Versions for %s (%s, min %s, from %s catalog):", prod.product_name.c_str(), prod.id.c_str(),
                   prod.min_version.length() ? prod.min_version.c_str() : "-", from.c_str());
  else
    applog::printf("Versions for %s, running %s (product not identified in a stored catalog: not filtered)",
                   s_have_info ? s_info.product_name.c_str() : "(no receiver)", current.c_str());
  for (const auto &e : out.list) {
    String badges;
    if (e.current) badges += e.custom ? " [current, custom build]" : " [current]";
    if (e.latest) badges += " [latest]";
    if (e.recommended) badges += " [recommended]";
    if (e.rc) badges += " [pre-release]";
    if (e.other_major) badges += " [other major]";
    if (!e.custom) badges += e.stored ? "" : " [download]";
    if (e.product == picker::Has::Unknown && !e.custom) badges += " [unchecked]";
    applog::printf("  %s %-11s%s", e.recommended ? "*" : " ", e.version.c_str(), badges.c_str());
  }
  for (const auto &e : out.list)
    if (e.recommended && !e.current)
      applog::printf("Recommended: %s%s%s", e.version.c_str(), picker::warning(e, current).length() ? ". " : "",
                     picker::warning(e, current).c_str());
  return true;
}

// versions [rc] [as <version>]: the version list for the receiver last read (PLAN.md §2.4).
// "as" pretends the receiver runs another version (to check the rules).
static bool cmd_versions(const String &args) {
  const bool prereleases = (" " + args + " ").indexOf(" rc ") >= 0 || settings::prefs().prereleases;
  String current = s_info.version;
  int as = args.indexOf("as ");
  if (as >= 0) {
    current = args.substring(as + 3);
    current.trim();
  }
  if (!s_have_info && as < 0) return fail("versions", "read a receiver first ('read'), or 'versions as <v>'");
  return publish_versions(current, prereleases, true);
}

// Does a product's pin layout (layout file plus its overlay) match the receiver's hardware.json?
// Only the keys the receiver reports are compared, except power_values: 3.x stores those in dBm and
// 4.x as radio register values, so they differ for the same hardware.
static bool pins_match(const uint8_t *layout, size_t n, const String &overlay, const String &hw) {
  JsonDocument L, O, H;
  if (deserializeJson(L, (const char *)layout, n) || deserializeJson(H, hw)) return false;
  if (overlay.length() && !deserializeJson(O, overlay))
    for (JsonPair kv : O.as<JsonObject>()) L[kv.key()] = kv.value();
  for (JsonPair kv : H.as<JsonObject>()) {
    if (!strcmp(kv.key().c_str(), "power_values")) continue;
    String a, b;
    serializeJson(kv.value(), a);
    serializeJson(L[kv.key()], b);
    if (a != b) return false;
  }
  return true;
}

// Several products fit the receiver's name (3.x receivers often report a generic one such as
// "915RX"). Keep those whose pins match its hardware.json; if one is left it is the answer,
// otherwise the choice goes to the session for the UI to ask.
static bool narrow_products(ZipReader &zip, std::vector<catalog::Product> &m, const String &version, bool lbt) {
  std::vector<bool> match(m.size(), false);
  int n_match = 0;
  if (s_hw.length()) {
    std::vector<std::pair<String, bool>> seen;  // layout+overlay already checked
    for (size_t i = 0; i < m.size(); i++) {
      const String dir = m[i].firmware.indexOf("_TX") >= 0 ? "TX/" : "RX/";
      const String key = dir + m[i].layout_file + "|" + m[i].overlay;
      auto it = std::find_if(seen.begin(), seen.end(), [&](const std::pair<String, bool> &x) { return x.first == key; });
      bool ok = false;
      if (it != seen.end()) {
        ok = it->second;
      } else if (m[i].layout_file.length()) {
        uint8_t *p = nullptr;
        size_t n = 0;
        String err;
        if (zip.extract(("firmware/hardware/" + dir + m[i].layout_file).c_str(), p, n, err)) {
          ok = pins_match(p, n, m[i].overlay, s_hw);
          heap_caps_free(p);
        }
        seen.push_back({key, ok});
      }
      match[i] = ok;
      n_match += ok;
    }
    applog::printf("%u products fit the name, %d match the receiver's pins", (unsigned)m.size(), n_match);
  }
  if (n_match == 1) {
    for (size_t i = 0; i < m.size(); i++)
      if (match[i]) m = {m[i]};
    return true;
  }
  session::Choices c;
  c.version = version;
  c.lbt = lbt;
  for (int pass = 0; pass < 2; pass++)
    for (size_t i = 0; i < m.size(); i++)
      if (match[i] == (pass == 0)) c.list.push_back({m[i].id, m[i].product_name, match[i]});
  session::set_choices(c);
  return false;
}

// prep <version> [product-id] [fcc|lbt]: build the image for the receiver last read, from the
// library (or the remote zip when the version is not stored). Keeps the receiver's options and UID.
static bool cmd_prep(const String &args) {
  if (!s_have_info || !s_have_opts) return fail("prep", "read a receiver first ('read')");
  String version, product_id;
  int band = 0;  // 0 = from the receiver's domain, 1 = FCC, 2 = LBT
  {
    String a = args + " ";
    int start = 0, sp;
    while ((sp = a.indexOf(' ', start)) >= 0) {
      String t = a.substring(start, sp);
      start = sp + 1;
      if (t.isEmpty()) continue;
      if (t.equalsIgnoreCase("fcc")) band = 1;
      else if (t.equalsIgnoreCase("lbt")) band = 2;
      else if (version.isEmpty()) version = t;
      else product_id = t;
    }
  }
  if (version.isEmpty()) return fail("prep", "usage: prep <version> [product-id] [fcc|lbt]");
  const bool lbt = band ? band == 2 : wants_lbt(s_info);
  session::set_stage(session::Stage::Prepare, "Preparing " + version);
  s_img.release();
  s_gz.release();
  s_img_version = "";
  s_mismatch_pending = false;

  std::vector<releases::Release> rels;
  String err;
  const bool stored = library::status(version).state == library::State::Complete;
  if (!releases::load_cached(rels, err) && !load_index(rels, true)) return false;
  const releases::Release *rel = releases::find(rels, version);
  if (!rel) return fail("prep", "unknown version " + version);

  uint32_t t0 = millis();
  FileZipSource fsrc;
  HttpZipSource hsrc;
  ZipSource *src;
  String catalog_path;
  if (stored) {
    if (!fsrc.open(library::zip_path(version).c_str(), err)) return fail("prep", err);
    src = &fsrc;
    catalog_path = library::catalog_path(version);
  } else {
    applog::printf("%s is not in the library: reading it from the internet", version.c_str());
    session::set_stage(session::Stage::Download, "Reading " + version + " from the internet");
    if (!ensure_internet()) return fail("prep", "no internet: " + version + " is not stored and no saved network is in range");
    if (!hsrc.open(rel->zip_url(), err)) return fail("prep", err);
    src = &hsrc;
    mkdir("/sdcard/elrs", 0775);
    mkdir("/sdcard/elrs/out", 0775);
    catalog_path = "/sdcard/elrs/out/catalog_remote.json";
  }
  ZipReader zip;
  if (!zip.open(src, err)) return fail("prep", err);
  if (!stored) {
    int count = 0;
    if (!catalog::build(zip, version, catalog_path, count, err)) return fail("prep", err);
  }
  std::vector<catalog::Product> all;
  if (!catalog::load(catalog_path, all, err)) return fail("prep", err);
  session::set_stage(session::Stage::Prepare, "Preparing " + version);

  catalog::Product prod;
  if (product_id.length()) {
    auto it = std::find_if(all.begin(), all.end(), [&](const catalog::Product &p) { return p.id == product_id; });
    if (it == all.end()) return fail("prep", "no product " + product_id + " in " + version);
    prod = *it;
  } else {
    int level = 0;
    auto m = catalog::match(all, s_info, level);
    if (m.empty()) return fail("prep", "no matching product in " + version);
    if (m.size() > 1 && !narrow_products(zip, m, version, lbt)) {
      auto c = session::choices();
      for (size_t i = 0; i < c.list.size() && i < 12; i++)
        applog::printf("  %s: '%s'%s", c.list[i].id.c_str(), c.list[i].name.c_str(), c.list[i].pins_match ? " (pins match)" : "");
      applog::printf("prep: %u products fit this receiver: choose one (prep %s <product-id>)", (unsigned)c.list.size(),
                     version.c_str());
      if (!jobs::in_background()) session::set_stage(session::Stage::Choose, "Several receivers use this firmware");
      return false;
    }
    if (m.size() == 1 && level) applog::printf("Product: %s ('%s')", m[0].id.c_str(), m[0].product_name.c_str());
    prod = m[0];
  }
  if (prod.min_version.length() && releases::compare(version, prod.min_version) < 0)
    return fail("prep", prod.product_name + " needs " + prod.min_version + " or newer");
  {
    picker::Entry e;
    e.version = version;
    e.rc = rel->rc;
    e.other_major = picker::major_of(version) != picker::major_of(s_info.version);
    String w = picker::warning(e, s_info.version);
    if (w.length()) applog::printf("NOTE: %s", w.c_str());
  }
  if (!prod.wifi) applog::printf("WARNING: targets.json does not list Wi-Fi upload for this product");

  const String dir = prod.firmware.indexOf("_TX") >= 0 ? "TX/" : "RX/";
  const String fw_entry = String("firmware/") + (lbt ? "LBT/" : "FCC/") + prod.firmware + "/firmware.bin";
  struct Buf {
    uint8_t *p = nullptr;
    size_t n = 0;
    ~Buf() { heap_caps_free(p); }
  } fw, layout, logo;
  if (!zip.extract(fw_entry.c_str(), fw.p, fw.n, err)) return fail("prep", err);
  if (prod.layout_file.length() &&
      !zip.extract(("firmware/hardware/" + dir + prod.layout_file).c_str(), layout.p, layout.n, err))
    return fail("prep", err);
  if (prod.logo_file.length() && !zip.extract(("firmware/hardware/logo/" + prod.logo_file).c_str(), logo.p, logo.n, err))
    return fail("prep", err);

  patcher::Parts parts;
  parts.fw = fw.p;
  parts.fw_len = fw.n;
  parts.product_name = prod.product_name;
  parts.lua_name = prod.lua_name;
  parts.layout = layout.p ? String((const char *)layout.p) : String();
  parts.overlay = prod.overlay;
  parts.logo = logo.p;
  parts.logo_len = logo.n;
  parts.prior_target_name = prod.prior_target_name;
  uint32_t disc = 0;
  while (!disc) disc = esp_random();  // randint(1, 2**32-1)
  {
    auto phrases = settings::phrase_list();
    auto r = binding::assess(s_opts, &s_bind, phrases);
    patcher::UidMode mode;
    uint8_t uid[6];
    String what;
    if (!binding::resolve(session::binding_choice(), r, phrases, mode, uid, what, err)) return fail("prep", err);
    applog::printf("Binding: %s", what.c_str());
    if (!patcher::make_options(s_opts.raw, mode, uid, disc, parts.options, err)) return fail("prep", err);
  }
  if (!patcher::build(parts, s_img, err)) return fail("prep", err);

  applog::printf("Image: %s %s %s for '%s'", prod.firmware.c_str(), version.c_str(), lbt ? "LBT" : "FCC",
                 prod.product_name.c_str());
  applog::printf("  release file %u bytes, trailer at %u, image %u bytes, sha256 %s", (unsigned)fw.n,
                 (unsigned)s_img.trailer_at, (unsigned)s_img.len, sha256_hex(s_img.data, s_img.len).c_str());
  {
    elrs::Options shown;
    shown.raw = parts.options;
    applog::long_text("  options:", shown.masked());
  }
  s_img_names_target = patcher::has_target(s_img.data, s_img.len, s_info.target);
  if (!s_img_names_target)
    applog::printf("  NOTE: the image does not name %s: 'flash' will refuse it without 'force'",
                   s_info.target.c_str());
  String base = "/sdcard/elrs/out/" + prod.firmware + "_" + version + (lbt ? "_LBT" : "_FCC");
  if (s_img.is8285) {
    uint32_t tz = millis();
    if (!patcher::gzip(s_img.data, s_img.len, s_gz, err)) return fail("prep", err);
    applog::printf("  gzip: %u bytes (%u%%) in %lu ms, checked", (unsigned)s_gz.len,
                   (unsigned)(s_gz.len * 100 / s_img.len), millis() - tz);
  }
  s_img_path = base + (s_img.is8285 ? ".bin.gz" : ".bin");
  const patcher::Image &up = s_img.is8285 ? s_gz : s_img;
  if (!save_file(s_img_path, up.data, up.len, err)) return fail("prep", err);
  if (s_img.is8285 && !save_file(base + ".bin", s_img.data, s_img.len, err)) return fail("prep", err);
  s_img_version = version;
  s_img_target = s_info.target;
  s_img_product = s_info.product_name;
  applog::printf("Ready to flash: %s (%.1f s). Next: 'flash'", s_img_path.c_str() + strlen("/sdcard"),
                 (millis() - t0) / 1000.0f);
  return true;
}

static bool show_result(const elrs::UploadResult &r) {
  if (r.status == "ok") {
    session::set_stage(session::Stage::Rebooting, r.msg);
    applog::printf("Receiver: %s", r.msg.c_str());
    applog::printf("Flashed. The receiver reboots now; 'verify' checks the new version once its Wi-Fi is back.");
    s_mismatch_pending = false;
    return true;
  }
  if (r.status == "mismatch") {
    applog::long_text("Receiver reports a TARGET MISMATCH:", r.msg, 100);
    applog::printf("The image is uploaded but not active. 'confirm' flashes it anyway, 'abort' cancels.");
    s_mismatch_pending = true;
    session::set_stage(session::Stage::Mismatch, r.msg);
    return false;
  }
  applog::printf("Receiver: %s %s", r.status.c_str(), r.msg.c_str());
  session::set_stage(session::Stage::Failed, "receiver says: " + r.status + " " + r.msg);
  return false;
}

// flash [force] [nobackup]: back up the receiver, then upload the prepared image
static bool cmd_flash(const String &args) {
  if (s_img_version.isEmpty() || !s_img.data) return fail("flash", "nothing prepared ('prep <version>')");
  const bool force = args.indexOf("force") >= 0, backup = args.indexOf("nobackup") < 0;
  if (!ensure_connected()) return false;
  // Make sure it is the same receiver the image was made for
  String err;
  elrs::DeviceInfo now;
  if (!elrs::identify(now, err)) return fail("flash", err);
  if (now.target != s_img_target || now.product_name != s_img_product)
    return fail("flash", "this is not the receiver the image was prepared for (" + now.product_name + ")");
  // Our own target check. The receiver checks raw images itself, but accepts any gzip upload
  // unchecked, so for ESP8285 images this is the only check.
  const bool rx8285 = s_img_target.indexOf("ESP8285") >= 0, rx32 = s_img_target.indexOf("ESP32") >= 0;
  if ((rx8285 && !s_img.is8285) || (rx32 && s_img.is8285))
    return fail("flash", String("this is an ") + (s_img.is8285 ? "ESP8285" : "ESP32") + " image and the receiver is " +
                             s_img_target + ": refusing");
  if (!s_img_names_target && !force)
    return fail("flash", "the image is not for " + s_img_target + ". 'flash force' only if you are sure.");
  if (battery::voltage() < BATTERY_MIN_V)
    return fail("flash", "the flasher's battery is low (" + String(battery::voltage(), 2) + " V). Charge it first.");
  if (backup && !cmd_backup()) return fail("flash", "backup failed; not flashing ('flash nobackup' skips it)");

  const patcher::Image &up = s_img.is8285 ? s_gz : s_img;
  applog::printf("Uploading %u bytes%s...", (unsigned)up.len, force ? " (force)" : "");
  session::set_stage(session::Stage::Upload, "Sending " + s_img_version + " to the receiver", 0);
  uint32_t t0 = millis();
  int last = -1;
  elrs::UploadResult res;
  bool ok = elrs::upload_firmware(up.data, up.len, s_img.is8285, force, res, err, [&](size_t done, size_t total) {
    int pct = done * 100 / total;
    session::set_pct(pct);
    if (pct / 20 != last / 20) {
      last = pct;
      applog::printf("  %d%%", pct);
    }
  });
  if (!ok) return fail("flash", err);
  applog::printf("Upload took %.1f s", (millis() - t0) / 1000.0f);
  return show_result(res);
}

static bool cmd_force_update(bool confirm) {
  if (!wifi_mgr::on_receiver()) return fail(confirm ? "confirm" : "abort", "not connected to the receiver");
  elrs::UploadResult res;
  String err;
  if (!(confirm ? elrs::confirm_update(res, err) : elrs::abort_update(res, err)))
    return fail(confirm ? "confirm" : "abort", err);
  s_mismatch_pending = false;
  if (!confirm) {
    applog::printf("Update cancelled: %s", res.msg.c_str());
    session::set_stage(session::Stage::Failed, "Cancelled. The receiver keeps its current firmware.");
    return true;
  }
  return show_result(res);
}

// verify: wait for the receiver's Wi-Fi to come back after the reboot and check its version
static bool cmd_verify() {
  if (s_img_version.isEmpty()) return fail("verify", "nothing was flashed in this session");
  wifi_mgr::disconnect();
  applog::printf("Waiting for the receiver's Wi-Fi (up to 3 min; it starts ~60 s after boot)...");
  session::set_stage(session::Stage::Rebooting, "Waiting for the receiver to restart (about a minute)");
  uint32_t t0 = millis();
  s_have_ap = false;
  while (millis() - t0 < 180000 && !jobs::cancel_requested()) {
    std::vector<wifi_mgr::Ap> aps;
    wifi_mgr::scan_elrs(aps);
    for (const auto &ap : aps)
      if (ap.ssid == wifi_mgr::RX_SSID) {
        s_ap = ap;
        s_have_ap = true;
        break;
      }
    if (s_have_ap) break;
    delay(5000);
  }
  if (jobs::cancel_requested()) {
    session::set_stage(session::Stage::Done, "Flashed (not verified)");
    return true;
  }
  if (!s_have_ap) return fail("verify", "receiver Wi-Fi did not come back within 3 minutes");
  applog::printf("Receiver Wi-Fi is back after %lu s", (millis() - t0) / 1000);
  session::set_stage(session::Stage::Verify, "Checking the version");
  if (!cmd_connect() || !cmd_id()) return false;
  if (s_info.version == s_img_version) {
    applog::printf("Verified: now running %s", s_info.version.c_str());
    session::Result res = session::result();
    res.verified = true;
    session::set_result(res);
    session::set_stage(session::Stage::Done, "Now running " + s_info.version);
    return true;
  }
  return fail("verify", "receiver runs " + s_info.version + ", expected " + s_img_version);
}

// go <version> [product-id] [fcc|lbt]: the whole flow for the UI: prepare, back up (preference), upload, then
// wait and verify (preference). Uses the binding choice in the session.
static bool cmd_go(const String &args) {
  if (!s_have_info || !s_have_opts) return fail("go", "read a receiver first");
  const String from = s_info.version;
  if (!cmd_prep(args)) return false;
  if (jobs::cancel_requested()) return fail("go", "stopped");
  const auto prefs = settings::prefs();
  session::set_result({true, from, s_img_version, false});
  if (!cmd_flash(prefs.backup ? "" : "nobackup")) return false;
  if (!prefs.verify) {
    session::set_stage(session::Stage::Done, "Flashed " + s_img_version + ". The receiver is restarting.");
    return true;
  }
  return cmd_verify();
}

// ---- M6: flasher self-update from the SD card ----------------------------------------------------
static constexpr const char *UPDATE_PATH = "/sdcard/elrs/update/flasher.bin";

// The app description of an image file (ESP-IDF puts it right after the first segment header).
static bool image_desc(FILE *f, esp_app_desc_t &d) {
  uint8_t head[sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t)];
  fseek(f, 0, SEEK_SET);
  if (fread(head, 1, sizeof(head), f) != sizeof(head) || head[0] != ESP_IMAGE_HEADER_MAGIC) return false;
  if (fread(&d, 1, sizeof(d), f) != sizeof(d)) return false;
  fseek(f, 0, SEEK_SET);
  return d.magic_word == ESP_APP_DESC_MAGIC_WORD;
}

// update export: copy the running image to the SD card (to install on another flasher, or to test)
// update: install /elrs/update/flasher.bin into the other app slot and restart
static bool cmd_update(const String &sub) {
  const esp_app_desc_t *me = esp_app_get_description();
  if (sub == "export") {
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_image_metadata_t meta = {};
    const esp_partition_pos_t pos = {run->address, run->size};
    if (esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &pos, &meta) != ESP_OK) return fail("update", "cannot read the running image");
    mkdir("/sdcard/elrs", 0775);
    mkdir("/sdcard/elrs/update", 0775);
    FILE *f = fopen(UPDATE_PATH, "wb");
    if (!f) return fail("update", "cannot write the SD card");
    std::vector<uint8_t> buf(16384);
    bool ok = true;
    for (size_t off = 0; ok && off < meta.image_len; off += buf.size()) {
      size_t n = std::min(buf.size(), (size_t)(meta.image_len - off));
      ok = esp_partition_read(run, off, buf.data(), n) == ESP_OK && fwrite(buf.data(), 1, n, f) == n;
    }
    ok = fclose(f) == 0 && ok;
    if (!ok) return fail("update", "export failed");
    char id[9];
    applog::printf("Exported the running flasher (build %s, %u bytes) to %s", build_id(me, id), (unsigned)meta.image_len,
                   UPDATE_PATH + strlen("/sdcard"));
    return true;
  }
  if (sub.length()) return fail("update", "usage: update [export]");

  FILE *f = fopen(UPDATE_PATH, "rb");
  if (!f) return fail("update", String("no update file: put the new firmware at ") + (UPDATE_PATH + strlen("/sdcard")));
  esp_app_desc_t d;
  if (!image_desc(f, d)) {
    fclose(f);
    return fail("update", "not an ESP32 app image");
  }
  if (strncmp(d.project_name, me->project_name, sizeof(d.project_name))) {
    fclose(f);
    return fail("update", String("image is for '") + d.project_name + "', not this flasher");
  }
  fseek(f, 0, SEEK_END);
  size_t size = ftell(f);
  fseek(f, 0, SEEK_SET);
  char id_new[9], id_me[9];
  applog::printf("Installing flasher build %s (running build %s), %u bytes", build_id(&d, id_new), build_id(me, id_me),
                 (unsigned)size);
  session::set_stage(session::Stage::Upload, "Installing the flasher update", 0);
  if (!Update.begin(size)) {
    fclose(f);
    return fail("update", String("cannot start: ") + Update.errorString());
  }
  std::vector<uint8_t> buf(16384);
  size_t done = 0, n;
  while ((n = fread(buf.data(), 1, buf.size(), f)) > 0) {
    if (Update.write(buf.data(), n) != n) break;
    done += n;
    session::set_pct(done * 100 / size);
  }
  fclose(f);
  if (done != size || !Update.end(true)) {  // end() checks the image hash before switching slots
    Update.abort();
    return fail("update", String("install failed: ") + Update.errorString());
  }
  rename(UPDATE_PATH, "/sdcard/elrs/update/flasher.installed.bin");
  applog::printf("Update installed. Restarting...");
  session::set_stage(session::Stage::Done, "Update installed. Restarting");
  delay(1500);
  ESP.restart();
  return true;
}

// sdlog: the last ~1.5 KB of /sdcard/elrs/log.txt (straight to Serial, not back into the log)
// sdlog [bytes]: the end of the SD card log (default 1.5 KB, at most 64 KB)
static bool cmd_sdlog(long want) {
  FILE *f = fopen("/sdcard/elrs/log.txt", "rb");
  if (!f) return fail("sdlog", "no log file yet");
  want = want > 0 ? std::min(want, 65536L) : 1536;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, n > want ? n - want : 0, SEEK_SET);
  Serial.printf("---- /elrs/log.txt (%ld bytes), last %ld ----\n", n, std::min(n, want));
  char buf[512];
  size_t r;
  while ((r = fread(buf, 1, sizeof(buf), f)) > 0) Serial.write((const uint8_t *)buf, r);
  fclose(f);
  Serial.printf("\n---- end ----\n");
  return true;
}

static bool cmd_lib(const String &sub, const String &arg) {
  if (sub == "index") return cmd_lib_list(true);
  if (sub == "list" || sub.isEmpty()) return cmd_lib_list(false);
  if (sub == "get") return cmd_lib_get(arg);
  if (sub == "sync") return cmd_lib_sync(arg == "rc");
  if (sub == "auto") return cmd_lib_auto();
  if (sub == "prune") return cmd_lib_prune(arg == "go");
  if (sub == "reindex") return cmd_lib_index(arg);
  if (sub == "match") return cmd_lib_match(arg);
  if (sub == "remote") return cmd_lib_remote(arg);
  return fail("lib", "usage: lib [list|index|get <v>|sync [rc]|auto|reindex <v>|match [v]|remote <v>]");
}

static void help() {
  applog::printf("Commands: read, scan, connect, id, opts, hw, backup, inspect [path], away [s], disc, info, sdtest, nettest [dBm],");
  applog::printf("  wifi [list|add <ssid>|<pass>|del <n>|join], lib [list|index|get|sync|prune [go]|reindex|match|remote],");
  applog::printf("  uid <phrase>, phrase [list|add <label>|<phrase>|del <n>], binding [keep|none|saved <n>|new <phrase>],");
  applog::printf("  versions [rc] [as <v>], go <version> [product-id] [fcc|lbt], update [export], sdlog [bytes], power, prep <version> [product-id] [fcc|lbt], flash [force] [nobackup], confirm, abort, verify, stop");
}

void run(const char *line) {
  char cmd[24] = "";
  int arg = -1;
  sscanf(line, "%23s %d", cmd, &arg);
  if (!cmd[0]) return;
  const char *rest = line + strspn(line, " ");  // text after the command word
  rest += strcspn(rest, " ");
  rest += strspn(rest, " ");
  // Echo the command, never a password ("wifi add ssid|password")
  // nor a binding phrase ("phrase add label|phrase", "binding new <phrase>", "uid <phrase>")
  const char *bar = strchr(line, '|');
  if ((!strcmp(cmd, "wifi") || !strcmp(cmd, "phrase")) && bar) applog::printf("> %.*s|***", (int)(bar - line), line);
  else if (!strcmp(cmd, "binding") && !strncmp(rest, "new", 3)) applog::printf("> binding new ***");
  else if (!strcmp(cmd, "uid")) applog::printf("> uid ***");
  else applog::printf("> %s", line);
  String sub, sarg;  // "lib get 4.1.0" -> sub "get", sarg "4.1.0"
  {
    String r(rest);
    int sp = r.indexOf(' ');
    sub = sp < 0 ? r : r.substring(0, sp);
    sarg = sp < 0 ? String() : r.substring(sp + 1);
    sarg.trim();
  }
  bool ok = true;
  if (!strcmp(cmd, "help")) help();
  else if (!strcmp(cmd, "scan")) ok = cmd_scan();
  else if (!strcmp(cmd, "connect")) ok = cmd_connect();
  else if (!strcmp(cmd, "id")) ok = cmd_id();
  else if (!strcmp(cmd, "opts")) ok = cmd_opts();
  else if (!strcmp(cmd, "hw")) ok = cmd_hw();
  else if (!strcmp(cmd, "read")) ok = cmd_read(sub == "wait");
  else if (!strcmp(cmd, "backup")) ok = cmd_backup();
  else if (!strcmp(cmd, "inspect")) ok = cmd_inspect(rest);
  else if (!strcmp(cmd, "wifi")) ok = cmd_wifi(sub, sarg);
  else if (!strcmp(cmd, "lib")) ok = cmd_lib(sub, sarg);
  else if (!strcmp(cmd, "away")) ok = cmd_away(arg > 0 ? arg : 20);
  else if (!strcmp(cmd, "disc")) {
    wifi_mgr::disconnect();
    s_have_info = s_have_opts = false;
    s_bind = elrs::BindInfo();
  } else if (!strcmp(cmd, "info")) ok = cmd_info();
  else if (!strcmp(cmd, "sdtest")) ok = cmd_sdtest();
  else if (!strcmp(cmd, "nettest")) ok = cmd_nettest(arg);
  else if (!strcmp(cmd, "uid")) ok = cmd_uid(rest);
  else if (!strcmp(cmd, "phrase")) ok = cmd_phrase(sub, sarg);
  else if (!strcmp(cmd, "binding")) ok = cmd_binding(sub, sarg);
  else if (!strcmp(cmd, "versions")) ok = cmd_versions(rest);
  else if (!strcmp(cmd, "prep")) ok = cmd_prep(rest);
  else if (!strcmp(cmd, "flash")) ok = cmd_flash(rest);
  else if (!strcmp(cmd, "confirm")) {
    ok = cmd_force_update(true);
    if (ok && sub == "verify") ok = cmd_verify();
  }
  else if (!strcmp(cmd, "abort")) ok = cmd_force_update(false);
  else if (!strcmp(cmd, "verify")) ok = cmd_verify();
  else if (!strcmp(cmd, "go")) ok = cmd_go(rest);
  else if (!strcmp(cmd, "update")) ok = cmd_update(sub);
  else if (!strcmp(cmd, "sdlog")) ok = cmd_sdlog(arg);
  else {
    applog::printf("Unknown command '%s'", cmd);
    help();
    ok = false;
  }
  if (!jobs::in_background()) s_last_ok = ok;
}

}  // namespace commands
