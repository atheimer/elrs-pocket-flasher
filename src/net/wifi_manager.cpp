#include "net/wifi_manager.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <time.h>
#include <algorithm>
#include "app/log.h"

namespace wifi_mgr {

enum class Kind { None, Receiver, Internet };
static volatile Kind s_kind = Kind::None;
static volatile bool s_connecting;
static String s_ssid;  // network we are joined to (or joining)
static volatile uint8_t s_last_reason;  // last STA disconnect reason (wifi_err_reason_t)
static volatile uint32_t s_disconnects;

static const char *auth_name(wifi_auth_mode_t m) {
  switch (m) {
    case WIFI_AUTH_OPEN: return "open";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    default: return "other";
  }
}

String Ap::bssid_str() const {
  char b[18];
  snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", bssid[0], bssid[1], bssid[2], bssid[3], bssid[4],
           bssid[5]);
  return b;
}

void begin() {
  WiFi.persistent(false);  // never write receiver credentials to NVS
  WiFi.mode(WIFI_STA);
  WiFi.setHostname("elrs-flasher");
  WiFi.setAutoReconnect(false);  // we decide when to rejoin (network hop)
  WiFi.setSleep(false);          // full throughput for uploads
  // Core 3 refuses anything below WPA2 by default. An ESP8266/8285 receiver's AP may advertise
  // WPA/WPA2 mixed mode, and its password is public anyway.
  WiFi.setMinSecurity(WIFI_AUTH_WPA_PSK);
  WiFi.onEvent(
      [](arduino_event_id_t, arduino_event_info_t info) {
        s_last_reason = info.wifi_sta_disconnected.reason;
        s_disconnects = s_disconnects + 1;
      },
      ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}

bool radio_on();
int scan_elrs(std::vector<Ap> &out, bool quiet) {
  out.clear();
  radio_on();
  uint32_t t0 = millis();
  int n = WiFi.scanNetworks(false /*async*/, false /*hidden*/, false /*passive*/, 300 /*ms per channel*/);
  if (n < 0) {
    applog::printf("Wi-Fi scan failed (%d)", n);
    return 0;
  }
  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    if (ssid != RX_SSID && ssid != TX_SSID) continue;
    Ap ap;
    ap.ssid = ssid;
    ap.rssi = WiFi.RSSI(i);
    ap.channel = WiFi.channel(i);
    ap.auth = auth_name(WiFi.encryptionType(i));
    memcpy(ap.bssid, WiFi.BSSID(i), 6);
    out.push_back(ap);
  }
  WiFi.scanDelete();
  std::sort(out.begin(), out.end(), [](const Ap &a, const Ap &b) { return a.rssi > b.rssi; });
  if (!quiet || !out.empty())
    applog::printf("Scan: %d networks, %u ExpressLRS (%lu ms)", n, (unsigned)out.size(), millis() - t0);
  return out.size();
}

enum class JoinMode { Low, VeryLow, Normal, GN };
static const char *join_mode_name(JoinMode m) {
  switch (m) {
    case JoinMode::Low: return "g/n, 8.5 dBm";
    case JoinMode::VeryLow: return "g/n, 2 dBm";
    case JoinMode::Normal: return "b/g/n, 19.5 dBm";
    default: return "g/n, 19.5 dBm";
  }
}

// Measured 2026-12-18 with a RadioMaster ER6 (ESP32 RX) next to the panel: full power fails with
// reason 2 AUTH_EXPIRE (the receiver is desensed at close range), 8.5 dBm joins. So low power goes
// first. The 802.11g/n-only setting also suits ESP8285 receivers, whose AP is 11n-only (ELRS
// devWIFI.cpp: setPhyMode(WIFI_PHY_MODE_11N)) and may ignore 11b-rate auth frames.
static void apply_join_mode(JoinMode m) {
  const uint8_t proto = m == JoinMode::Normal ? (WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N)
                                              : (WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
  esp_wifi_set_protocol(WIFI_IF_STA, proto);
  WiFi.setTxPower(m == JoinMode::Low       ? WIFI_POWER_8_5dBm
                  : m == JoinMode::VeryLow ? WIFI_POWER_2dBm
                                           : WIFI_POWER_19_5dBm);
}

static bool try_join(const Ap &ap, JoinMode mode, uint32_t timeout_ms) {
  apply_join_mode(mode);
  s_disconnects = 0;
  s_last_reason = 0;
  uint32_t t0 = millis();
  WiFi.begin(ap.ssid.c_str(), ELRS_AP_PASS, ap.channel, ap.bssid, true);
  // The driver retries by itself; two failed rounds in this mode is enough to move on
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeout_ms && s_disconnects < 2) delay(50);
  if (WiFi.status() == WL_CONNECTED) {
    applog::printf("Joined in %lu ms (%s), IP %s", millis() - t0, join_mode_name(mode),
                   WiFi.localIP().toString().c_str());
    return true;
  }
  const uint8_t r = s_last_reason;
  applog::printf("  no join (%s): reason %u %s, %lu ms", join_mode_name(mode), r,
                 r ? WiFi.disconnectReasonName((wifi_err_reason_t)r) : "timeout", millis() - t0);
  WiFi.disconnect(false, false);
  delay(150);
  return false;
}

