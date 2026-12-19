# ELRS Pocket Flasher: Build Plan

A handheld device built on the Elecrow 3.5" ESP32-S3 touch panel. It connects to an
ExpressLRS receiver's Wi-Fi, reads what the receiver is running, offers the firmware
versions that fit it, and flashes the one you pick. It keeps the binding phrase and
settings already on the receiver.

Every ELRS release is stored on the SD card, so flashing works without internet.

---

## 1. Research findings

ELRS has no formal public API. Everything below comes from reading the firmware source
(`src/lib/WIFI/devWIFI.cpp`, `src/lib/OPTIONS/options.cpp`,
`src/python/binary_configurator.py`, `UnifiedConfiguration.py`,
`upload_via_esp8266_backpack.py`) on `master` (4.2-dev) and `3.x.x-maintenance`, and from
probing the ELRS artifact server. That is enough to build a flasher.

### 1.1 Receiver Wi-Fi mode

| Item | Value |
|---|---|
| AP SSID | `ExpressLRS RX` (a TX module uses `ExpressLRS TX`). **Every receiver uses the same name** |
| AP password | `expresslrs` |
| Device IP | `10.0.0.1` |
| How it gets there | Automatically after `wifi-on-interval` (60 s by default) with no TX link, or from the ELRS Lua script ("Enable Wi-Fi") |
| How long it stays | From the source, the RX stays in Wi-Fi mode until it reboots. **To verify on hardware**; the network-hop fallback (§2.6) depends on it |
| Home-network mode | If the RX has home Wi-Fi credentials it joins that network instead and shows up through mDNS as `elrs_rx.local`. The `_http._tcp` TXT records carry `vendor=elrs`, `target`, `version`, `product`, `device`, `options` and `type=rx` |

### 1.2 HTTP endpoints we use

| Endpoint | Version | Purpose |
|---|---|---|
| `GET /target` | 3.x only | JSON with `target`, `version`, `product_name`, `lua_name`, `reg_domain`, `git-commit`, `module-type`, `radio-type`, `has-sub-ghz` |
| `GET /config` | 3.x and 4.x | 4.x moved identity into `settings`: `product_name`, `lua_name`, `target`, `version`, `git-commit`, `module-type`, `radio-type`, `reg_domain_low/high`, `custom_hardware`, `hardware_undefined`, `uidtype`. Also returns `options` and `config` (uid and so on) |
| `GET /options.json` | 3.x and 4.x | The live firmware options: `uid` (6 bytes, the bind), `domain`, `wifi-ssid`, `wifi-password`, `wifi-on-interval`, `rcvr-uart-baud`, `lock-on-first-connection`, `is-airport`, `flash-discriminator`, … |
| `GET /hardware.json` | 3.x and 4.x | The live hardware pin layout |
| `GET /firmware.bin` | 3.x and 4.x | Downloads the running firmware plus its 4 KB options/layout trailer. We use it to **back up** before flashing |
| `POST /update` | 3.x and 4.x | Multipart upload with field name `data` and header **`X-FileSize: <bytes>`** (required, passed to `Update.begin`). An optional form field `force=1` skips the target check. The reply is JSON: `{"status":"ok"\|"error"\|"mismatch","msg":"…"}` |
| `GET /forceupdate?action=confirm` | 3.x and 4.x | After a `mismatch` reply, commits the image already uploaded. Any other `action` aborts it |
| `GET /reboot` | 3.x and 4.x | Reboots the RX |

**Target safety check (how the RX rejects the wrong firmware):** while receiving the
image, the RX scans for `\xBE\xEF\xCA\xFE` followed by its own target name, e.g.
`UNIFIED_ESP8285_2400_RX`. If it finds no match it replies `mismatch` and shows the name
it did find. If the first byte is `0x1F` (gzip) the check is skipped, so **for ESP8285
the flasher has to run this check itself**.

### 1.3 Where firmware comes from

- **Release index:** `https://artifactory.expresslrs.org/ExpressLRS/index.json` maps
  `tags` and `branches` to commit hashes. As of 2026-12-18 there are **36 tags: 29
  stable** (3.0.0 → 4.1.0) **and 7 RCs** (latest 4.2.0-RC1).
- **Firmware bundle:** `https://artifactory.expresslrs.org/ExpressLRS/<hash>/firmware.zip`,
  22 MB (3.5.3) to 29 MB (4.1.0). The server **supports HTTP Range requests** (it returns
  206). That lets a download resume, and lets the flasher fetch a single zip entry (about
  1 MB) when it needs to.
- Bundle layout (the same in 3.5.x and 4.1.x):
  ```
  firmware/FCC/Unified_<MCU>_<BAND>_RX/firmware.bin     (ESP32 adds bootloader/partitions/boot_app0; not needed for OTA)
  firmware/LBT/Unified_<MCU>_<BAND>_RX/firmware.bin     (EU LBT build, 2.4 GHz / LR1121 only)
  firmware/FCC|LBT/Unified_<MCU>_<BAND>_TX/...           (TX builds: stored, not used)
  firmware/hardware/targets.json                         (~145 KB; every vendor/device)
  firmware/hardware/RX/<layout_file>.json                (pin layouts)
  firmware/hardware/logo/*.bin                           (TX-only boot logos)
  ```
  MCU is one of `ESP8285`, `ESP32`, `ESP32C3`, `ESP32S3`. BAND is one of `2400`, `900`,
  `LR1121`. Zip entries use deflate with CRC32 per entry, so corruption is caught when an
  entry is inflated.
