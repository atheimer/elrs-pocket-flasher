#include "core/firmware_image.h"
#include <esp_heap_caps.h>
#include <mbedtls/sha256.h>
#include <string.h>
#include <functional>

namespace fwimage {

static bool read_at(FILE *f, long off, void *buf, size_t n) {
  return fseek(f, off, SEEK_SET) == 0 && fread(buf, 1, n, f) == n;
}

using Reader = std::function<bool(long off, void *buf, size_t n)>;

static bool find_end_impl(const Reader &read_at, Layout &layout, String &err) {
  uint8_t hdr[8];
  if (!read_at(0, hdr, sizeof(hdr))) {
    err = "file too short";
    return false;
  }
  if (hdr[0] != 0xE9) {
    err = "no ESP image magic (0xE9) at offset 0";
    return false;
  }
  layout = Layout();
  uint8_t segments = hdr[1];
  long pos;
  if (segments == 2) {  // ESP8266/8285: eboot first, the real app header sits at 0x1000
    layout.is8285 = true;
    if (!read_at(0x1000, hdr, sizeof(hdr)) || hdr[0] != 0xE9) {
      err = "ESP8266 layout but no app header at 0x1000";
      return false;
    }
    segments = hdr[1];
    pos = 0x1000 + 8;
  } else {
    pos = 24;  // ESP32 family: 8-byte header + 16-byte extended header
  }
  layout.segments = segments;
  for (int i = 0; i < segments; i++) {
    uint32_t seg[2];  // load address, size (little-endian, as the chip stores it)
    if (!read_at(pos, seg, sizeof(seg))) {
      err = "truncated in segment " + String(i);
      return false;
    }
    if (seg[1] > 16 * 1024 * 1024) {
      err = "segment " + String(i) + " has an implausible size";
      return false;
    }
    pos += 8 + seg[1];
  }
  pos = (pos + 16) & ~15L;           // checksum byte + padding to 16
  if (!layout.is8285) pos += 32;     // SHA-256 digest appended to ESP32 images
  layout.end = pos;
  return true;
}

bool find_end(FILE *f, Layout &layout, String &err) {
  return find_end_impl([f](long off, void *buf, size_t n) { return read_at(f, off, buf, n); }, layout, err);
}

bool find_end(const uint8_t *data, size_t len, Layout &layout, String &err) {
  return find_end_impl(
      [data, len](long off, void *buf, size_t n) {
        if (off < 0 || (size_t)off + n > len) return false;
        memcpy(buf, data + off, n);
        return true;
      },
      layout, err);
}

static String field(const uint8_t *p, size_t n) {
  if (n >= 4 && p[0] == 0xFF && p[1] == 0xFF && p[2] == 0xFF && p[3] == 0xFF) return "";  // erased flash
  size_t len = strnlen((const char *)p, n);
  return String((const char *)p, len);
}

String Info::sha256_hex() const {
  char b[65];
  for (int i = 0; i < 32; i++) sprintf(b + i * 2, "%02x", sha256[i]);
  return b;
}

bool inspect(const char *path, Info &info, String &err) {
  info = Info();
  FILE *f = fopen(path, "rb");
  if (!f) {
    err = String("cannot open ") + path;
    return false;
  }
  fseek(f, 0, SEEK_END);
  info.file_size = ftell(f);
  bool ok = find_end(f, info.layout, err);

  // SHA-256 of the app image itself
  const size_t BUF = 16 * 1024;
  uint8_t *buf = ok ? (uint8_t *)heap_caps_malloc(BUF, MALLOC_CAP_SPIRAM) : nullptr;
  if (ok && !buf) {
    err = "out of memory";
    ok = false;
  }
  if (ok) {
    if (info.layout.end > info.file_size) {
      err = "image end beyond file size";
      ok = false;
    }
  }
  if (ok) {
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    fseek(f, 0, SEEK_SET);
    const size_t hashed = info.layout.is8285 ? info.layout.end : info.layout.end - 32;
    size_t left = hashed;
    while (left) {
      size_t n = fread(buf, 1, std::min(left, BUF), f);
      if (!n) break;
      mbedtls_sha256_update(&ctx, buf, n);
      left -= n;
    }
    mbedtls_sha256_finish(&ctx, info.sha256);
    mbedtls_sha256_free(&ctx);
    if (left) {
      err = "read error while hashing";
      ok = false;
    }
    uint8_t stored[32];
    if (ok && !info.layout.is8285 && read_at(f, hashed, stored, sizeof(stored))) {
      info.digest_checked = true;
      info.digest_ok = memcmp(stored, info.sha256, 32) == 0;
    }
  }
  // Trailer
  if (ok) {
    const size_t tlen = PRODUCT_LEN + LUA_LEN + OPTIONS_LEN + HARDWARE_LEN;
    const size_t avail = info.file_size > info.layout.end ? info.file_size - info.layout.end : 0;
    memset(buf, 0, tlen);
    if (avail && read_at(f, info.layout.end, buf, std::min(avail, tlen))) {
      const uint8_t *p = buf;
      info.product = field(p, PRODUCT_LEN);
      info.lua = field(p += PRODUCT_LEN, LUA_LEN);
      info.options = field(p += LUA_LEN, OPTIONS_LEN);
      info.hardware = field(p += OPTIONS_LEN, HARDWARE_LEN);
    }
  }
  heap_caps_free(buf);
  fclose(f);
  return ok;
}

}  // namespace fwimage
