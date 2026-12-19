#!/usr/bin/env python3
"""Turn the last screenshot in the serial bridge log into a PNG.

The panel streams a screen on the serial console command "shot" as base64 RGB565 lines between
"SHOT <w> <h>" and "SHOT END". Usage: shot2png.py <serial.log> <out.png>
"""
import base64
import struct
import sys
import zlib


def main(log_path, out_path):
    with open(log_path, "r", errors="replace") as f:
        lines = f.read().splitlines()
    start = max(i for i, l in enumerate(lines) if l.startswith("SHOT ") and l != "SHOT END" and l != "SHOT FAILED")
    w, h = map(int, lines[start].split()[1:3])
    data = bytearray()
    for l in lines[start + 1:]:
        if l == "SHOT END":
            break
        if l.startswith("[bridge]"):
            continue
        data += base64.b64decode(l)
    if len(data) != w * h * 2:
        sys.exit(f"got {len(data)} bytes, expected {w * h * 2}")
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        row = data[y * w * 2:(y + 1) * w * 2]
        for x in range(w):
            v = row[2 * x] | row[2 * x + 1] << 8  # RGB565 little-endian
            r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
            raw += bytes(((r * 527 + 23) >> 6, (g * 259 + 33) >> 6, (b * 527 + 23) >> 6))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b"")
    with open(out_path, "wb") as f:
        f.write(png)
    print(f"{out_path}: {w}x{h}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
