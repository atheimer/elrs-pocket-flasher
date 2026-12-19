#include "board/sd_card.h"
#include <Arduino.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <driver/sdmmc_host.h>
#include <esp_vfs_fat.h>
#include <sdmmc_cmd.h>
#include <diskio_sdmmc.h>
#include <esp_heap_caps.h>
#include "board_config.h"

namespace sd_card {

static sdmmc_card_t *s_card;
static volatile bool s_mounted;
static volatile uint32_t s_mount_count;
static volatile float s_free_gb, s_total_gb;
static char s_status[48] = "No card";
static char s_name[8] = "";

static void update_space() {
  char drive[3] = {(char)('0' + ff_diskio_get_pdrv_card(s_card)), ':', 0};
  FATFS *fs;
  DWORD free_clusters;
  if (f_getfree(drive, &free_clusters, &fs) != FR_OK) return;  // scans the FAT: slow once on big cards
  const double gb = 1024.0 * 1024.0 * 1024.0;
  const double cluster = (double)fs->csize * 512;
  s_free_gb = free_clusters * cluster / gb;
  s_total_gb = (fs->n_fatent - 2) * cluster / gb;
  snprintf(s_status, sizeof(s_status), "%.1f GB free of %.1f GB", (float)s_free_gb, (float)s_total_gb);
}

static esp_err_t mount() {
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.max_freq_khz = SD_FREQ_KHZ;
  sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
  slot.width = 4;
  slot.clk = (gpio_num_t)SD_PIN_CLK;
  slot.cmd = (gpio_num_t)SD_PIN_CMD;
  slot.d0 = (gpio_num_t)SD_PIN_D0;
  slot.d1 = (gpio_num_t)SD_PIN_D1;
  slot.d2 = (gpio_num_t)SD_PIN_D2;
  slot.d3 = (gpio_num_t)SD_PIN_D3;
  esp_vfs_fat_mount_config_t cfg = {};
  cfg.format_if_mount_failed = false;  // never erase a user's card
  cfg.max_files = SD_MAX_FILES;
  cfg.allocation_unit_size = 16 * 1024;
  esp_err_t err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot, &cfg, &s_card);
  if (err != ESP_OK) s_card = nullptr;
  return err;
}

static void mount_task(void *) {
  esp_err_t last_err = ESP_OK;
  for (;;) {
    if (s_mounted && sdmmc_get_status(s_card) != ESP_OK) {  // card pulled
      s_mounted = false;
      esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, s_card);
      s_card = nullptr;
      strlcpy(s_status, "No card", sizeof(s_status));
      s_free_gb = 0;
      s_total_gb = 0;
      Serial.println("[sd] card removed");
    }
    if (!s_mounted) {
      esp_err_t err = mount();
      if (err == ESP_OK) {
        strlcpy(s_name, s_card->cid.name, sizeof(s_name));
        mkdir(SD_MOUNT_POINT "/elrs", 0775);
        update_space();
        s_mount_count = s_mount_count + 1;
        s_mounted = true;
        Serial.printf("[sd] mounted '%s' %s, %u MHz, %s\n", s_name, s_status,
                      (unsigned)(s_card->max_freq_khz / 1000),
                      (s_card->ocr & SD_OCR_SDHC_CAP) ? "SDHC/SDXC" : "SDSC");
      } else if (err != last_err) {
        // ESP_FAIL: a card answered but has no FAT filesystem it can read (often exFAT on 64 GB+).
        // Timeouts: no card.
        if (err == ESP_FAIL)
          strlcpy(s_status, "Mount failed (exFAT? needs FAT32)", sizeof(s_status));
        else
          strlcpy(s_status, "No card", sizeof(s_status));
        Serial.printf("[sd] mount: %s (%s)\n", esp_err_to_name(err), s_status);
      }
      last_err = err;
    }
    vTaskDelay(pdMS_TO_TICKS(s_mounted ? 1000 : SD_RETRY_MS));
  }
}

void begin() { xTaskCreatePinnedToCore(mount_task, "sd_mount", 4096, nullptr, 1, nullptr, 0); }

bool mounted() { return s_mounted; }
uint32_t mount_count() { return s_mount_count; }
const char *status_text() { return s_status; }
float free_gb() { return s_free_gb; }
float total_gb() { return s_total_gb; }
const char *card_name() { return s_name; }

bool self_test(char *msg, size_t msg_len) {
  if (!s_mounted) {
    snprintf(msg, msg_len, "no card");
    return false;
  }
  const char *path = SD_MOUNT_POINT "/elrs/m0_selftest.bin";
  const size_t chunk = 32 * 1024, total = 1024 * 1024;  // 1 MB: about the size of one RX firmware
  uint8_t *buf = (uint8_t *)heap_caps_malloc(chunk, MALLOC_CAP_SPIRAM);
  uint8_t *rd = (uint8_t *)heap_caps_malloc(chunk, MALLOC_CAP_SPIRAM);
  if (!buf || !rd) {
    free(buf);
    free(rd);
    snprintf(msg, msg_len, "out of memory");
    return false;
  }
  for (size_t i = 0; i < chunk; i++) buf[i] = (uint8_t)(i * 31 + 7);

  bool ok = true;
  uint32_t t0 = millis();
  FILE *f = fopen(path, "wb");
  if (!f) ok = false;
  for (size_t done = 0; ok && done < total; done += chunk) ok = fwrite(buf, 1, chunk, f) == chunk;
  if (f) fclose(f);
  uint32_t t_write = millis() - t0;

  t0 = millis();
  f = ok ? fopen(path, "rb") : nullptr;
  if (!f) ok = false;
  for (size_t done = 0; ok && done < total; done += chunk)
    ok = fread(rd, 1, chunk, f) == chunk && memcmp(rd, buf, chunk) == 0;
  if (f) fclose(f);
  uint32_t t_read = millis() - t0;
  remove(path);
  free(buf);
  free(rd);

  if (ok)
    snprintf(msg, msg_len, "1 MB OK: write %.0f KB/s, read %.0f KB/s", 1024000.0f / max<uint32_t>(t_write, 1),
             1024000.0f / max<uint32_t>(t_read, 1));
  else
    snprintf(msg, msg_len, "write/read/compare FAILED");
  return ok;
}

}  // namespace sd_card
