#pragma once
#include <Arduino.h>
#include <vector>
#include "core/settings.h"

// Owns the ESP32-S3's single Wi-Fi station. M1: receiver access points only.
// Blocking calls: run them from the jobs task, never from the UI loop.

namespace wifi_mgr {

static constexpr const char *RX_SSID = "ExpressLRS RX";
static constexpr const char *TX_SSID = "ExpressLRS TX";
static constexpr const char *ELRS_AP_PASS = "expresslrs";

struct Ap {
  String ssid;
  int32_t rssi = 0;
  int32_t channel = 0;
  String auth;  // "WPA2", "WPA/WPA2", ...
  uint8_t bssid[6] = {};
  String bssid_str() const;
};

void begin();
// Scan for ExpressLRS access points (RX and TX), strongest first. Returns the count.
int scan_elrs(std::vector<Ap> &out, bool quiet = false);  // quiet: no log line
bool connect(const Ap &ap, uint32_t timeout_ms = 8000);  // per join attempt
// Join the strongest visible saved network (SSID match ignores case), full power, then set the
// clock over NTP. Returns true if already on the internet.
bool join_internet(const std::vector<settings::WifiNet> &nets);
void disconnect();
// Power: radio_off() stops Wi-Fi completely (the biggest idle saving); scan/connect/join turn it back
// on by themselves. Power save (modem sleep) only applies while connected; off by default for speed.
void radio_off();
bool radio_on();
bool radio_is_on();
void set_power_save(bool on);
bool connected();     // joined to anything
bool on_receiver();   // joined to an ExpressLRS AP
bool on_internet();   // joined to a saved home/hotspot network
String status_line();  // short text for the UI, safe from any task

}  // namespace wifi_mgr