bool connect(const Ap &ap, uint32_t timeout_ms) {
  radio_on();
  disconnect();
  s_kind = Kind::None;
  s_connecting = true;
  s_ssid = ap.ssid;
  applog::printf("Joining '%s' ch %ld (%ld dBm, %s)...", ap.ssid.c_str(), (long)ap.channel, (long)ap.rssi,
                 ap.auth.c_str());
  // Locked to the scanned AP (the strongest when several receivers share the name). The mode that
  // worked last goes first; two passes over all modes.
  static JoinMode s_good = JoinMode::Low;
  const JoinMode order[] = {JoinMode::Low, JoinMode::VeryLow, JoinMode::Normal, JoinMode::GN};
  uint32_t t0 = millis();
  bool ok = try_join(ap, s_good, timeout_ms);
  for (int pass = 0; pass < 2 && !ok; pass++) {
    for (JoinMode m : order) {
      if (pass == 0 && m == s_good) continue;
      if ((ok = try_join(ap, m, timeout_ms))) {
        s_good = m;
        break;
      }
    }
  }
  s_connecting = false;
  if (!ok) applog::printf("Could not join after %lu ms", millis() - t0);
  else {
    WiFi.setTxPower(WIFI_POWER_8_5dBm);  // stay gentle for the HTTP traffic too
    s_kind = Kind::Receiver;
  }
  return ok;
}

