#pragma once
#include <Arduino.h>
#include <functional>

// HTTPS client for the internet side (artifactory.expresslrs.org), verified against a small set of
// embedded root CAs (src/net/root_ca_pem.h). Blocking: call from the jobs task. Long transfers stop when
// jobs::cancel_requested() is set.

namespace https {

using Progress = std::function<void(size_t done, size_t total)>;

// GET into a string (small documents such as index.json).
bool get_string(const String &url, String &out, String &err);

// Download url to path. Data goes to path + ".part" first; an existing .part is resumed with a
// Range request. On success the .part is renamed to path. total_out gets the full size.
bool download(const String &url, const String &path, Progress progress, String &err, size_t *total_out = nullptr);

// Total size of a resource (via a 1-byte Range request and its Content-Range header).
bool remote_size(const String &url, size_t &size, String &err);

// Read [offset, offset+len) of a resource into buf (Range request).
bool get_range(const String &url, size_t offset, size_t len, uint8_t *buf, String &err);

}  // namespace https
