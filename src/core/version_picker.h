#pragma once
#include <Arduino.h>
#include <functional>
#include <vector>
#include "core/release_index.h"

// The version list for one receiver (PLAN.md §2.4):
//   - up to 5 stable versions below the current one, the current one, and every newer stable version;
//   - release candidates only when newer than the latest stable (newest RC per version), or all of them
//     in that range with show_prereleases;
//   - versions below the product's min_version, or whose catalog lacks the product, are dropped;
//   - a current version that is not in the index (custom/dev build) is placed by its numeric part.

namespace picker {

enum class Has { Yes, No, Unknown };

struct Entry {
  String version;
  bool rc = false;
  bool current = false, custom = false;  // custom: the receiver's own build, not a release
  bool latest = false;                   // newest stable release
  bool recommended = false;              // newest stable release in the receiver's major version
  bool other_major = false;              // 3.x <-> 4.x: the transmitter must change too
  bool stored = false;                   // zip in the SD library (else the network hop)
  Has product = Has::Unknown;            // product in that release's catalog (Unknown = not stored)
};

struct Input {
  const std::vector<releases::Release> *releases = nullptr;  // newest first, as releases:: returns them
  String current;       // the receiver's version
  String min_version;   // the product's, "" if unknown
  bool show_prereleases = false;
  std::function<bool(const String &)> stored;      // zip complete on SD
  std::function<Has(const String &)> has_product;  // from the stored catalog
};

static constexpr int BELOW = 5;

std::vector<Entry> build(const Input &in);  // newest first

int major_of(const String &version);

// "3.5.3 -> 4.1.0" warnings for the confirm screen, "" when none
String warning(const Entry &e, const String &current);

}  // namespace picker
