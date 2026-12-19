#include "core/pyjson.h"
#include <math.h>
#include <stdlib.h>

namespace pyjson {

static void put_u(String &out, uint32_t cp) {
  char b[8];
  snprintf(b, sizeof(b), "\\u%04x", (unsigned)cp);
  out += b;
}

static void encode_string(String &out, const char *s) {
  out += '"';
  const uint8_t *p = (const uint8_t *)s;
  while (*p) {
    uint8_t c = *p;
    if (c == '"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if (c == '\b') out += "\\b";
    else if (c == '\f') out += "\\f";
    else if (c >= 0x20 && c < 0x7F) out += (char)c;
    else if (c < 0x80) put_u(out, c);  // other control characters and DEL
    else {
      // Decode one UTF-8 sequence; invalid bytes are written as U+FFFD
      uint32_t cp = 0xFFFD;
      int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
      if (n > 0) {
        uint32_t v = c & (0x3F >> n);
        bool ok = true;
        for (int i = 1; i <= n; i++) {
          if ((p[i] & 0xC0) != 0x80) {
            ok = false;
            break;
          }
          v = (v << 6) | (p[i] & 0x3F);
        }
        if (ok) {
          cp = v;
          p += n;
        }
      }
      if (cp >= 0x10000) {
        cp -= 0x10000;
        put_u(out, 0xD800 + (cp >> 10));
        put_u(out, 0xDC00 + (cp & 0x3FF));
      } else {
        put_u(out, cp);
      }
    }
    p++;
  }
  out += '"';
}

// repr(float): the shortest text that reads back as the same double, with ".0" on integral values
static void encode_double(String &out, double d) {
  if (isnan(d)) {
    out += "NaN";
    return;
  }
  if (isinf(d)) {
    out += d > 0 ? "Infinity" : "-Infinity";
    return;
  }
  char b[32];
  for (int prec = 1; prec <= 17; prec++) {
    snprintf(b, sizeof(b), "%.*g", prec, d);
    if (strtod(b, nullptr) == d) break;
  }
  // Python switches to exponent form only below 1e-4 or from 1e16; %g does so from 10^prec.
  const double a = fabs(d);
  if (strchr(b, 'e') && a >= 1e-4 && a < 1e16) snprintf(b, sizeof(b), "%.0f", d);
  out += b;
  if (!strpbrk(b, ".eEn")) out += ".0";
}

static void encode_value(String &out, JsonVariantConst v) {
  if (v.isNull()) {
    out += "null";
  } else if (v.is<JsonObjectConst>()) {
    JsonObjectConst o = v.as<JsonObjectConst>();
    out += '{';
    bool first = true;
    for (JsonPairConst kv : o) {
      if (!first) out += ", ";
      first = false;
      encode_string(out, kv.key().c_str());
      out += ": ";
      encode_value(out, kv.value());
    }
    out += '}';
  } else if (v.is<JsonArrayConst>()) {
    out += '[';
    bool first = true;
    for (JsonVariantConst e : v.as<JsonArrayConst>()) {
      if (!first) out += ", ";
      first = false;
      encode_value(out, e);
    }
    out += ']';
  } else if (v.is<bool>()) {
    out += v.as<bool>() ? "true" : "false";
  } else if (v.is<const char *>()) {
    encode_string(out, v.as<const char *>());
  } else if (v.is<int64_t>()) {
    char b[24];
    snprintf(b, sizeof(b), "%lld", (long long)v.as<int64_t>());
    out += b;
  } else if (v.is<uint64_t>()) {
    char b[24];
    snprintf(b, sizeof(b), "%llu", (unsigned long long)v.as<uint64_t>());
    out += b;
  } else {
    encode_double(out, v.as<double>());
  }
}

String encode(JsonVariantConst v) {
  String out;
  encode_value(out, v);
  return out;
}

}  // namespace pyjson
