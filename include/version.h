#pragma once
#include <esp_app_desc.h>
#include <stdio.h>

// Flasher firmware version (milestone-based until the first release).
#define FLASHER_VERSION "0.6.0"

// Build id: the first 4 bytes of the app ELF's SHA-256, which esptool writes into every image's app
// description. (The description's date/time are those of the prebuilt framework, not of our build.)
inline const char *build_id(const esp_app_desc_t *d, char out[9]) {
  snprintf(out, 9, "%02x%02x%02x%02x", d->app_elf_sha256[0], d->app_elf_sha256[1], d->app_elf_sha256[2],
           d->app_elf_sha256[3]);
  return out;
}
