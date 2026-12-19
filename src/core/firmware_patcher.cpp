#include "core/firmware_patcher.h"
#include <esp_heap_caps.h>
#include <esp_rom_md5.h>
#include <miniz.h>  // ESP32-S3 ROM tdefl/tinfl
#include <string.h>
#include "core/firmware_image.h"
#include "core/psram_json.h"
#include "core/pyjson.h"
#include "core/zip_reader.h"

namespace patcher {

static void *ps_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

void Image::release() {
  heap_caps_free(data);
  data = nullptr;
  len = trailer_at = 0;
  is8285 = false;
}

void phrase_uid(const String &phrase, uint8_t uid[6]) {
  // Literal form: "1,2,3,4" .. "1,2,3,4,5,6", each item all digits (Python str.isdigit) and < 256
  int vals[6], n = 0;
  bool literal = true;
  int start = 0;
  while (literal) {
    int comma = phrase.indexOf(',', start);
    String item = comma < 0 ? phrase.substring(start) : phrase.substring(start, comma);
    if (n >= 6 || item.isEmpty()) literal = false;
    for (size_t i = 0; literal && i < item.length(); i++)
      if (!isdigit((unsigned char)item[i])) literal = false;
    if (literal) {
      long v = 0;  // like Python int(): leading zeros are fine
      for (size_t i = 0; i < item.length() && v < 1000; i++) v = v * 10 + (item[i] - '0');
      if (v > 255) literal = false;
      else vals[n++] = (int)v;
    }
    if (comma < 0) break;
    start = comma + 1;
  }
  if (literal && n >= 4) {
    memset(uid, 0, 6);
    for (int i = 0; i < n; i++) uid[6 - n + i] = (uint8_t)vals[i];
    return;
  }
  String s = "-DMY_BINDING_PHRASE=\"" + phrase + "\"";
  md5_context_t ctx;
  uint8_t digest[ESP_ROM_MD5_DIGEST_LEN];
  esp_rom_md5_init(&ctx);
  esp_rom_md5_update(&ctx, s.c_str(), s.length());
  esp_rom_md5_final(digest, &ctx);
  memcpy(uid, digest, 6);
}

bool make_options(const String &rx_options_raw, UidMode uid, const uint8_t *value, uint32_t discriminator,
                  String &out, String &err) {
  JsonDocument doc(SpiRamAllocator::instance());
  if (rx_options_raw.length()) {
    DeserializationError e = deserializeJson(doc, rx_options_raw);
    if (e) return err = String("receiver options: ") + e.c_str(), false;
  }
  if (!doc.is<JsonObject>()) doc.to<JsonObject>();
  doc.remove("customised");
  if (uid == UidMode::Set) {
    if (!value) return err = "no UID given", false;
    JsonArray a = doc["uid"].to<JsonArray>();
    for (int i = 0; i < 6; i++) a.add(value[i]);
  } else if (uid == UidMode::Clear) {
    doc.remove("uid");
  }
  doc["flash-discriminator"] = discriminator;
  out = pyjson::encode(doc.as<JsonVariantConst>());
  if (out.length() > fwimage::OPTIONS_LEN)
    return err = "options are " + String(out.length()) + " bytes, the field holds 512", false;
  return true;
}

static String layout_json(const Parts &p, String &err) {
  JsonDocument hw(SpiRamAllocator::instance());
  DeserializationError e = deserializeJson(hw, p.layout);
  if (e || !hw.is<JsonObject>()) return err = String("hardware layout: ") + (e ? e.c_str() : "not an object"), "";
  if (p.overlay.length()) {
    JsonDocument ov(SpiRamAllocator::instance());
    e = deserializeJson(ov, p.overlay);
    if (e || !ov.is<JsonObject>()) return err = String("overlay: ") + (e ? e.c_str() : "not an object"), "";
    // dict.update(): existing keys keep their place, new ones are appended
    for (JsonPairConst kv : ov.as<JsonObjectConst>()) hw[kv.key()] = kv.value();
  }
  return pyjson::encode(hw.as<JsonVariantConst>());
}

static void put_field(uint8_t *dst, const String &s, size_t n) {
  memset(dst, 0, n);
  memcpy(dst, s.c_str(), std::min((size_t)s.length(), n));
}

bool build(const Parts &p, Image &out, String &err) {
  out.release();
  fwimage::Layout lay;
  if (!fwimage::find_end(p.fw, p.fw_len, lay, err)) return false;
  if (lay.end > p.fw_len + 64)  // the release image should end where its digest ends
    return err = "image header says " + String(lay.end) + " bytes, file has " + String(p.fw_len), false;

  if (p.options.length() > fwimage::OPTIONS_LEN) return err = "options do not fit 512 bytes", false;
  String hw;
  if (p.layout.length()) {
    hw = layout_json(p, err);
    if (hw.isEmpty()) return false;
    if (hw.length() > fwimage::HARDWARE_LEN)
      return err = "hardware layout is " + String(hw.length()) + " bytes, the field holds 2048", false;
  }
  String prior;
  if (p.prior_target_name.length()) {
    prior = p.prior_target_name;
    prior.toUpperCase();
  }
  const size_t trailer = fwimage::PRODUCT_LEN + fwimage::LUA_LEN + fwimage::OPTIONS_LEN + fwimage::HARDWARE_LEN +
                         p.logo_len + (prior.length() ? 4 + prior.length() + 1 : 0);
  // Python seeks to the end of the app image and writes; anything the file had past that point
  // and beyond the trailer stays (in practice the release file ends exactly at lay.end).
  const size_t len = std::max(p.fw_len, lay.end + trailer);
  uint8_t *d = (uint8_t *)ps_alloc(len);
  if (!d) return err = "out of memory", false;
  memset(d, 0, len);
  memcpy(d, p.fw, p.fw_len);
  uint8_t *w = d + lay.end;
  put_field(w, p.product_name, fwimage::PRODUCT_LEN);
  w += fwimage::PRODUCT_LEN;
  put_field(w, p.lua_name, fwimage::LUA_LEN);
  w += fwimage::LUA_LEN;
  put_field(w, p.options, fwimage::OPTIONS_LEN);
  w += fwimage::OPTIONS_LEN;
  put_field(w, hw, fwimage::HARDWARE_LEN);
  w += fwimage::HARDWARE_LEN;
  if (p.logo_len) {
    memcpy(w, p.logo, p.logo_len);
    w += p.logo_len;
  }
  if (prior.length()) {
    static const uint8_t magic[4] = {0xBE, 0xEF, 0xCA, 0xFE};
    memcpy(w, magic, 4);
    memcpy(w + 4, prior.c_str(), prior.length());
    w[4 + prior.length()] = 0;
  }
  out.data = d;
  out.len = len;
  out.trailer_at = lay.end;
  out.is8285 = lay.is8285;
  return true;
}

// ---------------------------------------------------------------------------------------------
// gzip

struct GzOut {
  uint8_t *buf;
  size_t len, cap;
};

static mz_bool gz_put(const void *data, int len, void *user) {
  GzOut *o = (GzOut *)user;
  if (o->len + len > o->cap) return MZ_FALSE;
  memcpy(o->buf + o->len, data, len);
  o->len += len;
  return MZ_TRUE;
}

static void wr32(uint8_t *p, uint32_t v) {
  p[0] = v;
  p[1] = v >> 8;
  p[2] = v >> 16;
  p[3] = v >> 24;
}

bool gzip(const uint8_t *in, size_t len, Image &out, String &err) {
  out.release();
  // Deflate can grow incompressible data slightly (5 bytes per 64 KB stored block)
  GzOut o{(uint8_t *)ps_alloc(len + len / 64 + 1024), 0, len + len / 64 + 1024};
  tdefl_compressor *c = (tdefl_compressor *)ps_alloc(sizeof(tdefl_compressor));
  if (!o.buf || !c) {
    heap_caps_free(o.buf);
    heap_caps_free(c);
    return err = "out of memory", false;
  }
  // gzip header: magic, deflate, no flags, no mtime, xfl 0, OS 255 (unknown)
  static const uint8_t hdr[10] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0xFF};
  gz_put(hdr, sizeof(hdr), &o);
  bool ok = tdefl_init(c, gz_put, &o, TDEFL_DEFAULT_MAX_PROBES) == TDEFL_STATUS_OKAY &&
            tdefl_compress_buffer(c, in, len, TDEFL_FINISH) == TDEFL_STATUS_DONE;
  heap_caps_free(c);
  uint8_t tail[8];
  wr32(tail, zip_crc32(in, len));
  wr32(tail + 4, (uint32_t)len);
  ok = ok && gz_put(tail, sizeof(tail), &o);
  if (!ok) {
    heap_caps_free(o.buf);
    return err = "deflate failed", false;
  }

