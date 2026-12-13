#!/usr/bin/env python3
"""
Generate 2-bit (4-level grayscale) anti-aliased bitmap fonts (`Gray2Font`) from
Google Fonts Inter (SIL Open Font License 1.1) for the Seeed reTerminal E1001.

Includes native French accented glyphs, degree sign, middot, typographic dashes,
and 7 weights/sizes tailored to the 800x480 4-gray UC8179 E-Ink panel.

Run:
    python tools/gen_inter_fonts.py
"""

import os
import tempfile
import urllib.request
from PIL import Image, ImageDraw, ImageFont

INTER_TTF_URL = "https://github.com/google/fonts/raw/main/ofl/inter/Inter%5Bopsz%2Cwght%5D.ttf"
OUT_HEADER = os.path.join(os.path.dirname(__file__), "..", "include", "fonts", "inter_fonts.h")

CODEPOINTS = sorted(set(list(range(0x0020, 0x007F)) + [
    0x00B0, # °
    0x00B7, # ·
    0x00C0, # À
    0x00C2, # Â
    0x00C7, # Ç
    0x00C8, # È
    0x00C9, # É
    0x00CA, # Ê
    0x00CB, # Ë
    0x00CE, # Î
    0x00CF, # Ï
    0x00D4, # Ô
    0x00D9, # Ù
    0x00DB, # Û
    0x00DC, # Ü
    0x00E0, # à
    0x00E2, # â
    0x00E7, # ç
    0x00E8, # è
    0x00E9, # é
    0x00EA, # ê
    0x00EB, # ë
    0x00EE, # î
    0x00EF, # ï
    0x00F4, # ô
    0x00F9, # ù
    0x00FB, # û
    0x00FC, # ü
    0x0152, # Œ
    0x0153, # œ
    0x2013, # –
    0x2019, # ’
    0x2022, # •
]))

# (C identifier, pixel_size, optical_size, weight, y_advance)
FONT_SPECS = [
    ("InterRegular11px", 12, 14, 500, 15),
    ("InterBold12px",    13, 14, 700, 16),
    ("InterRegular13px", 14, 14, 500, 18),
    ("InterRegular14px", 15, 14, 500, 19),
    ("InterBold14px",    15, 14, 700, 19),
    ("InterRegular16px", 17, 16, 500, 21),
    ("InterBold16px",    17, 16, 700, 21),
    ("InterRegular18px", 19, 18, 500, 23),
    ("InterBold18px",    19, 18, 700, 23),
    ("InterBold24px",    26, 24, 800, 32),
    ("InterBold28px",    30, 28, 800, 36),
]


def quantize_2bit(v: int) -> int:
    if v < 42:
        return 0
    if v < 118:
        return 1
    if v < 194:
        return 2
    return 3


def rasterize_font(ttf_path: str, name: str, px_size: int, opsz: int, weight: int, y_advance: int) -> str:
    font = ImageFont.truetype(ttf_path, px_size)
    font.set_variation_by_axes([opsz, weight])

    bitmaps = bytearray()
    glyphs = []

    for cp in CODEPOINTS:
        ch = chr(cp)
        adv = max(1, int(round(font.getlength(ch))))
        bbox = font.getbbox(ch, anchor="ls")
        if bbox is None or ch == " ":
            glyphs.append((cp, len(bitmaps), 0, 0, adv, 0, 0, ch))
            continue

        x0, y0, x1, y1 = bbox
        pad = 6
        cw = max(1, (x1 - x0) + pad * 2)
        ch_h = max(1, (y1 - y0) + pad * 2)
        bx = pad - x0
        by = pad - y0

        img = Image.new("L", (cw, ch_h), 0)
        draw = ImageDraw.Draw(img)
        draw.text((bx, by), ch, fill=255, font=font, anchor="ls")

        px = img.load()
        min_px, max_px = cw, -1
        min_py, max_py = ch_h, -1
        for yy in range(ch_h):
            for xx in range(cw):
                if quantize_2bit(px[xx, yy]) > 0:
                    if xx < min_px:
                        min_px = xx
                    if xx > max_px:
                        max_px = xx
                    if yy < min_py:
                        min_py = yy
                    if yy > max_py:
                        max_py = yy

        if max_px < min_px or max_py < min_py:
            glyphs.append((cp, len(bitmaps), 0, 0, adv, 0, 0, ch))
            continue

        gw = max_px - min_px + 1
        gh = max_py - min_py + 1
        x_off = min_px - bx
        y_off = min_py - by

        offset = len(bitmaps)
        acc = 0
        count = 0
        for yy in range(min_py, max_py + 1):
            for xx in range(min_px, max_px + 1):
                q = quantize_2bit(px[xx, yy])
                acc = (acc << 2) | q
                count += 1
                if count == 4:
                    bitmaps.append(acc)
                    acc = 0
                    count = 0
        if count > 0:
            bitmaps.append(acc << ((4 - count) * 2))

        glyphs.append((cp, offset, gw, gh, adv, x_off, y_off, ch))

    lines = []
    lines.append(f"const uint8_t {name}Bitmaps[] PROGMEM = {{")
    for i in range(0, len(bitmaps), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in bitmaps[i : i + 16])
        comma = "," if (i + 16) < len(bitmaps) else ""
        lines.append(f"    {chunk}{comma}")
    lines.append("};")
    lines.append("")
    lines.append(f"const Gray2Glyph {name}Glyphs[] PROGMEM = {{")
    for idx, (cp, off, gw, gh, adv, xoff, yoff, ch) in enumerate(glyphs):
        comma = "," if idx + 1 < len(glyphs) else " "
        disp = "'\\\\'" if ch == "\\" else (f"'\\''" if ch == "'" else ch)
        lines.append(
            f"    {{0x{cp:04X}, {off:5d}u, {gw:2d}, {gh:2d}, {adv:2d}, {xoff:3d}, {yoff:3d}}}{comma} // {disp}"
        )
    lines.append("};")
    lines.append("")
    lines.append(f"const Gray2Font {name} PROGMEM = {{")
    lines.append(f"    {name}Bitmaps, {name}Glyphs,")
    lines.append(f"    {len(glyphs)}u, {y_advance}")
    lines.append("};")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    print("Downloading Inter variable TTF into temp file...")
    data = urllib.request.urlopen(INTER_TTF_URL, timeout=30).read()
    with tempfile.NamedTemporaryFile(suffix=".ttf", delete=False) as tf:
        tf.write(data)
        ttf_path = tf.name

    try:
        out_parts = [
            "#pragma once",
            "#include \"hw/epd_gray4.h\"",
            "",
            "// Generated by tools/gen_inter_fonts.py from Inter (SIL Open Font License 1.1)",
            "// 2-bit (4-level grayscale) anti-aliased bitmaps with native French UTF-8 glyphs.",
            "",
        ]
        for spec in FONT_SPECS:
            name, px_size, opsz, weight, y_adv = spec
            print(f"  Rasterizing 2-bit 4-gray {name} ({px_size}px, wght={weight})...")
            out_parts.append(rasterize_font(ttf_path, name, px_size, opsz, weight, y_adv))
    finally:
        if os.path.exists(ttf_path):
            os.unlink(ttf_path)

    os.makedirs(os.path.dirname(os.path.abspath(OUT_HEADER)), exist_ok=True)
    with open(OUT_HEADER, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out_parts))
    print(f"Wrote {OUT_HEADER}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
