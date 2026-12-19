#include "net/https.h"
#include <NetworkClientSecure.h>
#include <HTTPClient.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <sys/stat.h>
#include "app/jobs.h"

#include "net/root_ca_pem.h"  // roots for the CAs Cloudflare/Google issue from; tools/make_root_ca.py

namespace https {

// One client per request: simple and robust; the TLS handshake costs ~1 s, fine for our request counts.
struct Request {
  NetworkClientSecure client;
  HTTPClient http;
  Request(const String &url, uint32_t timeout_ms = 15000) {
    client.setCACert(ROOT_CA_PEM);
    http.setConnectTimeout(8000);
    http.setTimeout(timeout_ms);
    http.setReuse(false);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setUserAgent("elrs-pocket-flasher/0.2");
    ok = http.begin(client, url);
  }
  ~Request() { http.end(); }
  bool ok;
};

static String code_text(int code) { return code < 0 ? HTTPClient::errorToString(code) : "HTTP " + String(code); }

bool get_string(const String &url, String &out, String &err) {
  Request r(url);
  if (!r.ok) return err = "bad URL", false;
  int code = r.http.GET();
  if (code != 200) return err = code_text(code), false;
  out = r.http.getString();
  return true;
}

static bool parse_content_range_total(const String &cr, size_t &total) {
  int slash = cr.lastIndexOf('/');  // "bytes 0-0/29360844"
  if (slash < 0 || cr.substring(slash + 1) == "*") return false;
  total = strtoul(cr.c_str() + slash + 1, nullptr, 10);
  return total > 0;
}

bool remote_size(const String &url, size_t &size, String &err) {
  Request r(url);
  if (!r.ok) return err = "bad URL", false;
  const char *hdrs[] = {"Content-Range"};
  r.http.collectHeaders(hdrs, 1);
  r.http.addHeader("Range", "bytes=0-0");
  int code = r.http.GET();
  if (code == 206 && parse_content_range_total(r.http.header("Content-Range"), size)) return true;
  if (code == 200 && r.http.getSize() > 0) {  // server ignored Range
    size = r.http.getSize();
    return true;
  }
  return err = "size query: " + code_text(code), false;
}

bool get_range(const String &url, size_t offset, size_t len, uint8_t *buf, String &err) {
  Request r(url, 20000);
  if (!r.ok) return err = "bad URL", false;
  char range[48];
  snprintf(range, sizeof(range), "bytes=%u-%u", (unsigned)offset, (unsigned)(offset + len - 1));
  r.http.addHeader("Range", range);
  int code = r.http.GET();
  if (code != 206) return err = String("range request: ") + code_text(code), false;
  NetworkClient *s = r.http.getStreamPtr();
  size_t got = 0;
  uint32_t last = millis();
  while (got < len) {
    if (jobs::cancel_requested()) return err = "cancelled", false;
    size_t avail = s->available();
    if (avail) {
      got += s->readBytes(buf + got, std::min(avail, len - got));
      last = millis();
    } else if (millis() - last > 15000) {
      return err = "range read timed out at " + String(got) + "/" + String(len), false;
    } else {
      delay(1);
    }
  }
  return true;
}

bool download(const String &url, const String &path, Progress progress, String &err, size_t *total_out) {
  const String part = path + ".part";
  struct stat st;
  size_t have = stat(part.c_str(), &st) == 0 ? st.st_size : 0;

  Request r(url, 20000);
  if (!r.ok) return err = "bad URL", false;
  const char *hdrs[] = {"Content-Range"};
  r.http.collectHeaders(hdrs, 1);
  if (have) r.http.addHeader("Range", "bytes=" + String(have) + "-");
  int code = r.http.GET();

  size_t total = 0;
  if (code == 206) {
    if (!parse_content_range_total(r.http.header("Content-Range"), total)) return err = "bad Content-Range", false;
  } else if (code == 200) {
    have = 0;  // full body: start over
    total = r.http.getSize() > 0 ? r.http.getSize() : 0;
  } else if (code == 416 && have) {
    // Range not satisfiable: the .part already holds the whole file
    if (rename(part.c_str(), path.c_str()) != 0) return err = "rename failed", false;
    if (total_out) *total_out = have;
    return true;
  } else {
    return err = code_text(code), false;
  }
  if (total_out) *total_out = total;

  FILE *f = fopen(part.c_str(), have ? "ab" : "wb");
  if (!f) return err = "cannot write " + part, false;
  const size_t BUF = 32 * 1024;
  uint8_t *buf = (uint8_t *)heap_caps_malloc(BUF, MALLOC_CAP_SPIRAM);
  NetworkClient *s = r.http.getStreamPtr();
  size_t done = have;
  uint32_t last = millis();
  bool ok = buf != nullptr;
  if (!ok) err = "out of memory";
  while (ok && (total == 0 || done < total)) {
    if (jobs::cancel_requested()) {
      err = "cancelled (resumable)";
      ok = false;
      break;
    }
    size_t avail = s->available();
    if (avail) {
      size_t n = s->readBytes(buf, std::min(avail, BUF));
      if (fwrite(buf, 1, n, f) != n) {
        err = "SD write failed";
        ok = false;
      }
      done += n;
      last = millis();
      if (progress) progress(done, total);
    } else if (!r.http.connected() && total == 0) {
      break;
    } else if (millis() - last > 20000) {
      err = "stalled at " + String(done) + " bytes (resumable)";
      ok = false;
    } else {
      delay(1);
    }
  }
  fclose(f);
  heap_caps_free(buf);
  if (!ok) return false;
  if (total && done != total) return err = "short download (resumable)", false;
  remove(path.c_str());
  if (rename(part.c_str(), path.c_str()) != 0) return err = "rename failed", false;
  return true;
}

}  // namespace https
