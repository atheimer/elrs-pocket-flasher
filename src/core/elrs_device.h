#pragma once
#include <Arduino.h>
#include <functional>

// HTTP client for an ExpressLRS receiver's web UI at 10.0.0.1 (see PLAN.md §1.2).

namespace elrs {

static constexpr const char *DEVICE_IP = "10.0.0.1";

struct DeviceInfo {
  int api = 0;  // 3 = identified via /target (3.x), 4 = via /config settings (4.x)
  String product_name, lua_name;
  String target;  // as reported, e.g. "UNIFIED_ESP8285_2400_RX" (upper case, no _VIA_ suffix)
  String version, git_commit, module_type, radio_type;
  String reg_domain_low, reg_domain_high;  // e.g. "FCC915", "ISM2G4", "CE_LBT"
  String uidtype;                          // 4.x only
  bool hardware_undefined = false, custom_hardware = false;
};

struct Options {
  String raw;  // exactly as served; contains the home Wi-Fi password: never log it unmasked
  bool has_uid = false;
  uint8_t uid[6] = {};
  int domain = -1;
  String wifi_ssid;
  bool has_wifi_password = false;
  uint32_t flash_discriminator = 0;
  String uid_str() const;  // "12:34:56:78:9A:BC" or "none"
  String masked() const;   // raw with wifi-password replaced by "***"
};

// The UID the receiver is using right now, from GET /config (config.uid, and the bind state in
// config.uidtype on 3.x or settings.uidtype on 4.x). This can differ from the flashed UID in
// /options.json: a traditional bind, a loan or a web-UI phrase replace it at runtime.
struct BindInfo {
  bool known = false;  // /config answered with a UID
  bool bound = false;  // ELRS OtaUidIsBound(): any of UID bytes 2..5 non-zero
  uint8_t uid[6] = {};
  String uidtype;      // "Bound", "Not Bound", "Volatile", "Loaned", or "" (not reported)
  String uid_str() const;
};

bool identify(DeviceInfo &info, String &err);
bool get_bind(BindInfo &bind, String &err);
bool get_options(Options &opt, String &err);
bool get_hardware(String &raw, String &err);

// Download /firmware.bin (running image + options/layout trailer) to path_out on the SD card.
using Progress = std::function<void(size_t done, size_t total)>;
bool backup_firmware(const DeviceInfo &info, const Options *opt, String &path_out, String &err,
                     Progress progress = nullptr);

// Result of POST /update or GET /forceupdate: the receiver answers {"status": ..., "msg": ...}.
struct UploadResult {
  String status;  // "ok", "mismatch", "error", or "" when no answer was received
  String msg;     // receiver's message, HTML tags turned into plain text
};

// Upload an image as the ELRS configurator does (multipart field "data", X-FileSize header, an
// optional "force" field before the file). On "ok" the receiver reboots about 200 ms later.
// On "mismatch" the update stays open: confirm_update() commits it, abort_update() drops it.
bool upload_firmware(const uint8_t *data, size_t len, bool gz, bool force, UploadResult &res, String &err,
                     Progress progress = nullptr);
bool confirm_update(UploadResult &res, String &err);
bool abort_update(UploadResult &res, String &err);

}  // namespace elrs
