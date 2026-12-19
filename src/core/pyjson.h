#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

// JSON text exactly as Python's json.JSONEncoder().encode() writes it: ", " and ": " separators,
// ensure_ascii escapes (\uXXXX, lower-case hex, surrogate pairs), floats in repr() form ("1.0").
// ExpressLRS's configurator writes the options and hardware fields this way, so producing the same
// bytes lets us check a patched image against a reference byte for byte (PLAN.md M3).
namespace pyjson {

String encode(JsonVariantConst v);

}  // namespace pyjson
