#include "core/zip_reader.h"
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <miniz.h>  // ESP32-S3 ROM tinfl (raw deflate decoder)
#include <string.h>
#include "net/https.h"

static uint16_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static void *ps_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

uint32_t zip_crc32(const uint8_t *data, size_t len, uint32_t crc) { return esp_rom_crc32_le(crc, data, len); }

bool zip_crc32_selftest() { return zip_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926; }

// ---------------------------------------------------------------------------------------------
bool FileZipSource::open(const char *path, String &err) {
  f_ = fopen(path, "rb");
  if (!f_) return err = String("cannot open ") + path, false;
  fseek(f_, 0, SEEK_END);
  size_ = ftell(f_);
  return true;
}

FileZipSource::~FileZipSource() {
  if (f_) fclose(f_);
}

bool FileZipSource::read(size_t offset, void *buf, size_t len, String &err) {
  if (fseek(f_, offset, SEEK_SET) != 0 || fread(buf, 1, len, f_) != len)
    return err = "read failed at " + String(offset), false;
  return true;
}

bool HttpZipSource::open(const String &url, String &err) {
  url_ = url;
  return https::remote_size(url, size_, err);
}

bool HttpZipSource::read(size_t offset, void *buf, size_t len, String &err) {
  return https::get_range(url_, offset, len, (uint8_t *)buf, err);
}

// ---------------------------------------------------------------------------------------------
ZipReader::~ZipReader() { heap_caps_free(cd_); }

bool ZipReader::open(ZipSource *src, String &err) {
  src_ = src;
  const size_t size = src->size();
  if (size < 22) return err = "not a zip (too small)", false;
  // End-of-central-directory record: within the last 22 + 65535 bytes
  const size_t tail_len = std::min(size, (size_t)(22 + 65535));
  uint8_t *tail = (uint8_t *)ps_alloc(tail_len);
  if (!tail) return err = "out of memory", false;
  if (!src->read(size - tail_len, tail, tail_len, err)) {
    heap_caps_free(tail);
    return false;
  }
  long eocd = -1;
  for (long i = (long)tail_len - 22; i >= 0; i--)
    if (rd32(tail + i) == 0x06054b50) {
      eocd = i;
      break;
    }
  if (eocd < 0) {
    heap_caps_free(tail);
    return err = "no end-of-central-directory record (incomplete download?)", false;
  }
  count_ = rd16(tail + eocd + 10);
  cd_size_ = rd32(tail + eocd + 12);
  const uint32_t cd_off = rd32(tail + eocd + 16);
  heap_caps_free(tail);
  if (count_ == 0xFFFF || cd_off == 0xFFFFFFFF) return err = "ZIP64 is not supported", false;
  if ((size_t)cd_off + cd_size_ > size) return err = "central directory out of range", false;

  heap_caps_free(cd_);
  cd_ = (uint8_t *)ps_alloc(cd_size_);
  if (!cd_) return err = "out of memory", false;
  if (!src->read(cd_off, cd_, cd_size_, err)) return false;
  return true;
}

bool ZipReader::parse_entry(size_t &pos, ZipEntry &e) const {
  if (pos + 46 > cd_size_ || rd32(cd_ + pos) != 0x02014b50) return false;
  const uint8_t *h = cd_ + pos;
  e.method = rd16(h + 10);
  e.crc = rd32(h + 16);
  e.csize = rd32(h + 20);
  e.usize = rd32(h + 24);
  const uint16_t nlen = rd16(h + 28), xlen = rd16(h + 30), clen = rd16(h + 32);
  e.local_offset = rd32(h + 42);
  if (pos + 46 + nlen > cd_size_) return false;
  e.name = String((const char *)h + 46, nlen);
  pos += 46 + nlen + xlen + clen;
  return true;
}

bool ZipReader::find(const char *name, ZipEntry &e) const {
  const size_t nlen = strlen(name);
  size_t pos = 0;
  for (size_t i = 0; i < count_; i++) {
    if (pos + 46 > cd_size_) return false;
    const uint8_t *h = cd_ + pos;
    const uint16_t elen = rd16(h + 28);
    if (elen == nlen && memcmp(h + 46, name, nlen) == 0) return parse_entry(pos, e);
    pos += 46 + elen + rd16(h + 30) + rd16(h + 32);
  }
  return false;
}

void ZipReader::for_each(const std::function<void(const ZipEntry &)> &fn) const {
  size_t pos = 0;
  ZipEntry e;
  for (size_t i = 0; i < count_ && parse_entry(pos, e); i++) fn(e);
}

bool ZipReader::extract(const char *name, uint8_t *&data, size_t &len, String &err) {
  ZipEntry e;
  if (!find(name, e)) return err = String("not in zip: ") + name, false;
  return extract(e, data, len, err);
}

bool ZipReader::extract(const ZipEntry &e, uint8_t *&data, size_t &len, String &err) {
  data = nullptr;
  len = 0;
  if (e.method != 0 && e.method != 8) return err = "unsupported compression method " + String(e.method), false;
  uint8_t lh[30];
  if (!src_->read(e.local_offset, lh, sizeof(lh), err)) return false;
  if (rd32(lh) != 0x04034b50) return err = "bad local header for " + e.name, false;
  const size_t data_off = e.local_offset + 30 + rd16(lh + 26) + rd16(lh + 28);

  // Compressed bytes in one read: one Range request for the HTTP source. Entries are at most a few MB.
  uint8_t *comp = (uint8_t *)ps_alloc(e.csize ? e.csize : 1);
  uint8_t *out = (uint8_t *)ps_alloc(e.usize + 1);
  if (!comp || !out) {
    heap_caps_free(comp);
    heap_caps_free(out);
    return err = "out of memory for " + e.name, false;
  }
  bool ok = e.csize == 0 || src_->read(data_off, comp, e.csize, err);
  if (ok && e.method == 0) {
    if (e.csize != e.usize) ok = (err = "stored entry size mismatch", false);
    else memcpy(out, comp, e.usize);
  } else if (ok) {
    tinfl_decompressor *inf = (tinfl_decompressor *)ps_alloc(sizeof(tinfl_decompressor));
    if (!inf) {
      ok = false;
      err = "out of memory";
    } else {
      tinfl_init(inf);
      size_t in_len = e.csize, out_len = e.usize;
      tinfl_status st = tinfl_decompress(inf, comp, &in_len, out, out, &out_len, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
      heap_caps_free(inf);
      if (st != TINFL_STATUS_DONE || out_len != e.usize)
        ok = (err = "inflate failed for " + e.name + " (status " + String((int)st) + ")", false);
    }
  }
  heap_caps_free(comp);
  if (ok && zip_crc32(out, e.usize) != e.crc) ok = (err = "CRC mismatch in " + e.name, false);
  if (!ok) {
    heap_caps_free(out);
    return false;
  }
  out[e.usize] = 0;
  data = out;
  len = e.usize;
  return true;
}