- The 4.1.0 `targets.json` lists **192 RX products** on the platforms
  `esp8285, esp32, esp32-c3, esp32-s3, stm32`. Each entry looks like this:
  ```json
  "betafpv.rx_900.nano": {
    "product_name": "BETAFPV 900MHz Nano RX", "lua_name": "BFPV Nano 900RX",
    "layout_file": "Generic 900.json", "overlay": {…optional…},
    "upload_methods": ["uart","wifi","betaflight"], "min_version": "3.0.0",
    "platform": "esp8285", "firmware": "Unified_ESP8285_900_RX",
    "prior_target_name": "BETAFPV_Nano_900_RX"
  }
  ```

### 1.4 Turning a generic binary into a flashable image

This is what `binary_configurator.py` does. We port it to C++.

1. Find the end of the app image (`findFirmwareEnd`):
   - Byte 0 must be `0xE9`. If `segments == 2` it is an ESP8285 image; jump to `0x1000`
     and re-read the header there.
   - Otherwise start at offset 24. Walk `segments` × `(addr:u32, size:u32)` + data.
   - `pos = (pos + 16) & ~15`. For non-8285 images also add `+32` (the SHA-256 digest).
2. At `pos`, write:
   - `product_name`, NUL-padded to **128** bytes
   - `lua_name`, NUL-padded to **16** bytes
   - options JSON, NUL-padded to **512** bytes
   - hardware layout JSON (layout file merged with the target's `overlay`), NUL-padded to **2048** bytes
   - optional logo bytes (`logo_file`)
   - if the target has `prior_target_name`: `\xBE\xEF\xCA\xFE` + `PRIOR_TARGET_NAME.upper()` + `\0`
     (this lets a receiver that came with a pre-unified target name accept the image)
3. **ESP8285 only:** gzip the patched image and upload it as `firmware.bin.gz`. The 1 MB
   flash cannot hold two uncompressed images.
4. **ESP32 / C3 / S3:** upload the patched `firmware.bin` as-is. OTA writes only the app
   partition.

**Options precedence on boot (`options.cpp`):** if the flash trailer's `flash-discriminator`
equals the one in the stored `/options.json`, the stored file wins. Otherwise the flash
trailer wins. So we copy the RX's current `/options.json` into the trailer with a **new
random discriminator**, which is what the Configurator does. The bind, domain, home Wi-Fi
and baud survive the update.

**Binding phrase → UID:** `md5('-DMY_BINDING_PHRASE="' + phrase + '"')[0:6]`, or the
literal form when the phrase is 4–6 comma-separated bytes. **The RX stores only these 6
UID bytes, never the phrase**, so the phrase cannot be read back from a receiver.

### 1.5 Hardware (Elecrow DLE06235B)

| | |
|---|---|
| MCU | ESP32-S3 N16R8: **16 MB flash, 8 MB OPI PSRAM** |
| Display | 3.5" IPS 320×480, **ST77922 over QSPI** (IO9–14, CS IO10, backlight IO41) |
| Touch | Built into the ST77922 (TDDI) at I²C **0x55**, IO38/39, RST IO48, INT IO47. Shares the bus with the ES8311 audio codec (0x18) |
| Storage | **microSD over 4-bit SDMMC** (CLK 5, CMD 4, D0 6, D1 7, D2 2, D3 3), no card-detect pin. **Must be FAT32**: exFAT is compiled out of this core's FatFs (`FF_FS_EXFAT 0`). The current 64 GB card is FAT32 and works |
| Power | 3.7 V LiPo with charging (500 mA), battery sense on IO8 |
| Other | RGB LED IO40, speaker amp (I²S), mic, USB-C (native USB-CDC), UART and I²C JST headers |
| Vendor support | Arduino samples on the Elecrow wiki / Google Drive. No GitHub repo. **Same board as the LCDwiki ES3C35P** (Hosyond); community drivers for it are in `src/board/` (see `THIRD_PARTY.md`) |
| **Confirmed on the unit (esptool, 2026-12-18)** | ESP32-S3 (QFN56) rev v0.2, **8 MB embedded PSRAM** (octal, ESP32-S3R8), **16 MB quad flash** (mfr 0x5e, dev 0x4018), 40 MHz crystal, USB mode USB-Serial/JTAG. PlatformIO: `board_build.arduino.memory_type = qio_opi`, `board_upload.flash_size = 16MB` |

### 1.6 Findings on real hardware (M1, 2026-12-18)

- **Joining at close range needs low TX power.** With the panel next to a RadioMaster ER6 (ESP32
  RX), joining at full power (19.5 dBm, b/g/n or g/n) failed with reason 2 `AUTH_EXPIRE`, and once
  with 15 `4WAY_HANDSHAKE_TIMEOUT`. At **8.5 dBm (g/n)** it joins in about 1.2 s. `wifi_manager`
  tries 8.5 dBm → 2 dBm → 19.5 dBm b/g/n → 19.5 dBm g/n (two passes, early abort after two
  disconnects) and remembers what worked. 802.11g/n-only also suits ESP8285 receivers, whose AP is
  11n-only (`WiFi.setPhyMode(WIFI_PHY_MODE_11N)` in ELRS `devWIFI.cpp`, at 13.5 dBm). Core 3's
  minimum security is lowered to WPA-PSK.
- **The RX stays in Wi-Fi mode while we are away** (`away 20`: rescan and rejoin in 5.2 s). This
  confirms the network hop in §2.6.
- **3.x `/target`:** `version` is `"3.3.1 (e051b8)"` (the commit inside the version string) and
  `git-commit` is empty; `radio-type` is absent on 3.3.1. We split the version from the commit.
- **Options without a UID:** this receiver's `/options.json` has no `uid` (no binding phrase was
  flashed). A traditional bind is stored in the RX config, not the options. In M4, read `/config`
  on 3.x as well to see a traditionally bound UID, and make sure flashing with no UID leaves it intact.
