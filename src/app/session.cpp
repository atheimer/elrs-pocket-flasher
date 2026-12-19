#include "app/session.h"
#include <mutex>

namespace session {

static std::mutex s_mu;
static volatile uint32_t s_version = 1;
static Progress s_progress;
static Receiver s_receiver;
static Versions s_versions;
static Choices s_choices;
static Result s_result;
static binding::Selection s_binding;

#define LOCK std::lock_guard<std::mutex> lock(s_mu)

const char *stage_name(Stage s) {
  switch (s) {
    case Stage::Idle: return "Idle";
    case Stage::Waiting: return "Looking for the receiver";
    case Stage::Connecting: return "Connecting";
    case Stage::Reading: return "Reading the receiver";
    case Stage::Backup: return "Backing up";
    case Stage::Download: return "Downloading";
    case Stage::Prepare: return "Preparing the image";
    case Stage::Upload: return "Uploading";
    case Stage::Mismatch: return "Receiver asks to confirm";
    case Stage::Rebooting: return "Receiver restarting";
    case Stage::Verify: return "Verifying";
    case Stage::Done: return "Done";
    case Stage::Failed: return "Failed";
    case Stage::Choose: return "Which receiver is this?";
  }
  return "?";
}

void begin() {}
uint32_t version() { return s_version; }

void set_stage(Stage s, const String &detail, int pct) {
  LOCK;
  s_progress.stage = s;
  s_progress.detail = detail;
  s_progress.pct = pct;
  s_version++;
}

void set_pct(int pct) {
  LOCK;
  if (s_progress.pct == pct) return;
  s_progress.pct = pct;
  s_version++;
}

Progress progress() {
  LOCK;
  return s_progress;
}

void set_receiver(const Receiver &r) {
  LOCK;
  s_receiver = r;
  s_version++;
}

void clear_receiver() {
  LOCK;
  s_receiver = Receiver();
  s_versions = Versions();
  s_version++;
}

Receiver receiver() {
  LOCK;
  return s_receiver;
}

void set_choices(const Choices &c) {
  LOCK;
  s_choices = c;
  s_version++;
}

Choices choices() {
  LOCK;
  return s_choices;
}

void set_versions(const Versions &v) {
  LOCK;
  s_versions = v;
  s_version++;
}

Versions versions() {
  LOCK;
  return s_versions;
}

void set_result(const Result &r) {
  LOCK;
  s_result = r;
  s_version++;
}

Result result() {
  LOCK;
  return s_result;
}

static String s_library;

void set_library(const String &text) {
  LOCK;
  if (s_library == text) return;
  s_library = text;
  s_version++;
}

String library() {
  LOCK;
  return s_library;
}

void set_binding(const binding::Selection &s) {
  LOCK;
  s_binding = s;
  s_version++;
}

binding::Selection binding_choice() {
  LOCK;
  return s_binding;
}

}  // namespace session