bool join_internet(const std::vector<settings::WifiNet> &nets) {
  if (on_internet()) return true;
  radio_on();
  if (nets.empty()) {
    applog::printf("No saved Wi-Fi networks. Add one: wifi add <ssid>|<password>");
    return false;
  }
  disconnect();
  int n = WiFi.scanNetworks(false, false, false, 300);
  // Pick the strongest access point of any saved network, and join that exact BSSID: with a mesh or
  // multi-AP network the driver's own choice is the first AP its fast scan hears, often a far one.
  int best = -1, matches = 0;
  int32_t best_rssi = -1000, best_channel = 0;
  uint8_t best_bssid[6] = {};
  String best_ssid;
  for (int i = 0; i < n; i++)
    for (size_t k = 0; k < nets.size(); k++)
      if (WiFi.SSID(i).equalsIgnoreCase(nets[k].ssid)) {
        matches++;
        if (WiFi.RSSI(i) > best_rssi) {
          best = k;
          best_rssi = WiFi.RSSI(i);
          best_channel = WiFi.channel(i);
          memcpy(best_bssid, WiFi.BSSID(i), 6);
          best_ssid = WiFi.SSID(i);
        }
      }
  WiFi.scanDelete();
  if (best < 0) {
    applog::printf("None of the %u saved networks is in range (%d networks seen)", (unsigned)nets.size(), n);
    return false;
  }
  if (best_ssid != nets[best].ssid)
    applog::printf("Note: saved as '%s', network is '%s'", nets[best].ssid.c_str(), best_ssid.c_str());

  // This board's radio gets worse as TX power rises: at -63 dBm from the AP, a 1 MB HTTPS read ran at
  // 178 KB/s at 8 dBm, 121 at 11, 61 at 13, 30 at 15, and failed at 19 (AUTH_EXPIRE / TCP connect
  // failures). 2-8 dBm are all ~160-180 KB/s (the core's 5.7 KB TCP window is the ceiling there).
  // So start at 8.5 dBm; the power that worked is remembered.
  static const wifi_power_t powers[] = {WIFI_POWER_8_5dBm, WIFI_POWER_13dBm, WIFI_POWER_5dBm, WIFI_POWER_17dBm};
  static const char *power_names[] = {"8.5", "13", "5", "17"};
  static int s_good_power = 0;
  s_connecting = true;
  s_ssid = best_ssid;
  applog::printf("Joining '%s' AP %02X:%02X:%02X:%02X:%02X:%02X ch %ld (%ld dBm, %d APs seen)...", best_ssid.c_str(),
                 best_bssid[0], best_bssid[1], best_bssid[2], best_bssid[3], best_bssid[4], best_bssid[5],
                 (long)best_channel, (long)best_rssi, matches);
  uint32_t t_all = millis(), t0 = 0;
  bool joined = false;
  for (int k = 0; k < 4 && !joined; k++) {
    const int i = (s_good_power + k) % 4;
    esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
    WiFi.setTxPower(powers[i]);
    s_disconnects = 0;
    s_last_reason = 0;
    t0 = millis();
    WiFi.begin(best_ssid.c_str(), nets[best].pass.c_str(), best_channel, best_bssid);
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 12000 && s_disconnects < 2) delay(50);
    if (WiFi.status() == WL_CONNECTED) {
      joined = true;
      s_good_power = i;
      applog::printf("Joined at %s dBm TX in %lu ms", power_names[i], millis() - t0);
    } else {
      const uint8_t r = s_last_reason;
      applog::printf("  no join at %s dBm: reason %u %s", power_names[i], r,
                     r ? WiFi.disconnectReasonName((wifi_err_reason_t)r) : "timeout");
      WiFi.disconnect(false, false);
      delay(150);
    }
  }
  s_connecting = false;
  if (!joined) {
    applog::printf("Could not join '%s' (%lu ms). Wrong password?", best_ssid.c_str(), millis() - t_all);
    return false;
  }
  s_kind = Kind::Internet;
  applog::printf("Online in %lu ms, IP %s", millis() - t_all, WiFi.localIP().toString().c_str());

  configTime(0, 0, "pool.ntp.org", "time.google.com");
  uint32_t t1 = millis();
  while (time(nullptr) < 1700000000 && millis() - t1 < 6000) delay(100);
  time_t now = time(nullptr);
  if (now > 1700000000) {
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S UTC", gmtime(&now));
    applog::printf("Clock set: %s", ts);
  } else {
    applog::printf("Note: NTP time not received yet");
  }
  return true;
}

bool radio_is_on() { return WiFi.getMode() != WIFI_OFF; }

bool radio_on() {
  if (radio_is_on()) return true;
  if (!WiFi.mode(WIFI_STA)) return false;
  WiFi.setSleep(false);
  WiFi.setMinSecurity(WIFI_AUTH_WPA_PSK);
  applog::printf("Wi-Fi radio on");
  return true;
}

void radio_off() {
  if (!radio_is_on()) return;
  disconnect();
  s_kind = Kind::None;
  WiFi.mode(WIFI_OFF);
  applog::printf("Wi-Fi radio off");
}

void set_power_save(bool on) {
  if (radio_is_on()) WiFi.setSleep(on ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
}

void disconnect() {
  if (WiFi.status() == WL_CONNECTED) applog::printf("Leaving '%s'", s_ssid.c_str());
  s_kind = Kind::None;
  WiFi.disconnect(false /*wifi stays on*/, false /*keep no config anyway*/);
  uint32_t t0 = millis();
  while (WiFi.status() == WL_CONNECTED && millis() - t0 < 2000) delay(20);
}

bool connected() { return WiFi.status() == WL_CONNECTED; }
bool on_receiver() { return connected() && s_kind == Kind::Receiver; }
bool on_internet() { return connected() && s_kind == Kind::Internet; }

String status_line() {
  if (s_connecting) return "Wi-Fi: joining " + s_ssid + "...";
  if (WiFi.status() == WL_CONNECTED)
    return "Wi-Fi: " + s_ssid + "  " + String(WiFi.RSSI()) + " dBm  " + WiFi.localIP().toString();
  return "Wi-Fi: not connected";
}

}  // namespace wifi_mgr