- **Backups are not official builds:** the RX's 3.3.1 image (factory or locally built) is 400 bytes
  longer than the official `Unified_ESP32_2400_RX` 3.3.1 FCC build and doesn't match LBT either. So
  we verify backups with the **ESP32 image's own SHA-256 digest** (`inspect` → "Image digest: OK"),
  not against artifactory. The ESP32 app descriptor is the generic `arduino-lib-builder` one and can't
  identify builds.
- **Performance:** HTTP from the RX is about 280 KB/s (1 MB backup in 3.6 s); identify takes 35 ms.
- **The `findFirmwareEnd` port works** (`core/firmware_image`): on the backup it found the trailer
  and read the product, lua, options and hardware fields exactly. This is the base for M3's patcher.

### 1.7 Findings on real hardware (M2, 2026-12-18)

- **This board's radio gets worse as TX power rises**, on the home network too. At -63 dBm from
  the AP, a 1 MB HTTPS read ran at 178 KB/s at 8 dBm, 121 at 11, 61 at 13 and 30 at 15. At 19 dBm
  the TCP connect failed, and at 19.5 dBm the join failed with `AUTH_EXPIRE`. 2–8 dBm all give about
  160–180 KB/s. The likely cause is supply droop or self-interference on TX bursts. The home join
  now starts at **8.5 dBm** (then 13, 5, 17), the same as the receiver join.
- **Join by BSSID.** The home network has several APs on one SSID. Without a BSSID, the driver's
  fast scan joined a far AP (-84 dBm, 10 KB/s). `join_internet` now picks the strongest scanned AP
  and passes its BSSID and channel to `WiFi.begin`.
- **Throughput ceiling:** the Arduino core's lwIP is built with `TCP_WND` = 5760 B, which caps one
  connection at about 200 KB/s. Measured: 9.4 MB zip in 35 s (216 KB/s). Full library (~36 releases,
  ~800 MB) is about 1–1.5 h once, resumable. To go faster (M6, optional): rebuild the IDF libs with
  a larger window via pioarduino `custom_sdkconfig`, or download with 2–3 parallel Range requests.
- **HTTPS roots:** the IDF 5.5 certificate-bundle format doesn't match what the Arduino core's
  bundled generator produces ("Failed to attach bundle"). We embed a small PEM set instead
  (`tools/make_root_ca.py` → `src/net/root_ca_pem.h`: GTS R1/R3/R4, ISRG X1/X2, SSL.com, USERTrust,
  DigiCert G2/G3, GlobalSign R46/E46; ~19 KB) and use `setCACert`. Artifactory chains to
  GTS Root R4 (via WE1). Regenerate if artifactory changes CA.
- **Hop speed:** `lib remote 4.1.0` (leave the RX, join home, read the zip's central directory, pull
  `targets.json` + one 1.19 MB `firmware.bin`, both CRC-checked) took 16.2 s plus a 1.2 s join.
- **SSID typed by the user may differ** from the broadcast name ("my home" vs `my_home`):
  matching is case-insensitive, and `wifi scan` lists the real names. The UI should pick from a scan.

### 1.8 Findings for M3 (patcher, 2026-12-18)

- **The trailer format is the same for receivers from 3.3.1 to 4.1.0.** The configurator bundled
  in each release zip (`firmware/flasher.pyz`) was compared for 3.3.1, 3.5.3 and 4.1.0: only
  RX-as-TX handling was added, which we don't use.
