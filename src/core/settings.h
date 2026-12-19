#pragma once
#include <Arduino.h>
#include <vector>

// Persistent settings in NVS (survive SD swaps and reflashing). Passwords are never logged.

namespace settings {

struct WifiNet {
  String ssid, pass;
};

static constexpr size_t WIFI_MAX = 5;

void begin();
std::vector<WifiNet> wifi_list();
bool wifi_add(const String &ssid, const String &pass);  // replaces an entry with the same SSID
bool wifi_remove(size_t index);

// Binding phrases (PLAN.md §2.5). A phrase lets anyone bind to the receiver: never log it.
struct Phrase {
  String label, phrase;
};

static constexpr size_t PHRASE_MAX = 10;
static constexpr size_t PHRASE_LEN_MAX = 128, LABEL_LEN_MAX = 32;

std::vector<Phrase> phrase_list();
bool phrase_add(const String &label, const String &phrase);  // replaces an entry with the same phrase
bool phrase_remove(size_t index);

// Preferences (PLAN.md §2.7)
struct Prefs {
  bool prereleases = false;  // show all release candidates in the version list
  bool backup = true;        // back up the receiver before flashing
  bool verify = true;        // wait for the receiver after flashing and check its version
  uint8_t brightness = 70;   // screen %, when in use
};
Prefs prefs();
bool set_prefs(const Prefs &p);
uint32_t prefs_version();  // changes on every set_prefs (cheap "did they change" check)

}  // namespace settings
