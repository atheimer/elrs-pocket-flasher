#pragma once
#include <stdint.h>
#include <stddef.h>

// microSD over 4-bit SDMMC, mounted with the IDF VFS at SD_MOUNT_POINT ("/sdcard").
// Mounting runs in a background task (a mount with no card blocks while it times out) and retries
// every SD_RETRY_MS. Once mounted, use plain stdio / POSIX paths under "/sdcard/...".
//
// FAT32 is supported. Whether exFAT (the factory format of 64 GB+ cards) mounts depends on the
// prebuilt core's FatFs config: M0 checks it. If not, reformat the card as FAT32.

namespace sd_card {

void begin();                 // start the mount task
bool mounted();
uint32_t mount_count();       // increments on every successful mount
const char *status_text();    // e.g. "28.9 GB free of 29.7 GB", "No card", "Mount failed (exFAT?)"
float free_gb();
float total_gb();
const char *card_name();      // CID product name, e.g. "SD32G"

// Write, read back and compare a small file in /sdcard/elrs. Returns true on success and puts a
// one-line result (including write/read speed) in msg.
bool self_test(char *msg, size_t msg_len);

}  // namespace sd_card