- **Release `firmware.bin` files run past the app image end** (3.3.1 ER6: 657 bytes past the
  trailer start; 4.1.0: a full trailer's worth). The configurator overwrites from the end, so the
  image is `max(file, end + trailer)` long. We do the same.
- **Byte-identical with the configurator:** `core/pyjson` writes JSON exactly as Python's
  `json.JSONEncoder` does (`", "`/`": "` separators, ensure_ascii, float repr). `tools/verify_patch.py`
  (our own Python port of `appendToFirmware`, using Python's json) gives the same SHA-256 as the
  device's `prep` for: ER6 3.3.1 (local library), ER6 4.1.0 (remote zip over the hop, 27.8 s in
  all) and AXIS Thor 3.3.1 (ESP8285, with `prior_target_name`). UIDs from phrases match Python for
  the md5 and literal forms (including "0001,2,3,4,5,6" and 3-item lists).
- **Gzip** uses the S3 ROM's `tdefl` (128 probes): 521 KB → 387 KB in 1.6 s; inflated again on the
  device before use. Python's gzip gets 381 KB; the size doesn't need to match.
- **The RX skips its target check for gzip uploads** (`*data == 0x1F` sets `target_seen`), so
  for ESP8285 our own check is the only one. `flash` refuses an image that doesn't contain
  `BEEFCAFE`+the RX's target (or a prior-target marker for it) unless `force` is given, and always
  refuses an ESP8285/ESP32 family mix.
- **Options carried over:** the RX's `/options.json` minus `customised`, with a new random
  `flash-discriminator`; the UID is kept (none on the ER6).

---

## 2. Product behaviour

### 2.1 Power-on

1. Bring up the display, the SD card and the firmware library index.
2. **Quiet library check:** if a saved internet network (home Wi-Fi or a phone hotspot) is
   in range, fetch `index.json` (a few KB). Queue any release not yet on the SD card for
   download in the background.
3. Show the **mode menu**: **Flash receiver** · Firmware library · Backups · Settings.
   The status bar shows battery, SD, and library state ("29 versions · up to date" /
   "Downloading 4.2.0 · 40 %").

The ESP32-S3 can join only one network at a time. **Entering Flash mode pauses any
background download**, which resumes from where it stopped the next time the device is on
internet Wi-Fi.

### 2.2 Flash receiver flow

```
 1. WAIT    Scan for "ExpressLRS RX" (stock password) and connect automatically.
            Screen: "Power on the receiver with your radio OFF. Wi-Fi starts after ~60 s."
            Keep re-scanning. With several, join the strongest and show RSSI.
 2. READ    GET /target (3.x) or /config (4.x) → product, version, target, radio, domain.
            GET /options.json (UID, settings) and /hardware.json. All kept in RAM.
 3. MATCH   Find the product in the local catalog (§2.3).
 4. PICK    Version list (§2.4). User taps a version.
 5. CONFIRM "Flash <product> from 3.5.3 → 4.1.0?" with any major-version warning.
 6. BIND    Binding-phrase screen (§2.5).
 7. FLASH   Backup (/firmware.bin → SD) → prepare image (§1.4) → own target check → POST /update.
            On "mismatch": show the RX's message → "Flash anyway" / "Cancel".
 8. VERIFY  Optional (setting, on by default): wait for the reboot (~60 s until RX Wi-Fi returns),
            reconnect, read /config → "Now running 4.1.0 ✔". Can be skipped with "Done".
            Then "Flash another receiver" or "Home".
```

If the chosen version is not in the library, step 7 first runs the **network hop** (§2.6).

### 2.3 Identification and matching

1. Read the identity from `/target`. If that returns 404, read `/config` → `settings`.
2. Read `version` (e.g. `3.5.3`, `4.1.0`) and `target` (e.g. `Unified_ESP32_2400_RX`, or
   a legacy name like `BETAFPV_Nano_900_RX`).
3. Match against the catalog of the *newest* version on the SD card (`*.rx_*.*`), in this
   order:
   1. `product_name` equal **and** `firmware` equal to the unified target
   2. `prior_target_name` equal to a legacy target name
   3. `firmware` equal only. Show the shortlist and let the user pick
   4. `hardware_undefined` / `product_name == "Unified"`: full list filtered by the
      MCU/band from `target`, with a warning
4. Choose the regulatory folder: for 2.4 GHz and LR1121, an EU-LBT domain on the RX means
   `LBT/`, otherwise `FCC/`. The user can override this in the confirm step, and set a
   default in Settings. For 900 MHz, `domain` lives in options and is carried over.
5. STM32 receivers (`platform: stm32`) cannot be flashed over Wi-Fi. Show "Not supported:
   use Betaflight passthrough or STLink".

### 2.4 Version list

The list is short (29 stable releases in total), so the rule is simple:

- **Show:** up to **5 stable versions below** the current one, **the current version**,
  and **every newer version** up to the latest.
- **Drop** versions below the product's `min_version`, and versions whose `targets.json`
  does not contain the product.
- **Release candidates:** show an RC only if it is newer than the latest stable release,
  or if "Show pre-releases" is on in Settings. Branches only in developer mode.
- **Current version not in the index** (a custom or dev build, e.g. `4.1.0-dev`): place it
  by its numeric part and label it "current (custom build)".
- **Badges:** ● Current · ★ Latest · ☁ Not downloaded (tapping it triggers the network hop).
- **Highlight** the latest stable release in the *current major version* as the
  recommended choice. Newer major versions are listed too, with a warning.
- **Major-version warning** (3.x ↔ 4.x): "Receiver and transmitter must be on the same major
  version (N.x). Update your TX module too."
  ⚠ Confirm the exact compatibility rules against the 4.0 release notes before shipping.

### 2.5 Binding phrase

The RX holds only a 6-byte UID (§1.4), so "confirming the phrase" means comparing UIDs:

1. Read the RX's UID from `/options.json` (`uid`). It may be absent if the RX was never
   given a phrase and was bound the traditional way.
2. Compute the UID of every **saved phrase** on the device and compare.
3. Show one of these:
   - "✔ Bound with your saved phrase '**my-quad-phrase**'"
   - "This receiver uses a binding ID that matches none of your saved phrases (UID 12:34:…)"
   - "This receiver has no binding phrase"
4. Choices (the first one is selected by default):
   - **Keep what's on the receiver.** Always safe; the UID is carried over unchanged.
     Not offered when the RX has no UID.
   - **Use a saved phrase.** Pick from the list.
   - **Enter a new phrase.** On-screen keyboard, with "Save this phrase".
   - **No phrase (traditional binding).** Only when the RX has no UID now.
5. The chosen UID goes into the options JSON written into the image (§1.4).

**Where phrases are kept:** in NVS on the ESP32-S3, with an optional label (e.g. "Main
radio"). That way they survive an SD-card swap and are not lying on the card in plain text.
They are added in Settings.

### 2.6 Firmware management

**Approach: a full copy of the library on the SD card, with a network hop as fallback.**

Every ELRS release ever made, both RX and TX, comes to **under 1 GB**
(36 × 22–29 MB). That is about 3 % of a 32 GB card. Flashing then never needs internet,
which matters most at the flying field.

**What is stored**
- Each release's `firmware.zip` exactly as published (TX builds included, unused).
- From each zip, a **slim catalog** (`catalog.json`, about 20 KB) holding only the RX
  products and the fields we use. The menus then load without opening the zips.
- At flash time, the device inflates `firmware.bin` and the layout JSON straight out of the
  zip on the SD card. Each entry's CRC32 is checked as it inflates.

**When it downloads**
- **Power-on check** (§2.1): new releases download in the background, about 30–60 s
  each on home Wi-Fi.
- **Firmware library screen:** shows what is stored and the space it uses. Buttons for
  "Check now", "Download all", "Download pre-releases", and per-version delete/re-download.
- **First fill:** about 900 MB done on the device. That takes roughly 15–30 min over
  HTTPS, depending on Wi-Fi, so it shows progress and resumes after power loss. *Optional
  shortcut:* copy the zips onto the card from a PC with a simple `curl` loop; the device
  builds the catalogs from whatever it finds on the card.
- Downloads go to `firmware.zip.part`. A resume sends a Range request
  (`bytes=<size>-`). When the zip's end-of-central-directory reads correctly, the file is
  renamed and its catalog built.

**Network hop (fallback for a version not stored, e.g. a brand-new RC)**
1. The RX's identity, options and hardware JSON are already in RAM.
2. Leave the RX's AP. Join a saved internet network (home Wi-Fi or phone hotspot).
3. Fetch only what is needed with Range requests: the zip's central directory,
   `firmware/<FCC|LBT>/<target>/firmware.bin` and the layout JSON. About 1 MB, a few seconds.
   Queue the full zip for a later background download.
4. Rejoin `ExpressLRS RX` (about 2–4 s) and continue at step 7.
5. If no internet network is in range, say so and offer the stored versions instead.

**Rejected alternatives**
- *Downloading at flash time as the main path:* needs internet in the one place it is
  often missing.
- *Being on the RX and the internet at the same time:* the S3 can join only one network.
  The only workaround is to make the RX join an AP the flasher creates, while the flasher
  also stays joined to home Wi-Fi. That rewrites the RX's saved Wi-Fi settings and depends
  on both networks sharing a Wi-Fi channel. Too intrusive and fragile.

### 2.7 Settings

- **Internet networks:** a list of SSID/password pairs (home, phone hotspot), kept in NVS.
- **Binding phrases:** a list of phrases with labels, kept in NVS (§2.5).
- **Preferences:** Show pre-releases · Default region (FCC/LBT) · Back up before flashing
  (on) · Verify after flashing (on) · Developer mode (branches).

### 2.8 Out of scope

- **STM32 receivers** (no Wi-Fi).
- TX modules, recovering a dead RX over UART, home-network (mDNS) mode, restoring a backup
  and backpack firmware: not planned (dropped 2026-12-19).

---

## 3. Software architecture

**Stack (in use):** PlatformIO with the pinned **pioarduino 55.03.311** platform =
**Arduino-ESP32 3.3.11 on ESP-IDF 5.5.5**, and **LVGL 9.5.0**. Large buffers, parsed JSON
and the LVGL heap live in PSRAM. HTTPS verifies against a small embedded set of root CAs (§1.7).
Board drivers (`src/board/`): ST77922 QSPI display and touch, LVGL port, backlight and
RGB LED, adapted from an MIT community starter. The SD card (IDF VFS at `/sdcard`) and
battery modules are our own.

Development happens directly on the device, with the serial console used for logs and
test commands until the touch UI exists.

```
src/
  main.cpp
  board/          display_st77922.*, touch.*, sd.*, battery.*, led.*   ← board bring-up (HAL)
  ui/             LVGL screens, on-screen keyboard, status bar
  net/
    WifiManager.*       – modes: RX-AP / Internet / Off; scan, auto-join, hop(); owns the single STA
  core/
    ElrsDevice.*        – identify(), getOptions(), getHardware(), backup(), upload(), confirm(), reboot()
    ReleaseIndex.*      – fetch/cache index.json; semver sort incl. -RCn
    FirmwareLibrary.*   – background download queue (resume, pause on mode switch), catalog build,
                          list/delete, storage stats
    ZipReader.*         – EOCD + central directory; inflate one entry (ROM tinfl / miniz) with CRC check.
                          Two sources: SD file, or HTTP Range (for the hop)
    Catalog.*           – slim per-version RX catalog; match(); compatible versions
    VersionPicker.*     – the §2.4 rules → list of entries with badges
    FirmwarePatcher.*   – findFirmwareEnd(), appendTrailer(), checkTargetName()
    Gzip.*              – gzip encode (miniz tdefl) for ESP8285 images
    Binding.*           – phrase→UID (mbedtls md5), compare, NVS phrase store
    Settings.*          – NVS store
  console/        serial test commands (scan, identify, fetch, patch, flash, …) used during bring-up
```

**SD card layout**
```
/elrs/library/index.json                    (cached release index + fetch time)
/elrs/library/<version>/firmware.zip        (exactly as published; .part while downloading)
/elrs/library/<version>/catalog.json        (slim RX catalog built from the zip)
/elrs/library/<version>/meta.json           (hash, size, complete flag, downloaded-at)
/elrs/backups/<product>_<oldver>_<yyyymmdd-hhmm>.bin
/elrs/log.txt
```

### 3.1 UI screens (320×480 portrait)

1. **Home:** Flash receiver · Firmware library · Backups · Settings. Status bar shows
   battery, SD and library state.
2. **Waiting for receiver:** spinner, a 60-second hint, signal strength once found, "Cancel".
3. **Receiver info:** product, current version, target, radio, region, binding status, and
   home Wi-Fi set yes/no. "Choose firmware" button.
4. **Version list:** §2.4 entries with ● ★ ☁ badges, the recommended row highlighted, and
   the FCC/LBT toggle where relevant.
5. **Confirm:** "3.5.3 → 4.1.0" with any major-version warning. "Continue" / "Back".
6. **Binding:** the §2.5 status line and choices, with the on-screen keyboard for a new phrase.
7. **Flashing:** steps Backup → Prepare → (Download) → Upload with a progress bar, then
   the mismatch dialog when needed.
8. **Done / Verify:** "Waiting for receiver to restart…" → "Now running 4.1.0 ✔".
   "Flash another" / "Home".
9. **Firmware library:** versions with size and status, storage used, and the controls from §2.6.
10. **Backups:** list of backups on the SD card (kept on the card; no restore).
11. **Settings:** networks, binding phrases, the preferences from §2.7, and an About page.

---

## 4. Milestones

All work happens on the device. The serial console drives each layer before the UI exists.

| # | Milestone | Done when |
|---|---|---|
| **M0** | **Board bring-up** (highest risk) | LVGL demo running on the ST77922 over QSPI with touch; SD read/write; battery reading. **Status 2026-12-18:** flashed. Serial confirms display OK, touch OK, 8 MB PSRAM, 64 GB FAT32 card mounted, 1 MB SD test OK (write 3.7 MB/s, read 1.5 MB/s), battery 4.1 V. Visual check of colors and touch pending. Factory flash backed up to `backup/factory_flash_16MB.bin`. |
| **M1** | **Talk to a receiver** | `WifiManager` auto-joins `ExpressLRS RX`; `ElrsDevice` identifies 3.x and 4.x receivers, reads options and hardware JSON, and saves a backup to SD. Confirms §1.1–1.2 on real hardware, including whether the RX stays in Wi-Fi mode while we are away. **Status 2026-12-18: working for a 3.x ESP32 receiver** (RadioMaster ER6, 3.3.1): read in 4.1 s, backup of 1 MB in 3.6 s with the image digest verified, and the hop test passed (the RX stayed in Wi-Fi mode while we were away for 20 s). Still to test: a 4.x receiver (`/config` path) and an ESP8285 receiver. See §1.6 for the findings. |
| **M2** | **Firmware library** | `ReleaseIndex` + `FirmwareLibrary` download zips to SD with resume; `ZipReader` inflates entries with CRC check; catalogs are built. Range fetch of a single entry works for the hop. **Status 2026-12-18: working.** Index of 36 releases (29 stable, 7 RC) fetched and cached; 3.3.1 downloaded with resume after a cancel (216 KB/s) and indexed (107 RX products); `lib match` finds the ER6 exactly (product + firmware); remote fetch of a 4.1.0 image in 16 s. Full `lib sync` not run yet (≈1–1.5 h). See §1.7. **2026-12-19: the library keeps less** (all the user's gear runs 4.x): every stable of the newest major, pre-releases newer than the newest stable, and only the last release of the major before (`library::wanted`; today 4.0.0, 4.0.1, 4.1.0, 4.2.0-RC1, 3.6.4, about 150 MB). Older releases are still listed and download when picked. `lib prune [go]` and Library > Remove old versions delete stored ones outside that set (11 removed, 242 MB). |
| **M3** | **First flash** | `FirmwarePatcher` + `Gzip` + upload. Flash an ESP32 RX from console commands; the bind is kept and `/config` shows the new version. One-time check: the patched image saved to SD matches the official `binary_configurator.py` output for the same inputs and a fixed `--flash-discriminator`. **Status 2026-12-18: image preparation done and verified** byte for byte against the reference (§1.8) for ESP32 and ESP8285, local and remote. Console: `prep <v> [product] [fcc|lbt]`, `flash [force] [nobackup]` (identity re-check, own target check, backup first), `confirm`/`abort` for the RX's mismatch dialog, `verify` (waits for the RX Wi-Fi after reboot). **First flash done 2026-12-18:** ER6 reflashed with official 3.3.1 (backup first, 1 MB upload in 9.5 s, RX answered "Update complete"; `verify` saw its Wi-Fi back after 58 s). A fresh backup shows the official app image (sha256 `1fcadb30…`, end 1039200, digest OK; the factory build was 400 B longer), our new flash-discriminator, and the same options and hardware layout. **3.x → 4.x done 2026-12-19:** ER6 3.3.1 → 4.1.0 over the hop (prep 27 s, sha256 matched the reference; backup, 1.19 MB upload in 7.7 s, no target mismatch; Wi-Fi back after 64 s; `/config` reports 4.1.0, "Not Bound"; options carried over, 4.x added `dji-permanently-armed`). User confirmed the ER6 then bound (traditional bind) and linked with their transmitter. A flash *from* 4.x was done from the touch UI (M5). (The 4.x `Domain:` display glitch is fixed.) |
| **M4** | **Version and bind logic** | `VersionPicker` (§2.4) and `Binding` (§2.5) with NVS phrase storage. **Status 2026-12-19: code done, partly tested.** `core/version_picker` (rules checked with `versions [rc] as <v>` for 3.0.0, 3.3.1, 3.5.3, 4.1.0, 4.2.0-RC1 and a custom 3.4.0-dev); `core/binding` + phrases in NVS (`phrase`, UIDs match the Python vectors; phrases are never echoed or logged); `binding keep|none|saved <n>|new <phrase>` feeds `prep`. The receiver's in-use UID comes from `/config` (`config.uid`, plus `uidtype` on 4.x and late 3.x), because a traditional bind, loan or web-UI phrase is not in `/options.json`. Flash rules from ELRS `RxConfig::CheckUpdateFlashedUid`: no UID in the image leaves the bound UID alone; a UID with a new discriminator replaces it. So "keep" writes no UID for a traditional bind, the flashed UID when that is in use, and the in-use UID when a traditional rebind overrode the flashed one; "no phrase" is refused when a phrase is flashed (it would not unbind). **Bind read tested on the ER6 (4.1.0)**: `uidtype` Bound, an in-use UID with bytes 0..1 zero, no flashed UID. A traditional bind carries only UID bytes 2..5 (ELRS `OnELRSBindMSP` zeroes 0..1, and the link seed uses only 2..5), so phrases are matched on bytes 2..5. `prep` with keep (no UID) and with a saved phrase (UID set) both matched the reference sha256. |
| **M5** | **Touch UI** | Every screen in §3.1, with error states: no receiver found, wrong network, RX drops mid-upload, SD missing, version not stored and no internet. **Status 2026-12-19: screens built** (`src/ui/ui.cpp`, LVGL dark theme, Montserrat 14/16/20/28): Home, Find receiver (`read wait` keeps scanning), Receiver, Choose firmware (picker badges, FCC/LBT), Confirm (warnings), Binding (keep / saved / new phrase with keyboard / none), Flashing (steps, progress, mismatch dialog), Done, Firmware library (download one, get all, update list, stop), Backups, Settings (Wi-Fi, phrases, preferences, log, about). `app/session` carries stage/progress/receiver/version list from the jobs task to the UI; `go <version> [fcc|lbt]` runs prepare, backup, upload and verify as one job; preferences (backup, verify, pre-releases) in NVS. Debug console: `shot` streams the screen (tools/shot2png.py makes a PNG) and `tap x y` injects a touch, so screens are checked from the PC. Checked by screenshot: every screen up to Binding with the ER6, the keyboard (typed phrase UID matched Python). **First flash from the touch UI 2026-12-19:** ER6 4.1.0 → 4.1.0 (remote), user typed a new binding phrase on the panel's keyboard and saved it; backup 4.3 s, upload 8.3 s, back after 64 s, Done screen "Now running 4.1.0". Re-read: in-use UID = flashed UID (bytes 2..5 equal its earlier traditional bind, i.e. the transmitter's phrase), status "Bound with your saved phrase". |
| **M6** | **Background and polish** | Power-on library check with background downloads and pause/resume; network hop; post-flash verify; logs to SD; flashing blocked below ~3.5 V battery; beeps/LED; OTA self-update for the flasher; enclosure. **Status 2026-12-19 (flasher 0.6.0):** *Background library:* `jobs` has one background slot; `lib auto` is armed at boot (and when a Wi-Fi network is added): joins a saved network if one is in range, refreshes the index and downloads what is missing (stable + RCs newer than the latest stable), stops below 1 GB free. A foreground command pre-empts it and the flash-flow screens hold it off; the download stops at a chunk boundary and resumes from its `.part` (tested: pause at 6.9 MB, resume from there; held during Find receiver, resumed on Home). Progress on the home screen and a download icon in the header; Stop in the library drops it for the session. *Logs:* every log line, timestamped (UTC once NTP has set the clock), goes to `/elrs/log.txt`, rotated to `log.1.txt` at 1 MB; `sdlog` prints the tail. Repeated receiver scans are logged once. *Battery:* `flash` refuses below 3.5 V; Confirm warns below 3.6 V and disables Continue below 3.5 V. *Self-update:* `update` installs `/elrs/update/flasher.bin` (a PlatformIO `firmware.bin`) into the other OTA slot after checking it is an image of this app, `Update.end()` checks its hash, then restarts; About shows the file's build and an Install button. `update export` writes the running image to the card. Tested: export, install, restart into app1. Builds are identified as `FLASHER_VERSION` + build id (first 4 bytes of the app ELF SHA-256); the IDF app description's date is the prebuilt framework's, not ours. *LED:* blue working, red after a failure, green on a receiver. *Not done:* the enclosure (spec in `ENCLOSURE.md`, for the CAD design). Beeps were dropped (2026-12-19). Already present from earlier milestones: network hop (§2.6) and post-flash verify. |
| **M7** | **Battery management** | The flasher runs from a LiPo in its enclosure. Agreed defaults (2026-12-19), built without current measurements (no meter): screen 70 %, dim to 20 % after 30 s idle, screen off after 2 min (first touch only wakes), light sleep after 5 min (touch or BOOT wakes), power off (deep sleep) after 30 min (BOOT wakes, a fresh boot), Wi-Fi radio off 60 s after the last job (kept while a UI flow holds the receiver, until 2 min unused), CPU 80 MHz after 30 s idle / 240 MHz for jobs and touch, speaker amp held off, background library downloads only on external power or at 60 % or more, automatic power off below 3.30 V for 15 s (never mid-job), no flashing below 3.5 V, battery % from the quiet voltage (frozen under load). Board facts: TP4054 charger (500 mA, no status pins), battery sense IO8 (100K/100K), touch is part of the panel (TDDI), so the panel is left running while the backlight is off and is put to sleep only at power off; touch INT IO47 (not an RTC pin), BOOT IO0 (RTC, ext0 wake). The prebuilt IDF libs have `CONFIG_PM_ENABLE` off, so frequency changes and light sleep are manual. **Done:** `src/app/power.*` (UI-thread loop; Wi-Fi and clock decisions run on the jobs task between jobs), Settings > Screen brightness slider and Power off, charge symbol in the header on external power, console `power` status. External power = USB-JTAG SOF seen (debounced 5 s) or cell at 4.15 V or more; plugging in re-arms the library download. Nothing sleeps on external power. Checked on USB: dim at 30 s, 80 MHz at 30 s, radio off at 60 s, screen off at 2 min, serial tap wakes it, slider. **Checked on battery:** Settings > Power off, then BOOT starts it again ("woke by BOOT button"). **Still to check on battery:** light sleep at 5 min and wake by touch and by BOOT; whether touch still works with the backlight off. The power test was removed (no meter). |

---

## 5. Risks and mitigations

| Risk | Mitigation |
|---|---|
| ST77922 is an uncommon controller; there may be no ready `esp_lcd` driver | Use Elecrow's sample driver as-is in M0; budget time to port it under LVGL's flush callback |
| RX leaves Wi-Fi mode (or reboots) during a network hop | **Checked in M1: it stays** (3.3.1 ESP32 RX, 20 s away). Still handled: if the AP is gone, show "Power-cycle the receiver and wait 60 s" and resume from the identity already in RAM |
| Several receivers powered at once (they share one network name) | Join the strongest signal and show product + RSSI on the info screen before anything is flashed |
| Gzip compression on the S3 (only the inflate side is in ROM) | Bundle miniz's `tdefl` (about 30 KB of code; uses PSRAM). The output does not need to match Python's byte for byte, only to decompress correctly on the ESP8266 `Updater` |
| Target mismatch on legacy/factory-flashed receivers | Append `prior_target_name` exactly as the Configurator does; still expose the RX's mismatch dialog and "Flash anyway" |
| Bricking an RX through a bad image | Run our own target check, and keep size limits (options ≤ 512 B, layout ≤ 2048 B). Back up through `/firmware.bin` before each flash. ESP32 OTA checks the image before it switches the boot partition. For ESP8285, the UART recovery in v2 |
| A partial or corrupt download in the library | `.part` files plus an end-of-central-directory check before a version counts as stored; CRC32 checked on every inflate; re-download from the library screen |
| ELRS changes the zip layout or endpoints | Detect by probing (`/target` → `/config`); key all paths off each version's own `targets.json`; log unknown fields |
| Artifactory blocks Range requests or rate-limits | The full-zip download does not need Range (only resume and the hop do); downloads are paced and retried |
| `/options.json` holds the home Wi-Fi password in plain text | Keep it only in RAM during a flash; never log it; backups are already ELRS's own format |

---

## 6. Before we start coding

1. A microSD card of 32 GB or more. FAT32 is simplest; exFAT works too.
2. A 3.7 V LiPo with a 1.25 mm JST, if the device should run untethered.
3. Your home Wi-Fi (and phone hotspot), and binding phrases, entered in Settings.
4. A receiver for testing (the ER6, ESP32-based).
5. Elecrow's Arduino sample for this board (wiki resources folder). This is the starting
   point for M0.
