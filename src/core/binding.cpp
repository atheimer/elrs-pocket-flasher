#include "core/binding.h"

namespace binding {

String uid_text(const uint8_t u[6]) {
  char b[18];
  snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", u[0], u[1], u[2], u[3], u[4], u[5]);
  return b;
}

String Report::uid_str() const { return uid_text(uid); }

static bool is_bound(const uint8_t u[6]) { return u[2] || u[3] || u[4] || u[5]; }  // ELRS OtaUidIsBound()

// The link only uses UID bytes 2..5 (OtaGetUidSeed), and a traditional bind sends only those four:
// the receiver stores 00:00 in front (OnELRSBindMSP). So two UIDs bind to each other when 2..5 agree.
static bool same_link(const uint8_t a[6], const uint8_t b[6]) { return !memcmp(a + 2, b + 2, 4); }

Report assess(const elrs::Options &opts, const elrs::BindInfo *bind, const std::vector<settings::Phrase> &phrases) {
  Report r;
  r.flashed = opts.has_uid;
  if (r.flashed) memcpy(r.flashed_uid, opts.uid, 6);
  if (bind && bind->known) {
    r.live = true;
    memcpy(r.uid, bind->uid, 6);
    r.uidtype = bind->uidtype;
    r.bound = bind->bound && r.uidtype != "Not Bound";
  } else if (r.flashed) {
    memcpy(r.uid, r.flashed_uid, 6);  // older firmware without /config: assume the flashed UID is in use
    r.bound = is_bound(r.uid);
  }
  r.overridden = r.flashed && r.live && r.bound && !same_link(r.uid, r.flashed_uid);

  if (!r.bound) {
    r.status = Status::NotBound;
    r.line = r.flashed ? "This receiver is not bound (its flashed phrase is not in use)"
                       : "This receiver has no binding phrase and is not bound";
    return r;
  }
  for (size_t i = 0; i < phrases.size(); i++) {
    uint8_t u[6];
    patcher::phrase_uid(phrases[i].phrase, u);
    if (same_link(u, r.uid)) {
      r.status = Status::Saved;
      r.saved = (int)i;
      r.line = "Bound with your saved phrase '" + (phrases[i].label.length() ? phrases[i].label : String("#") + i) + "'";
      if (!r.flashed) r.line += " (traditional bind)";
      return r;
    }
  }
  r.status = Status::Unknown;
  if (!r.flashed) r.line = "Bound the traditional way (UID " + r.uid_str() + "), not with a saved phrase";
  else if (r.overridden) r.line = "Bound to UID " + r.uid_str() + ", which is not its flashed phrase or a saved one";
  else r.line = "Its binding phrase matches none of your saved phrases (UID " + r.uid_str() + ")";
  if (r.uidtype == "Loaned" || r.uidtype == "Volatile") r.line += " [" + r.uidtype + "]";
  return r;
}

bool allowed(Choice c, const Report &r) {
  switch (c) {
    case Choice::Keep: return true;
    case Choice::Saved:
    case Choice::New: return true;
    // Removing a flashed UID would not unbind the receiver (it keeps the bound UID), so "no phrase"
    // only makes sense for a receiver that has none.
    case Choice::None: return !r.flashed;
  }
  return false;
}

bool resolve(const Selection &sel, const Report &r, const std::vector<settings::Phrase> &phrases,
             patcher::UidMode &mode, uint8_t uid[6], String &what, String &err) {
  if (!allowed(sel.choice, r))
    return err = "this receiver has a flashed phrase: 'no phrase' would not unbind it; pick keep or a phrase", false;
  switch (sel.choice) {
    case Choice::Keep:
      if (r.overridden && r.uidtype == "Bound") {
        // A new discriminator would make it re-adopt the flashed UID: flash the one in use instead
        mode = patcher::UidMode::Set;
        memcpy(uid, r.uid, 6);
        what = "keep UID " + r.uid_str() + " (in use; replaces flashed " + uid_text(r.flashed_uid) + ")";
      } else if (r.flashed) {
        mode = patcher::UidMode::Keep;
        memcpy(uid, r.flashed_uid, 6);
        what = "keep its flashed UID " + uid_text(r.flashed_uid);
        if (r.overridden) what += " (its " + r.uidtype + " UID " + r.uid_str() + " ends)";
      } else {
        mode = patcher::UidMode::Clear;
        what = r.bound ? "keep its traditional bind (UID " + r.uid_str() + ")" : "no phrase; it stays unbound";
      }
      return true;
    case Choice::Saved:
      if (sel.saved < 0 || sel.saved >= (int)phrases.size()) return err = "no saved phrase #" + String(sel.saved), false;
      patcher::phrase_uid(phrases[sel.saved].phrase, uid);
      mode = patcher::UidMode::Set;
      what = "saved phrase '" + phrases[sel.saved].label + "' (UID " + uid_text(uid) + ")";
      return true;
    case Choice::New:
      if (sel.phrase.isEmpty()) return err = "empty phrase", false;
      if (sel.phrase.length() > settings::PHRASE_LEN_MAX) return err = "phrase too long", false;
      patcher::phrase_uid(sel.phrase, uid);
      mode = patcher::UidMode::Set;
      what = "new phrase (UID " + uid_text(uid) + ")";
      return true;
    case Choice::None:
      mode = patcher::UidMode::Clear;
      what = r.bound ? "no phrase; keeps its traditional bind (UID " + r.uid_str() + ")" : "no phrase (bind with the button)";
      return true;
  }
  return err = "bad choice", false;
}

}  // namespace binding
