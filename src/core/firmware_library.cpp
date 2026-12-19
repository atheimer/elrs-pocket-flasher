#include "core/firmware_library.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>
#include "app/log.h"
#include "core/catalog.h"
#include "core/version_picker.h"
#include "core/zip_reader.h"
#include "net/https.h"

namespace library {

String dir(const String &version) { return String(ROOT) + "/" + version; }

bool wanted(const std::vector<releases::Release> &rels, const releases::Release &r, bool all_rcs) {
  String newest_stable, last_prev;
  for (const auto &x : rels)
    if (!x.rc) {
      newest_stable = x.version;
      break;
    }
  if (newest_stable.isEmpty()) return true;
  const int major = picker::major_of(newest_stable);
  for (const auto &x : rels)  // newest first: the first stable of the major below is its last release
    if (!x.rc && picker::major_of(x.version) == major - 1) {
      last_prev = x.version;
      break;
    }
  if (r.rc) {
    if (releases::compare(r.version, newest_stable) > 0) return true;
    return all_rcs && picker::major_of(r.version) == major;
  }
  return picker::major_of(r.version) == major || r.version == last_prev;
}

bool erase(const String &version, String &err) {
  const String d = dir(version);
  DIR *dp = opendir(d.c_str());
  if (!dp) {
    err = "not stored";
    return false;
  }
  bool ok = true;
  while (struct dirent *e = readdir(dp)) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    const String f = d + "/" + e->d_name;
    if (unlink(f.c_str()) != 0) {
      ok = false;
      err = "could not delete " + f;
    }
  }
  closedir(dp);
  if (ok && rmdir(d.c_str()) != 0) {
    ok = false;
    err = "could not delete " + d;
  }
  return ok;
}
String zip_path(const String &version) { return dir(version) + "/firmware.zip"; }
String catalog_path(const String &version) { return dir(version) + "/catalog.json"; }
static String meta_path(const String &version) { return dir(version) + "/meta.json"; }

Status status(const String &version) {
  Status s;
  struct stat st;
  if (stat(zip_path(version).c_str(), &st) == 0) {
    s.bytes = st.st_size;
    JsonDocument meta;
    if (FILE *f = fopen(meta_path(version).c_str(), "rb")) {
      char buf[512];
      size_t n = fread(buf, 1, sizeof(buf) - 1, f);
      fclose(f);
      buf[n] = 0;
      if (!deserializeJson(meta, buf) && (meta["complete"] | false)) {
        s.state = State::Complete;
        s.products = meta["products"] | 0;
        return s;
      }
    }
    s.state = State::Partial;  // zip present but not verified/indexed
  } else if (stat((zip_path(version) + ".part").c_str(), &st) == 0) {
    s.state = State::Partial;
    s.bytes = st.st_size;
  }
  return s;
}

bool index(const releases::Release &rel, String &err) {
  FileZipSource src;
  if (!src.open(zip_path(rel.version).c_str(), err)) return false;
  ZipReader zip;
  if (!zip.open(&src, err)) return false;
  int count = 0;
  if (!catalog::build(zip, rel.version, catalog_path(rel.version), count, err)) return false;

  JsonDocument meta;
  meta["version"] = rel.version;
  meta["hash"] = rel.hash;
  meta["size"] = src.size();
  meta["entries"] = zip.count();
  meta["products"] = count;
  meta["complete"] = true;
  meta["downloaded_at"] = (long)time(nullptr);
  String m;
  serializeJsonPretty(meta, m);
  FILE *f = fopen(meta_path(rel.version).c_str(), "wb");
  if (!f) return err = "cannot write meta.json", false;
  fwrite(m.c_str(), 1, m.length(), f);
  fclose(f);
  applog::printf("  %s: %u entries, %d RX products indexed", rel.version.c_str(), (unsigned)zip.count(), count);
  return true;
}

bool download(const releases::Release &rel, String &err, std::function<void(size_t, size_t)> progress) {
  mkdir(ROOT, 0775);
  mkdir(dir(rel.version).c_str(), 0775);
  remove(meta_path(rel.version).c_str());  // incomplete until indexed again

  Status before = status(rel.version);
  if (before.bytes) applog::printf("  resuming %s at %u KB", rel.version.c_str(), (unsigned)(before.bytes / 1024));
  uint32_t t0 = millis();
  size_t start_bytes = before.bytes;
  int last_decile = -1;
  size_t total = 0;
  bool ok = https::download(rel.zip_url(), zip_path(rel.version),
                            [&](size_t done, size_t tot) {
                              if (progress) progress(done, tot);
                              int decile = tot ? (int)(done * 10 / tot) : -1;
                              if (decile != last_decile) {
                                last_decile = decile;
                                float secs = (millis() - t0) / 1000.0f;
                                applog::printf("  %s %3d%%  %u / %u KB  %.0f KB/s", rel.version.c_str(), decile * 10,
                                               (unsigned)(done / 1024), (unsigned)(tot / 1024),
                                               secs > 0 ? (done - start_bytes) / 1024.0f / secs : 0.0f);
                              }
                            },
                            err, &total);
  if (!ok) return false;
  applog::printf("  %s downloaded (%u KB in %.0f s)", rel.version.c_str(), (unsigned)(total / 1024),
                 (millis() - t0) / 1000.0f);
  if (!index(rel, err)) {
    // A zip that doesn't parse is useless: delete it so the next attempt starts clean
    remove(zip_path(rel.version).c_str());
    return false;
  }
  return true;
}

}  // namespace library
