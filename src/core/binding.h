#pragma once
#include <Arduino.h>
#include <vector>
#include "core/elrs_device.h"
#include "core/firmware_patcher.h"
#include "core/settings.h"

// Binding phrase confirmation (PLAN.md §2.5). The receiver only holds a 6-byte UID, so "which phrase is
// it bound with" means comparing UIDs with the saved phrases.
//
// How a receiver applies the options UID after a flash (ELRS RxConfig::CheckUpdateFlashedUid, 3.x/4.x):
//   - no UID in the image: its bound UID is left alone, so a traditional bind survives;
//   - a UID with a new flash-discriminator: that UID replaces the bound one on the first boot.
// So "keep" never puts a different UID into the image than the one the receiver uses now.

namespace binding {

enum class Status {
  Saved,     // bound with the UID of one of the saved phrases
  Unknown,   // bound with a UID that matches none of them
  NotBound,  // not bound: it starts in bind mode
};

struct Report {
  Status status = Status::NotBound;
  int saved = -1;                // index into the phrase list when status == Saved
  bool flashed = false;          // the firmware options carry a UID (a phrase was flashed)
  uint8_t flashed_uid[6] = {};
  bool live = false;             // the in-use UID was read from /config
  bool bound = false;
  uint8_t uid[6] = {};           // the UID in use (or the flashed one when /config gave none)
  String uidtype;                // receiver's own word for its bind state, "" if not reported
  bool overridden = false;       // in use differs from flashed (traditional rebind, loan, web UI)
  String uid_str() const;
  String line;                   // one-line summary for the screen
};

Report assess(const elrs::Options &opts, const elrs::BindInfo *bind, const std::vector<settings::Phrase> &phrases);

enum class Choice {
  Keep,   // what the receiver uses now
  Saved,  // a saved phrase
  New,    // a phrase typed in now
  None,   // no phrase: traditional binding (only when the receiver has no flashed phrase)
};

struct Selection {
  Choice choice = Choice::Keep;
  int saved = -1;  // with Saved
  String phrase;   // with New
};

bool allowed(Choice c, const Report &r);

// The options UID for the image. `what` describes the outcome for the confirm screen (never contains
// the phrase itself, only its label and UID).
bool resolve(const Selection &sel, const Report &r, const std::vector<settings::Phrase> &phrases,
             patcher::UidMode &mode, uint8_t uid[6], String &what, String &err);

String uid_text(const uint8_t u[6]);

}  // namespace binding
