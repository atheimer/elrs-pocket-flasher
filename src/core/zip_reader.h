#pragma once
#include <Arduino.h>
#include <stdio.h>
#include <functional>

// Minimal zip reader for ELRS firmware bundles (no ZIP64, no encryption; stored or deflate entries).
// Works on a file on the SD card or on a remote file through HTTP Range requests (the network hop),
// so only the needed bytes are fetched. Every extracted entry is checked against its CRC-32.

class ZipSource {
 public:
  virtual ~ZipSource() = default;
  virtual size_t size() const = 0;
  virtual bool read(size_t offset, void *buf, size_t len, String &err) = 0;
};

class FileZipSource : public ZipSource {
 public:
  bool open(const char *path, String &err);
  ~FileZipSource() override;
  size_t size() const override { return size_; }
  bool read(size_t offset, void *buf, size_t len, String &err) override;

 private:
  FILE *f_ = nullptr;
  size_t size_ = 0;
};

class HttpZipSource : public ZipSource {
 public:
  bool open(const String &url, String &err);  // queries the size
  size_t size() const override { return size_; }
  bool read(size_t offset, void *buf, size_t len, String &err) override;

 private:
  String url_;
  size_t size_ = 0;
};

struct ZipEntry {
  String name;
  uint16_t method = 0;  // 0 stored, 8 deflate
  uint32_t crc = 0, csize = 0, usize = 0, local_offset = 0;
};

class ZipReader {
 public:
  ~ZipReader();
  bool open(ZipSource *src, String &err);  // reads the central directory (kept in PSRAM)
  size_t count() const { return count_; }
  bool find(const char *name, ZipEntry &e) const;
  void for_each(const std::function<void(const ZipEntry &)> &fn) const;
  // Extract into a new PSRAM buffer (caller frees with heap_caps_free). One extra NUL byte is
  // appended (not counted in len) so text entries can be used as C strings.
  bool extract(const ZipEntry &e, uint8_t *&data, size_t &len, String &err);
  bool extract(const char *name, uint8_t *&data, size_t &len, String &err);

 private:
  bool parse_entry(size_t &pos, ZipEntry &e) const;
  ZipSource *src_ = nullptr;
  uint8_t *cd_ = nullptr;
  size_t cd_size_ = 0, count_ = 0;
};

uint32_t zip_crc32(const uint8_t *data, size_t len, uint32_t crc = 0);
bool zip_crc32_selftest();
