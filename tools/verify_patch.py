#!/usr/bin/env python3
"""Reference check for the on-device patcher (PLAN.md M3).

Builds the image for one product the way ExpressLRS's configurator does
(UnifiedConfiguration.appendToFirmware, identical for receivers from 3.3.1 to 4.1.0), straight
from a release zip, and prints its SHA-256. Compare with the hash the flasher's 'prep' prints.

  python3 -I tools/verify_patch.py <firmware.zip> <product-id> '<options json from prep>' [--lbt]

<options json> is the "options:" line 'prep' logs (the new options, including the
flash-discriminator). It is re-encoded with Python's json, as the configurator does.
"""
import gzip
import hashlib
import json
import struct
import sys
import zipfile


def find_firmware_end(data):
    magic, segments = data[0], data[1]
    assert magic == 0xE9, "no ESP image magic"
    is8285 = False
    if segments == 2:
        segments = data[0x1001]
        pos = 0x1000 + 8
        is8285 = True
    else:
        pos = 24
    for _ in range(segments):
        _, size = struct.unpack_from("<II", data, pos)
        pos += 8 + size
    pos = (pos + 16) & ~15
    if not is8285:
        pos += 32
    return pos, is8285


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    lbt = "--lbt" in sys.argv
    if len(args) != 3:
        sys.exit(__doc__)
    zpath, product_id, options_text = args
    z = zipfile.ZipFile(zpath)
    targets = json.loads(z.read("firmware/hardware/targets.json"))
    vendor, kind, model = product_id.split(".")
    config = targets[vendor][kind][model]

    fw = bytearray(z.read(f"firmware/{'LBT' if lbt else 'FCC'}/{config['firmware']}/firmware.bin"))
    end, is8285 = find_firmware_end(fw)
    out = bytearray(fw)

    def write_at(pos, b):
        if len(out) < pos + len(b):
            out.extend(b"\0" * (pos + len(b) - len(out)))
        out[pos:pos + len(b)] = b
        return pos + len(b)

    defines = json.JSONEncoder().encode(json.loads(options_text))
    pos = end
    pos = write_at(pos, (config["product_name"].encode() + b"\0" * 128)[:128])
    pos = write_at(pos, (config["lua_name"].encode() + b"\0" * 16)[:16])
    pos = write_at(pos, (defines.encode() + b"\0" * 512)[:512])
    d = "TX" if "_TX" in config["firmware"] else "RX"
    hardware = json.loads(z.read(f"firmware/hardware/{d}/{config['layout_file']}"))
    if "overlay" in config:
        hardware.update(config["overlay"])
    pos = write_at(pos, (json.JSONEncoder().encode(hardware).encode() + b"\0" * 2048)[:2048])
    if "logo_file" in config:
        pos = write_at(pos, z.read(f"firmware/hardware/logo/{config['logo_file']}"))
    if "prior_target_name" in config:
        pos = write_at(pos, b"\xBE\xEF\xCA\xFE" + config["prior_target_name"].upper().encode() + b"\0")

    print(f"product   {config['product_name']} ({config['firmware']}, {'LBT' if lbt else 'FCC'})")
    print(f"release   {len(fw)} bytes, trailer at {end}, image {len(out)} bytes")
    print(f"options   {defines}")
    print(f"sha256    {hashlib.sha256(out).hexdigest()}")
    if is8285:
        print(f"gzip      {len(gzip.compress(bytes(out)))} bytes with Python's gzip (ours may differ in size)")


if __name__ == "__main__":
    main()
