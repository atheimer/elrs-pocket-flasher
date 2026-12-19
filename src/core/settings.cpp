#include "core/settings.h"
#include <Preferences.h>
#include <ArduinoJson.h>

namespace settings {

static Preferences s_prefs;

void begin() { s_prefs.begin("flasher", false); }

std::vector<WifiNet> wifi_list() {
  std::vector<WifiNet> out;
  JsonDocument doc;
  if (!s_prefs.isKey("wifi") || deserializeJson(doc, s_prefs.getString("wifi", "[]"))) return out;
  for (JsonObjectConst o : doc.as<JsonArrayConst>()) out.push_back({o["ssid"] | "", o["pass"] | ""});
  return out;
}

static bool save(const std::vector<WifiNet> &list) {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (const auto &n : list) {
    JsonObject o = arr.add<JsonObject>();
    o["ssid"] = n.ssid;
    o["pass"] = n.pass;
  }
  String s;
  serializeJson(doc, s);
  return s_prefs.putString("wifi", s) == s.length();
}

bool wifi_add(const String &ssid, const String &pass) {
  if (ssid.isEmpty() || ssid.length() > 32 || pass.length() > 64) return false;
  auto list = wifi_list();
  for (auto it = list.begin(); it != list.end(); ++it)
    if (it->ssid == ssid) {
      list.erase(it);
      break;
    }
  list.insert(list.begin(), {ssid, pass});  // newest first
  if (list.size() > WIFI_MAX) list.resize(WIFI_MAX);
  return save(list);
}

bool wifi_remove(size_t index) {
  auto list = wifi_list();
  if (index >= list.size()) return false;
  list.erase(list.begin() + index);
  return save(list);
}

std::vector<Phrase> phrase_list() {
  std::vector<Phrase> out;
  JsonDocument doc;
  if (!s_prefs.isKey("phrases") || deserializeJson(doc, s_prefs.getString("phrases", "[]"))) return out;
  for (JsonObjectConst o : doc.as<JsonArrayConst>()) out.push_back({o["label"] | "", o["phrase"] | ""});
  return out;
}

static bool save_phrases(const std::vector<Phrase> &list) {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (const auto &p : list) {
    JsonObject o = arr.add<JsonObject>();
    o["label"] = p.label;
    o["phrase"] = p.phrase;
  }
  String s;
  serializeJson(doc, s);
  return s_prefs.putString("phrases", s) == s.length();
}

bool phrase_add(const String &label, const String &phrase) {
  if (phrase.isEmpty() || phrase.length() > PHRASE_LEN_MAX || label.length() > LABEL_LEN_MAX) return false;
  auto list = phrase_list();
  for (auto it = list.begin(); it != list.end(); ++it)
    if (it->phrase == phrase) {
      list.erase(it);
      break;
    }
  if (list.size() >= PHRASE_MAX) return false;
  list.push_back({label, phrase});
  return save_phrases(list);
}

bool phrase_remove(size_t index) {
  auto list = phrase_list();
  if (index >= list.size()) return false;
  list.erase(list.begin() + index);
  return save_phrases(list);
}

Prefs prefs() {
  Prefs p;
  p.prereleases = s_prefs.getBool("p_rc", p.prereleases);
  p.backup = s_prefs.getBool("p_backup", p.backup);
  p.verify = s_prefs.getBool("p_verify", p.verify);
  p.brightness = s_prefs.getUChar("p_bright", p.brightness);
  return p;
}

static uint32_t s_prefs_version;
uint32_t prefs_version() { return s_prefs_version; }

bool set_prefs(const Prefs &p) {
  s_prefs_version++;
  return s_prefs.putBool("p_rc", p.prereleases) && s_prefs.putBool("p_backup", p.backup) &&
         s_prefs.putBool("p_verify", p.verify) && s_prefs.putUChar("p_bright", p.brightness);
}

}  // namespace settings