  // Check: inflate the deflate stream again and compare
  uint8_t *back = (uint8_t *)ps_alloc(len);
  tinfl_decompressor *inf = (tinfl_decompressor *)ps_alloc(sizeof(tinfl_decompressor));
  if (back && inf) {
    tinfl_init(inf);
    size_t in_len = o.len - sizeof(hdr) - sizeof(tail), out_len = len;
    tinfl_status st = tinfl_decompress(inf, o.buf + sizeof(hdr), &in_len, back, back, &out_len,
                                       TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    ok = st == TINFL_STATUS_DONE && out_len == len && memcmp(back, in, len) == 0;
    if (!ok) err = "gzip self-check failed (status " + String((int)st) + ")";
  } else {
    ok = false;
    err = "out of memory";
  }
  heap_caps_free(back);
  heap_caps_free(inf);
  if (!ok) {
    heap_caps_free(o.buf);
    return false;
  }
  out.data = o.buf;
  out.len = o.len;
  return true;
}

bool has_target(const uint8_t *img, size_t len, const String &target) {
  const size_t n = target.length();
  if (!n) return false;
  for (size_t i = 0; i + 4 + n + 1 <= len; i++) {
    if (img[i] == 0xBE && img[i + 1] == 0xEF && img[i + 2] == 0xCA && img[i + 3] == 0xFE &&
        memcmp(img + i + 4, target.c_str(), n) == 0 && img[i + 4 + n] == 0)
      return true;
  }
  return false;
}

}  // namespace patcher
