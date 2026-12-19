#pragma once
#include <Arduino.h>
#include <vector>
#include "core/binding.h"
#include "core/elrs_device.h"
#include "core/version_picker.h"

// State shared between the jobs task (which does the work) and the UI loop (which shows it).
// Every accessor copies under a lock; LVGL is only ever touched by the UI loop.

namespace session {

enum class Stage {
  Idle,
  Waiting,     // scanning for the receiver's access point
  Connecting,
  Reading,
  Backup,
  Download,    // reading the release from the internet
  Prepare,     // building the image
  Upload,
  Mismatch,    // uploaded, receiver asks for confirmation (target mismatch)
  Rebooting,   // flashed; waiting for its Wi-Fi to come back
  Verify,
  Done,        // flow finished OK (detail says what)
  Failed,      // detail holds the error
  Choose,      // several products fit the receiver: the UI asks which one (choices())
};
const char *stage_name(Stage s);

struct Progress {
  Stage stage = Stage::Idle;
  int pct = -1;   // -1 = no percentage
  String detail;
};

struct Receiver {
  bool valid = false;
  elrs::DeviceInfo info;
  int rssi = 0;
  bool home_wifi = false;           // receiver has a home network configured
  binding::Report bind;             // assessed against the saved phrases at read time
  bool lbt = false;                 // receiver's domain is an LBT one
};

struct Versions {
  bool valid = false;
  String product;                   // product name, "" if not identified
  std::vector<picker::Entry> list;  // newest first
};

struct Result {                     // last flash
  bool valid = false;
  String from, to;
  bool verified = false;
};

void begin();
uint32_t version();  // changes whenever anything below changes

void set_stage(Stage s, const String &detail = String(), int pct = -1);
void set_pct(int pct);
Progress progress();

void set_receiver(const Receiver &r);
void clear_receiver();
Receiver receiver();

void set_versions(const Versions &v);
Versions versions();

// Products that fit the receiver when its name alone does not say which one it is (stage Choose).
struct Choice {
  String id, name;
  bool pins_match = false;  // its pin layout matches the receiver's hardware.json
};
struct Choices {
  String version;
  bool lbt = false;
  std::vector<Choice> list;  // pin matches first
};
void set_choices(const Choices &c);
Choices choices();

void set_result(const Result &r);
Result result();

// One line about the firmware library for the home screen ("Downloading 4.0.1 (3 of 12) 40%").
void set_library(const String &text);
String library();

// The binding choice for the next image. Set by the UI (or 'binding' on the console), read by 'prep'.
void set_binding(const binding::Selection &s);
binding::Selection binding_choice();

}  // namespace session
