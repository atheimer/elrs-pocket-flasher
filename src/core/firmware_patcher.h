#pragma once
#include <Arduino.h>

// Turns a generic ELRS release firmware.bin into the image for one receiver, the way the release's
// own configurator does (UnifiedConfiguration.appendToFirmware + binary_configurator.patch_unified,
// identical from 3.3.1 to 4.1.0 for receivers; PLAN.md §1.4). Gzip for ESP8285 targets.
namespace patcher {

// binary_configurator.generateUID: 4-6 comma-separated bytes are used literally (zero-padded at the
// front), anything else is md5('-DMY_BINDING_PHRASE="<phrase>"')[0:6].
void phrase_uid(const String &phrase, uint8_t uid[6]);

// Options field for the new image: the RX's current options (raw /options.json) without
// "customised", with a new flash-discriminator, and the UID handled per `uid`:
// Keep = as the receiver has it, Set = `value`, Clear = no UID (traditional binding).
// Encoded like Python's json, and must fit the 512-byte field.
enum class UidMode { Keep, Set, Clear };
bool make_options(const String &rx_options_raw, UidMode uid, const uint8_t *value, uint32_t discriminator,
                  String &out, String &err);

struct Parts {
  const uint8_t *fw = nullptr;  // release firmware.bin
  size_t fw_len = 0;
  String product_name, lua_name;
  String options;            // options JSON text (from make_options)
  String layout;             // hardware layout file text, "" for none (2048 zero bytes)
  String overlay;            // targets.json "overlay" object text, or ""
  const uint8_t *logo = nullptr;
  size_t logo_len = 0;
  String prior_target_name;  // "" for none
};

struct Image {
  uint8_t *data = nullptr;  // PSRAM
  size_t len = 0;
  size_t trailer_at = 0;    // where product_name starts
  bool is8285 = false;
  void release();
};

bool build(const Parts &p, Image &out, String &err);

// gzip (RFC 1952) with the ROM's deflate. Checked by inflating it again before returning.
bool gzip(const uint8_t *in, size_t len, Image &out, String &err);

// Does the image carry "\xBE\xEF\xCA\xFE" + target + NUL (its own target name, or a prior-target marker)?
// This is what the receiver looks for before it accepts an upload without "force".
bool has_target(const uint8_t *img, size_t len, const String &target);

}  // namespace patcher
