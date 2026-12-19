#include "core/version_picker.h"
#include <algorithm>

namespace picker {

int major_of(const String &version) {
  int m = 0;
  sscanf(version.c_str(), "%d", &m);
  return m;
}

static String base_of(const String &v) {  // "4.2.0-RC1" -> "4.2.0"
  int dash = v.indexOf('-');
  return dash < 0 ? v : v.substring(0, dash);
}

std::vector<Entry> build(const Input &in) {
  std::vector<Entry> out;
  if (!in.releases) return out;
  const auto &rels = *in.releases;
  const String &cur = in.current;
  const releases::Release *cur_rel = releases::find(rels, cur);

  String latest;
  for (const auto &r : rels)
    if (!r.rc) {
      latest = r.version;
      break;
    }

  auto make = [&](const String &v, bool rc) {
    Entry e;
    e.version = v;
    e.rc = rc;
    e.stored = in.stored && in.stored(v);
    e.product = in.has_product ? in.has_product(v) : Has::Unknown;
    return e;
  };

  // Stable releases: the 5 below the current one and everything above it
  int below = 0;
  String lowest = cur;
  for (const auto &r : rels) {  // newest first
    if (r.rc || r.version == cur) continue;
    int c = releases::compare(r.version, cur);
    if (c < 0 && below >= BELOW) continue;
    if (c < 0) {
      below++;
      lowest = r.version;
    }
    out.push_back(make(r.version, false));
  }

  // Release candidates. Default: only those newer than the latest stable, newest RC per version.
  // With show_prereleases: every RC from the lowest shown version up, unless its release is out.
  std::vector<String> rc_bases;
  for (const auto &r : rels) {
    if (!r.rc || r.version == cur) continue;
    const String base = base_of(r.version);
    if (in.show_prereleases) {
      if (releases::compare(r.version, lowest) < 0) continue;
      if (releases::find(rels, base)) continue;  // superseded by its release
    } else {
      if (latest.length() && releases::compare(r.version, latest) <= 0) continue;
      if (std::find(rc_bases.begin(), rc_bases.end(), base) != rc_bases.end()) continue;  // older RC
      rc_bases.push_back(base);
    }
    out.push_back(make(r.version, true));
  }

  // Drop what the product cannot run (never the current version)
  out.erase(std::remove_if(out.begin(), out.end(),
                           [&](const Entry &e) {
                             if (in.min_version.length() && releases::compare(e.version, in.min_version) < 0)
                               return true;
                             return e.product == Has::No;
                           }),
            out.end());

  // The current version
  if (cur.length()) {
    Entry e = make(cur, cur_rel ? cur_rel->rc : false);
    e.current = true;
    e.custom = cur_rel == nullptr;
    if (e.custom) e.stored = false, e.product = Has::Unknown;
    out.push_back(e);
  }

  std::stable_sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) {
    int c = releases::compare(a.version, b.version);
    if (c != 0) return c > 0;
    return a.current < b.current;  // a custom "4.1.0-dev" sorts by its numeric part like an RC
  });

  // Badges
  const int cur_major = major_of(cur);
  Entry *rec = nullptr;
  for (auto &e : out) {
    e.latest = !e.rc && e.version == latest;
    e.other_major = cur.length() && major_of(e.version) != cur_major;
    if (!rec && !e.rc && !e.custom && !e.other_major) rec = &e;  // newest stable in this major
  }
  // Never recommend going down: if the receiver is already past it (on an RC or a custom build),
  // there is no recommendation.
  if (rec && (rec->current || releases::compare(rec->version, cur) >= 0)) rec->recommended = true;
  return out;
}

String warning(const Entry &e, const String &current) {
  String w;
  if (e.other_major)
    w = "Receiver and transmitter must be on the same major version (" + String(major_of(e.version)) +
        ".x). Update your TX module too.";
  if (e.rc) w += String(w.length() ? " " : "") + "This is a release candidate (pre-release).";
  if (!e.current && current.length() && releases::compare(e.version, current) < 0)
    w += String(w.length() ? " " : "") + "This is older than the version on the receiver.";
  return w;
}

}  // namespace picker
