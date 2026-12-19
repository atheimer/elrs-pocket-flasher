# ELRS Pocket Flasher

A handheld ExpressLRS receiver flasher built on a 3.5" ESP32-S3 touch panel (Elecrow DLE06235B,
also sold as LCDwiki/Hosyond ES3C35P). It joins a receiver's Wi-Fi, reads what it is running,
offers the firmware versions that fit it, confirms the binding phrase and flashes it. Firmware is
kept on the SD card, so flashing works in the field without internet.

- Touch UI (LVGL): find receiver, choose firmware, binding (keep / saved / new phrase), flash,
  firmware library, backups, settings.
- Backs up the receiver's firmware before every flash and verifies after.
- Runs on a single-cell LiPo with screen dimming, sleep and low-battery shutdown.

## Build

PlatformIO with the pinned pioarduino platform (see `platformio.ini`):

```
pio run -t upload --upload-port /dev/ttyACM0
```

## Docs

- `PLAN.md`: research on the ELRS Wi-Fi update protocol, design and milestones.
- `ENCLOSURE.md`: enclosure spec for a 3D-printed case.
- `THIRD_PARTY.md`: third-party code and licenses.

## License

MIT, see `LICENSE`. Parts of `src/board/` are adapted from MIT-licensed code; see `THIRD_PARTY.md`.
