#pragma once
#include <ArduinoJson.h>
#include <esp_heap_caps.h>

// ArduinoJson allocator that keeps documents in PSRAM (targets.json alone is ~145 KB parsed).
struct SpiRamAllocator : ArduinoJson::Allocator {
  void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
  void deallocate(void *p) override { heap_caps_free(p); }
  void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
  static SpiRamAllocator *instance() {
    static SpiRamAllocator a;
    return &a;
  }
};

// Usage: JsonDocument doc(SpiRamAllocator::instance());
