#!/usr/bin/env python3
"""
Capture an 800x480 4-level grayscale framebuffer screenshot directly from the
Seeed Studio reTerminal E1001 over USB serial without altering battery behavior.

Usage:
    python tools/capture_screenshot.py [COM_PORT] [OUTPUT_PNG]
"""

import argparse
import struct
import sys
import time
import zlib
import serial


GRAY4_LUT = (16, 95, 196, 250)  # G_BLACK=0, G_DARK_GRAY=1, G_LIGHT_GRAY=2, G_WHITE=3


def write_gray_png(path: str, width: int, height: int, pixels: bytes) -> None:
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw_rows = bytearray()
    for y in range(height):
        raw_rows.append(0)  # Filter type 0 (None)
        start = y * width
        raw_rows.extend(pixels[start : start + width])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)
    idat = zlib.compress(bytes(raw_rows), level=6)
    png_bytes = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png_bytes)


def decode_rle_hex(hex_lines: list[str], width: int, height: int) -> bytes:
    expected_packed = (width * height) // 4
    packed = bytearray()
    joined = "".join(hex_lines).strip()
    if len(joined) % 4 != 0:
        raise ValueError(f"Unexpected hex stream length: {len(joined)}")

    for i in range(0, len(joined), 4):
        run = int(joined[i : i + 2], 16)
        val = int(joined[i + 2 : i + 4], 16)
        packed.extend([val] * run)

    if len(packed) != expected_packed:
        raise ValueError(f"Decoded {len(packed)} packed bytes, expected {expected_packed}")

    pixels = bytearray(width * height)
    p = 0
    for b in packed:
        pixels[p] = GRAY4_LUT[(b >> 6) & 0x03]
        pixels[p + 1] = GRAY4_LUT[(b >> 4) & 0x03]
        pixels[p + 2] = GRAY4_LUT[(b >> 2) & 0x03]
        pixels[p + 3] = GRAY4_LUT[b & 0x03]
        p += 4
    return bytes(pixels)


def main() -> int:
    parser = argparse.ArgumentParser(description="Capture 800x480 screenshot from reTerminal E1001")
    parser.add_argument("port", nargs="?", default="COM4")
    parser.add_argument("output", nargs="?", default="screenshot_latest.png")
    parser.add_argument("--timeout", type=float, default=65.0)
    parser.add_argument("--cmd", default="S", help="Serial command char: S, O, 1..6, R")
    args = parser.parse_args()

    ser = serial.Serial(args.port, 115200, timeout=0.2)
    try:
        # Reset ESP32-S3 cleanly via RTS pulse
        ser.dtr = False
        ser.rts = True
        time.sleep(0.15)
        ser.rts = False

        t0 = time.time()
        in_dump = False
        sent_req = False
        width, height = 800, 480
        hex_lines: list[str] = []

        while (time.time() - t0) < args.timeout:
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")

            if line.startswith("<<<SCREENSHOT_BEGIN"):
                parts = line.replace(">>>", "").split()
                if len(parts) >= 3:
                    width, height = int(parts[1]), int(parts[2])
                in_dump = True
                hex_lines = []
                continue

            if line.startswith("<<<SCREENSHOT_END>>>"):
                pixels = decode_rle_hex(hex_lines, width, height)
                write_gray_png(args.output, width, height, pixels)
                print(f"[CAPTURE] Saved {width}x{height} screenshot to {args.output}")
                return 0

            if in_dump:
                hex_lines.append(line.strip())
                continue

            print(line, flush=True)
            if "[BOOT #" in line and not sent_req:
                ser.write(args.cmd[0].encode("ascii"))
                ser.flush()
                sent_req = True
            elif "[OTA] Flashed" in line:
                # Re-arm screenshot request for post-OTA reboot
                sent_req = False
    finally:
        ser.close()

    print("[CAPTURE] Timed out waiting for screenshot dump.", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
