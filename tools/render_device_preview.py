#!/usr/bin/env python3
"""
Pixel-accurate 800x480 4-gray E1001 preview renderer using the actual 2-bit
anti-aliased `Gray2Font` tables in `include/fonts/inter_fonts.h` and exact
C++ layout geometry from `src/ui/dashboard.cpp` + `src/ui/icons.cpp`.

Generates all 7 hardware-faithful preview PNGs into `--out-dir` so UI edits can
be inspected visually before ever touching hardware.
"""

import argparse
from datetime import datetime
import math
import os
import re
from pathlib import Path
from PIL import Image

EPD_WIDTH = 800
EPD_HEIGHT = 480

G_BLACK = 0
G_DARK_GRAY = 1
G_LIGHT_GRAY = 2
G_WHITE = 3

PALETTE_RGB = [
    (16, 16, 16),    # G_BLACK (0)
    (95, 95, 95),    # G_DARK_GRAY (1)
    (196, 196, 196), # G_LIGHT_GRAY (2)
    (250, 250, 250), # G_WHITE (3)
]


def load_inter_fonts(header_path: Path):
    text = header_path.read_text(encoding="utf-8")
    bitmaps = {}
    for m in re.finditer(r"const uint8_t (\w+Bitmaps)\[\]\s+PROGMEM\s*=\s*\{(.*?)\};", text, re.S):
        name = m.group(1)
        bitmaps[name] = bytes(int(h, 16) for h in re.findall(r"0x([0-9A-Fa-f]{2})", m.group(2)))

    glyph_tables = {}
    for m in re.finditer(r"const Gray2Glyph (\w+Glyphs)\[\]\s+PROGMEM\s*=\s*\{(.*?)\};", text, re.S):
        name = m.group(1)
        entries = []
        for gm in re.finditer(
            r"\{\s*0x([0-9A-Fa-f]+),\s*(\d+)u?,\s*(\d+),\s*(\d+),\s*(\d+),\s*(-?\d+),\s*(-?\d+)\s*\}",
            m.group(2),
        ):
            entries.append(
                (
                    int(gm.group(1), 16),
                    int(gm.group(2)),
                    int(gm.group(3)),
                    int(gm.group(4)),
                    int(gm.group(5)),
                    int(gm.group(6)),
                    int(gm.group(7)),
                )
            )
        glyph_tables[name] = {cp: (off, w, h, xadv, xo, yo) for (cp, off, w, h, xadv, xo, yo) in entries}

    fonts = {}
    for m in re.finditer(
        r"const Gray2Font (\w+)\s+PROGMEM\s*=\s*\{\s*(\w+),\s*(\w+),\s*\d+u?,\s*(\d+)u?\s*\};",
        text,
        re.S,
    ):
        fname, bname, gname, yadv = m.groups()
        fonts[fname] = {
            "bitmaps": bitmaps[bname],
            "glyphs": glyph_tables[gname],
            "yAdvance": int(yadv),
        }
    return fonts


class Gray4Canvas:
    def __init__(self, w=EPD_WIDTH, h=EPD_HEIGHT):
        self.w = w
        self.h = h
        self.buf = bytearray([G_WHITE] * (w * h))

    def fill_screen(self, color):
        c = color & 0x03
        self.buf[:] = bytes([c]) * (self.w * self.h)

    def draw_pixel(self, x, y, color):
        xi = int(x)
        yi = int(y)
        if 0 <= xi < self.w and 0 <= yi < self.h:
            self.buf[yi * self.w + xi] = color & 0x03

    def get_pixel(self, x, y):
        xi = int(x)
        yi = int(y)
        if 0 <= xi < self.w and 0 <= yi < self.h:
            return self.buf[yi * self.w + xi]
        return G_WHITE

    def draw_fast_hline(self, x, y, w, color):
        if w <= 0 or y < 0 or y >= self.h:
            return
        x0 = max(0, int(x))
        x1 = min(self.w, int(x) + int(w))
        if x1 > x0:
            c = color & 0x03
            row = int(y) * self.w
            self.buf[row + x0 : row + x1] = bytes([c]) * (x1 - x0)

    def draw_fast_vline(self, x, y, h, color):
        if h <= 0 or x < 0 or x >= self.w:
            return
        y0 = max(0, int(y))
        y1 = min(self.h, int(y) + int(h))
        c = color & 0x03
        xi = int(x)
        for yy in range(y0, y1):
            self.buf[yy * self.w + xi] = c

    def fill_rect(self, x, y, w, h, color):
        for yy in range(int(y), int(y) + int(h)):
            self.draw_fast_hline(x, yy, w, color)

    def draw_rect(self, x, y, w, h, color):
        self.draw_fast_hline(x, y, w, color)
        self.draw_fast_hline(x, y + h - 1, w, color)
        self.draw_fast_vline(x, y, h, color)
        self.draw_fast_vline(x + w - 1, y, h, color)

    def draw_line(self, x0, y0, x1, y1, color):
        x0, y0, x1, y1 = int(x0), int(y0), int(x1), int(y1)
        steep = abs(y1 - y0) > abs(x1 - x0)
        if steep:
            x0, y0 = y0, x0
            x1, y1 = y1, x1
        if x0 > x1:
            x0, x1 = x1, x0
            y0, y1 = y1, y0
        dx = x1 - x0
        dy = abs(y1 - y0)
        err = dx // 2
        ystep = 1 if y0 < y1 else -1
        yy = y0
        for xx in range(x0, x1 + 1):
            if steep:
                self.draw_pixel(yy, xx, color)
            else:
                self.draw_pixel(xx, yy, color)
            err -= dy
            if err < 0:
                yy += ystep
                err += dx

    def draw_circle(self, x0, y0, r, color):
        x0, y0, r = int(x0), int(y0), int(r)
        if r <= 0:
            return
        f = 1 - r
        ddF_x = 1
        ddF_y = -2 * r
        x = 0
        y = r
        self.draw_pixel(x0, y0 + r, color)
        self.draw_pixel(x0, y0 - r, color)
        self.draw_pixel(x0 + r, y0, color)
        self.draw_pixel(x0 - r, y0, color)
        while x < y:
            if f >= 0:
                y -= 1
                ddF_y += 2
                f += ddF_y
            x += 1
            ddF_x += 2
            f += ddF_x
            self.draw_pixel(x0 + x, y0 + y, color)
            self.draw_pixel(x0 - x, y0 + y, color)
            self.draw_pixel(x0 + x, y0 - y, color)
            self.draw_pixel(x0 - x, y0 - y, color)
            self.draw_pixel(x0 + y, y0 + x, color)
            self.draw_pixel(x0 - y, y0 + x, color)
            self.draw_pixel(x0 + y, y0 - x, color)
            self.draw_pixel(x0 - y, y0 - x, color)

    def _draw_circle_helper(self, x0, y0, r, cornername, color):
        f = 1 - r
        ddF_x = 1
        ddF_y = -2 * r
        x = 0
        y = r
        while x < y:
            if f >= 0:
                y -= 1
                ddF_y += 2
                f += ddF_y
            x += 1
            ddF_x += 2
            f += ddF_x
            if cornername & 0x4:
                self.draw_pixel(x0 + x, y0 + y, color)
                self.draw_pixel(x0 + y, y0 + x, color)
            if cornername & 0x2:
                self.draw_pixel(x0 + x, y0 - y, color)
                self.draw_pixel(x0 + y, y0 - x, color)
            if cornername & 0x8:
                self.draw_pixel(x0 - y, y0 + x, color)
                self.draw_pixel(x0 - x, y0 + y, color)
            if cornername & 0x1:
                self.draw_pixel(x0 - y, y0 - x, color)
                self.draw_pixel(x0 - x, y0 - y, color)

    def _fill_circle_helper(self, x0, y0, r, corners, delta, color):
        f = 1 - r
        ddF_x = 1
        ddF_y = -2 * r
        x = 0
        y = r
        px = x
        py = y
        delta += 1
        while x < y:
            if f >= 0:
                y -= 1
                ddF_y += 2
                f += ddF_y
            x += 1
            ddF_x += 2
            f += ddF_x
            if x < y + 1:
                if corners & 1:
                    self.draw_fast_vline(x0 + x, y0 - y, 2 * y + delta, color)
                if corners & 2:
                    self.draw_fast_vline(x0 - x, y0 - y, 2 * y + delta, color)
            if y != py:
                if corners & 1:
                    self.draw_fast_vline(x0 + py, y0 - px, 2 * px + delta, color)
                if corners & 2:
                    self.draw_fast_vline(x0 - py, y0 - px, 2 * px + delta, color)
                py = y
            px = x

    def fill_circle(self, x0, y0, r, color):
        self.draw_fast_vline(x0, y0 - r, 2 * r + 1, color)
        self._fill_circle_helper(x0, y0, r, 3, 0, color)

    def draw_round_rect(self, x, y, w, h, r, color):
        max_r = (w if w < h else h) // 2
        if r > max_r:
            r = max_r
        self.draw_fast_hline(x + r, y, w - 2 * r, color)
        self.draw_fast_hline(x + r, y + h - 1, w - 2 * r, color)
        self.draw_fast_vline(x, y + r, h - 2 * r, color)
        self.draw_fast_vline(x + w - 1, y + r, h - 2 * r, color)
        self._draw_circle_helper(x + r, y + r, r, 1, color)
        self._draw_circle_helper(x + w - r - 1, y + r, r, 2, color)
        self._draw_circle_helper(x + w - r - 1, y + h - r - 1, r, 4, color)
        self._draw_circle_helper(x + r, y + h - r - 1, r, 8, color)

    def fill_round_rect(self, x, y, w, h, r, color):
        max_r = (w if w < h else h) // 2
        if r > max_r:
            r = max_r
        self.fill_rect(x + r, y, w - 2 * r, h, color)
        self._fill_circle_helper(x + w - r - 1, y + r, r, 1, h - 2 * r - 1, color)
        self._fill_circle_helper(x + r, y + r, r, 2, h - 2 * r - 1, color)

    def fill_triangle(self, x0, y0, x1, y1, x2, y2, color):
        x0, y0, x1, y1, x2, y2 = int(x0), int(y0), int(x1), int(y1), int(x2), int(y2)
        if y0 > y1:
            y0, y1 = y1, y0
            x0, x1 = x1, x0
        if y1 > y2:
            y1, y2 = y2, y1
            x1, x2 = x2, x1
        if y0 > y1:
            y0, y1 = y1, y0
            x0, x1 = x1, x0
        if y0 == y2:
            a = min(x0, x1, x2)
            b = max(x0, x1, x2)
            self.draw_fast_hline(a, y0, b - a + 1, color)
            return
        dx01, dy01 = x1 - x0, y1 - y0
        dx02, dy02 = x2 - x0, y2 - y0
        dx12, dy12 = x2 - x1, y2 - y1
        sa = 0
        sb = 0
        last = y1 if y1 == y2 else y1 - 1
        y = y0
        while y <= last:
            a = x0 + (sa // dy01 if dy01 else 0)
            b = x0 + (sb // dy02 if dy02 else 0)
            sa += dx01
            sb += dx02
            if a > b:
                a, b = b, a
            self.draw_fast_hline(a, y, b - a + 1, color)
            y += 1
        sa = dx12 * (y - y1)
        sb = dx02 * (y - y0)
        while y <= y2:
            a = x1 + (sa // dy12 if dy12 else 0)
            b = x0 + (sb // dy02 if dy02 else 0)
            sa += dx12
            sb += dx02
            if a > b:
                a, b = b, a
            self.draw_fast_hline(a, y, b - a + 1, color)
            y += 1

    def to_image(self):
        im = Image.new("RGB", (self.w, self.h))
        im.putdata([PALETTE_RGB[v] for v in self.buf])
        return im


def resolve_cp(glyphs, ch):
    cp = ord(ch)
    if cp == 0x00A0:
        cp = 0x20
    if cp == 0x2018:
        cp = 0x2019
    if cp in glyphs:
        return glyphs[cp]
    if cp == 0x2019 and ord("'") in glyphs:
        return glyphs[ord("'")]
    if cp in (0x2013, 0x2014) and ord("-") in glyphs:
        return glyphs[ord("-")]
    if cp == 0x2022 and 0x00B7 in glyphs:
        return glyphs[0x00B7]
    return glyphs[0x20]


def measure_text_fr(font, text):
    glyphs = font["glyphs"]
    return sum(resolve_cp(glyphs, ch)[3] for ch in text)


def draw_text_fr(c: Gray4Canvas, x, y, font, color, text):
    fg = color & 0x03
    cx = int(x)
    y = int(y)
    glyphs = font["glyphs"]
    bitmaps = font["bitmaps"]
    for ch in text:
        off, gw, gh, xadv, xoff, yoff = resolve_cp(glyphs, ch)
        if gw > 0 and gh > 0:
            gx0 = cx + xoff
            gy0 = y + yoff
            k = 0
            for yy in range(gh):
                py = gy0 + yy
                for xx in range(gw):
                    byte_val = bitmaps[off + (k >> 2)]
                    shift = (3 - (k & 3)) * 2
                    a = (byte_val >> shift) & 0x03
                    k += 1
                    if a == 0:
                        continue
                    px = gx0 + xx
                    if a == 3:
                        c.draw_pixel(px, py, fg)
                    else:
                        bg = c.get_pixel(px, py)
                        out = (bg * (3 - a) + fg * a + 1) // 3
                        c.draw_pixel(px, py, out)
        cx += xadv


def draw_centered_text_fr(c, cx, y, font, color, text):
    w = measure_text_fr(font, text)
    draw_text_fr(c, int(cx) - w // 2, y, font, color, text)


def draw_right_text_fr(c, right_x, y, font, color, text):
    w = measure_text_fr(font, text)
    draw_text_fr(c, int(right_x) - w, y, font, color, text)


def wrap_two_lines(font, max_w, text):
    if measure_text_fr(font, text) <= max_w:
        return [text]
    words = text.split(" ")
    l1 = ""
    idx = 0
    while idx < len(words):
        cand = (l1 + " " + words[idx]).strip()
        if measure_text_fr(font, cand) <= max_w or not l1:
            l1 = cand
            idx += 1
        else:
            break
    l2 = " ".join(words[idx:])
    return [l1, l2] if l2 else [l1]


def draw_thick_line(c, x0, y0, x1, y1, color, thickness):
    c.draw_line(x0, y0, x1, y1, color)
    if thickness >= 2:
        c.draw_line(x0, y0 + 1, x1, y1 + 1, color)
        c.draw_line(x0, y0 - 1, x1, y1 - 1, color)
    if thickness >= 3:
        c.draw_line(x0 + 1, y0, x1 + 1, y1, color)


def draw_thick_round_rect(c, x, y, w, h, r, color, thickness):
    c.draw_round_rect(x, y, w, h, r, color)
    if thickness >= 2 and w > 4 and h > 4:
        c.draw_round_rect(x + 1, y + 1, w - 2, h - 2, max(1, r - 1), color)


def fill_mist_round_rect(c, x, y, w, h, r):
    c.fill_round_rect(x, y, w, h, r, G_WHITE)
    for dy in range(h):
        inset = 0
        if dy < r:
            cy = r - dy
            while inset < r and (r - inset) * (r - inset) + cy * cy > r * r:
                inset += 1
        elif dy >= h - r:
            cy = dy - (h - 1 - r)
            while inset < r and (r - inset) * (r - inset) + cy * cy > r * r:
                inset += 1
        py = y + dy
        for dx in range(inset, w - inset):
            px = x + dx
            if ((px + py) & 1) == 0:
                c.draw_pixel(px, py, G_LIGHT_GRAY)


def draw_dashed_hline(c, x0, x1, y, color, dash=3, gap=5):
    x = x0
    while x <= x1:
        end_x = min(x1, x + dash - 1)
        c.draw_fast_hline(x, y, end_x - x + 1, color)
        x += dash + gap


def draw_cloud_shape(c, cx, cy, s, fill_color, outline_color):
    rL = max(3, s * 21 // 100)
    rM = max(4, s * 27 // 100)
    rR = max(3, s * 19 // 100)
    baseY = cy + s * 19 // 100
    xL = cx - s * 21 // 100
    yL = baseY - rL
    xM = cx + s * 2 // 100
    yM = baseY - rM * 125 // 100
    xR = cx + s * 23 // 100
    yR = baseY - rR
    pad = 2 if s >= 28 else 1
    c.fill_circle(xL, yL, rL + pad, outline_color)
    c.fill_circle(xM, yM, rM + pad, outline_color)
    c.fill_circle(xR, yR, rR + pad, outline_color)
    c.fill_rect(xL, baseY - rL, xR - xL + 1, rL + pad + 1, outline_color)
    c.fill_circle(xL, yL, rL, fill_color)
    c.fill_circle(xM, yM, rM, fill_color)
    c.fill_circle(xR, yR, rR, fill_color)
    c.fill_rect(xL, baseY - rL, xR - xL + 1, rL, fill_color)
    c.draw_fast_hline(xL - 1, baseY, xR - xL + 3, outline_color)
    if s >= 28:
        c.draw_fast_hline(xL - 1, baseY + 1, xR - xL + 3, outline_color)


def draw_sun_shape(c, cx, cy, r):
    c.fill_circle(cx, cy, r, G_LIGHT_GRAY)
    c.draw_circle(cx, cy, r, G_BLACK)
    rIn = r + max(2, r // 3)
    rOut = rIn + max(2, r // 2)
    for i in range(8):
        a = i * math.pi / 4.0
        x0 = cx + int(round(math.cos(a) * rIn))
        y0 = cy + int(round(math.sin(a) * rIn))
        x1 = cx + int(round(math.cos(a) * rOut))
        y1 = cy + int(round(math.sin(a) * rOut))
        c.draw_line(x0, y0, x1, y1, G_BLACK)


def draw_weather_icon(c, cx, cy, size, wmo):
    sunR = max(3, size * 20 // 100)
    if wmo == 0:
        draw_sun_shape(c, cx, cy, sunR + (2 if size >= 30 else 0))
        return
    if wmo in (1, 2):
        draw_sun_shape(c, cx - size * 14 // 100, cy - size * 16 // 100, max(3, sunR - 1))
        draw_cloud_shape(c, cx + size * 6 // 100, cy + size * 4 // 100, size * 86 // 100, G_WHITE, G_BLACK)
        return
    if wmo == 3:
        draw_cloud_shape(c, cx, cy, size, G_LIGHT_GRAY, G_BLACK)
        return
    draw_cloud_shape(c, cx, cy - size * 14 // 100, size * 90 // 100, G_LIGHT_GRAY, G_BLACK)
    drops = 4 if wmo in (65, 82) else 3
    span = size * 42 // 100
    dLen = max(3, size * 18 // 100)
    for i in range(drops):
        rx = cx - span // 2 + (i * span) // max(1, drops - 1)
        ry = cy + size * 14 // 100 + (2 if (i & 1) else 0)
        c.draw_line(rx, ry, rx - 2, ry + dLen, G_BLACK)
        if size >= 24:
            c.draw_line(rx + 1, ry, rx - 1, ry + dLen, G_BLACK)


def draw_tide_arrow(c, cx, cy, size, is_rising):
    half = size // 2
    if is_rising:
        c.fill_triangle(cx, cy - half, cx - half + 1, cy + 1, cx + half - 1, cy + 1, G_BLACK)
        c.fill_rect(cx - 2, cy, 5, half, G_BLACK)
    else:
        c.fill_rect(cx - 2, cy - half, 5, half, G_BLACK)
        c.fill_triangle(cx, cy + half, cx - half + 1, cy - 1, cx + half - 1, cy - 1, G_BLACK)


def draw_battery_icon(c, x, y, pct, is_low, fg, bg):
    bw, bh = 24, 12
    c.draw_rect(x, y, bw, bh, fg)
    c.fill_rect(x + bw, y + 3, 3, bh - 6, fg)
    c.fill_rect(x + 1, y + 1, bw - 2, bh - 2, bg)
    fill_w = ((bw - 4) * pct) // 100
    if fill_w > 0:
        c.fill_rect(x + 2, y + 2, fill_w, bh - 4, fg)


def draw_wifi_icon(c, cx, bottom_y, connected, fg, dim):
    col = fg if connected else dim
    c.fill_circle(cx, bottom_y - 1, 1, col)
    for r in range(4, 11, 3):
        for deg in range(-48, 49, 4):
            rad = deg * math.pi / 180.0
            c.draw_pixel(cx + int(math.sin(rad) * r), bottom_y - 1 - int(math.cos(rad) * r), col)
    if not connected:
        c.draw_line(cx - 8, bottom_y - 11, cx + 8, bottom_y + 1, fg)
        c.draw_line(cx - 7, bottom_y - 11, cx + 9, bottom_y + 1, fg)


def draw_wind_icon(c, x, y, size, color=G_BLACK):
    w1 = size * 75 // 100
    w2 = size
    w3 = size * 60 // 100
    dy = max(3, size * 26 // 100)
    c.draw_fast_hline(x, y, w1, color)
    c.draw_fast_vline(x + w1, y - 2, 3, color)
    c.draw_fast_hline(x + w1 - 2, y - 2, 2, color)
    c.draw_fast_hline(x + 2, y + dy, w2 - 2, color)
    c.draw_fast_vline(x + w2, y + dy - 2, 3, color)
    c.draw_fast_hline(x + w2 - 2, y + dy - 2, 2, color)
    c.draw_fast_hline(x, y + dy * 2, w3, color)
    c.draw_fast_vline(x + w3, y + dy * 2, 3, color)
    c.draw_fast_hline(x + w3 - 2, y + dy * 2 + 2, 2, color)


def draw_star_icon(c, cx, cy, r_outer, color=G_BLACK):
    r_inner = r_outer * 0.40
    px, py = [], []
    for i in range(10):
        a = -math.pi / 2.0 + i * (math.pi / 5.0)
        rad = r_inner if (i & 1) else float(r_outer)
        px.append(cx + int(round(math.cos(a) * rad)))
        py.append(cy + int(round(math.sin(a) * rad)))
    for i in range(10):
        nxt = (i + 1) % 10
        c.fill_triangle(cx, cy, px[i], py[i], px[nxt], py[nxt], color)


def draw_star_outline_icon(c, cx, cy, r_outer, color=G_BLACK):
    r_inner = r_outer * 0.42
    px, py = [], []
    for i in range(10):
        a = -math.pi / 2.0 + i * (math.pi / 5.0)
        rad = r_inner if (i & 1) else float(r_outer)
        px.append(cx + int(round(math.cos(a) * rad)))
        py.append(cy + int(round(math.sin(a) * rad)))
    for i in range(10):
        nxt = (i + 1) % 10
        c.draw_line(px[i], py[i], px[nxt], py[nxt], color)


def draw_star_rating(c, start_x, cy, r_outer, filled_count, total_count=3, color=G_BLACK):
    step = r_outer * 2 + 2
    for i in range(total_count):
        sx = start_x + r_outer + i * step
        if i < filled_count:
            draw_star_icon(c, sx, cy, r_outer, color)
        else:
            draw_star_outline_icon(c, sx, cy, r_outer, color)


def draw_no_entry_icon(c, cx, cy, r, color=G_BLACK):
    c.fill_circle(cx, cy, r - 1, G_WHITE)
    c.draw_circle(cx, cy, r, color)
    c.draw_circle(cx, cy, r - 1, color)
    d = int(round(r * 0.68))
    c.draw_line(cx - d, cy - d, cx + d, cy + d, color)
    c.draw_line(cx - d + 1, cy - d, cx + d, cy + d - 1, color)
    c.draw_line(cx - d, cy - d + 1, cx + d - 1, cy + d, color)


def draw_compass_arrow(c, cx, cy, dir_oct, color=G_BLACK):
    if dir_oct > 7:
        return
    rad = dir_oct * (math.pi / 4.0)
    dx = math.sin(rad)
    dy = -math.cos(rad)
    px = -dy
    py = dx
    x_tail = cx - int(round(dx * 4.0))
    y_tail = cy - int(round(dy * 4.0))
    x_base = cx + int(round(dx * 1.5))
    y_base = cy + int(round(dy * 1.5))
    x_tip = cx + int(round(dx * 5.0))
    y_tip = cy + int(round(dy * 5.0))
    c.draw_line(x_tail, y_tail, x_base, y_base, color)
    if abs(dx) >= abs(dy):
        c.draw_line(x_tail, y_tail + 1, x_base, y_base + 1, color)
    else:
        c.draw_line(x_tail + 1, y_tail, x_base + 1, y_base, color)
    xL = cx + int(round(dx * 0.5 + px * 2.8))
    yL = cy + int(round(dy * 0.5 + py * 2.8))
    xR = cx + int(round(dx * 0.5 - px * 2.8))
    yR = cy + int(round(dy * 0.5 - py * 2.8))
    c.fill_triangle(x_tip, y_tip, xL, yL, xR, yR, color)


DIR_NAMES = ["N", "NE", "E", "SE", "S", "SO", "O", "NO"]
DIR_OCT = {d: i for i, d in enumerate(DIR_NAMES)}

EVENTS_TODAY = [
    (1.00, 1.62, False, "01h00"),
    (6.57, 4.98, True, "06h34"),
    (13.45, 1.59, False, "13h27"),
    (18.90, 4.64, True, "18h54"),
]


def tide_height_today(h):
    pts = [(-1.0, 4.6), *[(e[0], e[1]) for e in EVENTS_TODAY], (25.6, 1.78)]
    for i in range(len(pts) - 1):
        if pts[i][0] <= h <= pts[i + 1][0]:
            t = (h - pts[i][0]) / (pts[i + 1][0] - pts[i][0])
            mu = 0.5 * (1.0 - math.cos(math.pi * t))
            return pts[i][1] + (pts[i + 1][1] - pts[i][1]) * mu
    return pts[-1][1]


def draw_header_bar(c, fonts, online, coeff=None):
    draw_thick_round_rect(c, 14, 6, 772, 34, 8, G_BLACK, 2)
    c.fill_round_rect(16, 8, 768, 30, 6, G_LIGHT_GRAY)
    loc_date = "LA BAULE · Dim. 13 Déc."
    draw_text_fr(c, 26, 28, fonts["InterBold16px"], G_BLACK, loc_date)
    left_end = 26 + measure_text_fr(fonts["InterBold16px"], loc_date)

    brand = "Hubault Technologies"
    brand_left = 772 - measure_text_fr(fonts["InterRegular13px"], brand)
    right_start = brand_left - 8

    if not online:
        wifi_x = 606
        draw_wifi_icon(c, wifi_x, 28, False, G_BLACK, G_DARK_GRAY)
        right_start = wifi_x - 10

    sun_buf = "08h48 - 17h19"
    sun_w = 18 + measure_text_fr(fonts["InterRegular14px"], sun_buf)

    if coeff is not None:
        coeff_buf = f"Coeff. {coeff}"
        coeff_w = max(86, measure_text_fr(fonts["InterBold14px"], coeff_buf) + 18)
        coeff_h = 22
        gap = max(8, (right_start - left_end - coeff_w - sun_w) // 3)
        coeff_x = left_end + gap
        c.fill_round_rect(coeff_x, 12, coeff_w, coeff_h, 5, G_DARK_GRAY)
        draw_centered_text_fr(c, coeff_x + coeff_w // 2, 28, fonts["InterBold14px"], G_WHITE, coeff_buf)

        sun_x = coeff_x + coeff_w + gap
        c.draw_fast_hline(sun_x, 25, 14, G_BLACK)
        c.fill_circle(sun_x + 7, 22, 4, G_WHITE)
        c.draw_circle(sun_x + 7, 22, 4, G_BLACK)
        draw_text_fr(c, sun_x + 18, 28, fonts["InterRegular14px"], G_BLACK, sun_buf)
    else:
        sun_x = (EPD_WIDTH - sun_w) // 2
        c.draw_fast_hline(sun_x, 25, 14, G_BLACK)
        c.fill_circle(sun_x + 7, 22, 4, G_WHITE)
        c.draw_circle(sun_x + 7, 22, 4, G_BLACK)
        draw_text_fr(c, sun_x + 18, 28, fonts["InterRegular14px"], G_BLACK, sun_buf)

    draw_right_text_fr(c, 772, 27, fonts["InterRegular13px"], G_BLACK, brand)


def render_card1(fonts, online):
    c = Gray4Canvas()
    c.fill_screen(G_WHITE)
    draw_header_bar(c, fonts, online, coeff=64)

    # Sinusoid right below #H2 header (NO "Marée montante / descendante", NO hourly weather bar)
    GX, GW = 40, 404
    plot_top = 48
    plot_bot = 262
    plot_h = plot_bot - plot_top
    min_m, max_m = 1.5, 5.0
    span_m = max_m - min_m

    top_pad, bot_pad = 28, 30

    def h2y(hm):
        norm = (hm - min_m) / span_m
        py = (plot_bot - bot_pad) - int(norm * (plot_h - top_pad - bot_pad))
        return max(plot_top + top_pad, min(plot_bot - bot_pad, py))

    def hr2x(hr):
        return GX + int((hr / 24.0) * GW + 0.5)

    sr_x = hr2x(8.80)
    ss_x = hr2x(17.32)
    for x0, x1 in [(GX + 1, sr_x), (ss_x, GX + GW)]:
        for yy in range(plot_top, plot_bot):
            for xx in range(x0, x1):
                if ((xx + yy) & 1) == 0:
                    c.draw_pixel(xx, yy, G_LIGHT_GRAY)
                elif (xx & 3) == 0 and (yy & 3) == 0:
                    c.draw_pixel(xx, yy, G_DARK_GRAY)
    for yy in range(plot_top, plot_bot, 6):
        c.draw_fast_vline(sr_x, yy, min(3, plot_bot - yy), G_DARK_GRAY)
        c.draw_fast_vline(ss_x, yy, min(3, plot_bot - yy), G_DARK_GRAY)

    for m in (2, 4):
        yy = h2y(float(m))
        draw_dashed_hline(c, GX, GX + GW, yy, G_DARK_GRAY, 4, 5)
        draw_right_text_fr(c, GX - 4, yy + 5, fonts["InterRegular14px"], G_DARK_GRAY, f"{m}m")

    samples = [tide_height_today(s * (24.0 / 96)) for s in range(96)]
    prev_px, prev_py = -1, -1
    for s in range(96):
        px = hr2x(s * (24.0 / 96))
        py = h2y(samples[s])
        if prev_px >= 0 and px > prev_px:
            for ix in range(prev_px, px):
                t = (ix - prev_px) / (px - prev_px)
                iy = prev_py + int((py - prev_py) * t)
                if iy + 2 < plot_bot:
                    c.draw_fast_vline(ix, iy + 2, plot_bot - (iy + 2), G_LIGHT_GRAY)
        prev_px, prev_py = px, py
    prev_px, prev_py = -1, -1
    for s in range(96):
        px = hr2x(s * (24.0 / 96))
        py = h2y(samples[s])
        if prev_px >= 0:
            draw_thick_line(c, prev_px, prev_py, px, py, G_BLACK, 3)
        prev_px, prev_py = px, py
    c.draw_fast_hline(GX, plot_bot, GW + 1, G_DARK_GRAY)

    now_h = 13.7
    now_m = tide_height_today(now_h)
    now_x, now_y = hr2x(now_h), h2y(now_m)
    c.draw_fast_vline(now_x, plot_top, plot_h, G_BLACK)
    c.draw_fast_vline(now_x + 1, plot_top, plot_h, G_BLACK)
    c.fill_circle(now_x, now_y, 7, G_BLACK)
    c.fill_circle(now_x, now_y, 4, G_WHITE)
    c.fill_circle(now_x, now_y, 2, G_BLACK)

    for eh, em, is_hi, tstr in EVENTS_TODAY:
        ex, ey = hr2x(eh), h2y(em)
        c.fill_circle(ex, ey, 3, G_BLACK)
        lbl = f"{tstr} · {em:.1f}m"
        lw = measure_text_fr(fonts["InterBold16px"], lbl)
        cx = max(GX + lw // 2 + 5, min(GX + GW - lw // 2 - 5, ex))
        ty = max(plot_top + 17, ey - 10) if is_hi else min(plot_bot - 7, ey + 22)
        pill_x = max(GX + 1, cx - lw // 2 - 4)
        pill_y = ty - 15
        pill_w = min(lw + 8, (GX + GW - 1) - pill_x)
        pill_h = 20
        c.fill_round_rect(pill_x, pill_y, pill_w, pill_h, 4, G_WHITE)
        draw_centered_text_fr(c, cx, ty, fonts["InterBold16px"], G_BLACK, lbl)

    for hr in range(0, 25, 3):
        tx = hr2x(float(hr))
        c.draw_fast_vline(tx, plot_bot, 4, G_DARK_GRAY)
        hlbl = f"{hr % 24:02d}h"
        if hr == 0:
            draw_text_fr(c, tx, plot_bot + 17, fonts["InterRegular14px"], G_DARK_GRAY, hlbl)
        elif hr == 24:
            draw_right_text_fr(c, tx, plot_bot + 17, fonts["InterRegular14px"], G_DARK_GRAY, "00h")
        else:
            draw_centered_text_fr(c, tx, plot_bot + 17, fonts["InterRegular14px"], G_DARK_GRAY, hlbl)

    # Bottom-left card (enlarged senior readability: y=290..474, h=184)
    X, Y, W, H = 14, 290, 432, 184
    draw_thick_round_rect(c, X, Y, W, H, 8, G_BLACK, 2)
    c.fill_round_rect(X + 2, Y + 2, W - 4, 28, 6, G_LIGHT_GRAY)
    if online:
        draw_text_fr(c, X + 12, Y + 21, fonts["InterBold16px"], G_BLACK, "MÉTÉO & MER")
        draw_weather_icon(c, X + 40, Y + 68, 44, 53)
        draw_text_fr(c, X + 74, Y + 80, fonts["InterBold28px"], G_BLACK, "12°C")
        draw_text_fr(c, X + 14, Y + 109, fonts["InterBold18px"], G_BLACK, "Bruine")
        draw_wind_icon(c, X + 14, Y + 120, 15, G_BLACK)
        wind_buf = "18 km/h (rafales 25 km/h)"
        wf = fonts["InterRegular14px"] if measure_text_fr(fonts["InterRegular14px"], wind_buf) <= 186 else (fonts["InterRegular13px"] if measure_text_fr(fonts["InterRegular13px"], wind_buf) <= 186 else fonts["InterRegular11px"])
        draw_text_fr(c, X + 34, Y + 131, wf, G_DARK_GRAY, wind_buf)
        c.fill_round_rect(X + 12, Y + 142, 208, 32, 5, G_DARK_GRAY)
        m_buf = "Mer 12°C · Houle 0.8m"
        mf = fonts["InterBold16px"] if measure_text_fr(fonts["InterBold16px"], m_buf) <= 198 else fonts["InterBold14px"]
        draw_centered_text_fr(c, X + 116, Y + 164, mf, G_WHITE, m_buf)

        FX, colW = X + 226, 68
        f3 = [("Lun. 14", 3, 14, 9), ("Mar. 15", 51, 12, 10), ("Mer. 16", 1, 11, 8)]
        for idx, (dlbl, wmo, hi, lo) in enumerate(f3):
            cx = FX + idx * colW + colW // 2
            c.draw_fast_vline(FX + idx * colW, Y + 36, H - 44, G_LIGHT_GRAY)
            df = fonts["InterBold16px"] if measure_text_fr(fonts["InterBold16px"], dlbl) <= (colW - 4) else fonts["InterBold14px"]
            draw_centered_text_fr(c, cx, Y + 56, df, G_BLACK, dlbl)
            draw_weather_icon(c, cx, Y + 92, 32, wmo)
            draw_centered_text_fr(c, cx, Y + 138, fonts["InterBold18px"], G_BLACK, f"{hi}°C")
            draw_centered_text_fr(c, cx, Y + 164, fonts["InterRegular16px"], G_DARK_GRAY, f"{lo}°C")
    else:
        draw_text_fr(c, X + 12, Y + 21, fonts["InterBold16px"], G_BLACK, "COEFFICIENTS À VENIR")
        colW = (W - 24) // 4
        offs = [("Auj.", 67, "13h27"), ("Lun. 14", 62, "14h06"), ("Mar. 15", 56, "14h48"), ("Mer. 16", 50, "15h35")]
        for i, (dlbl, cmax, bm) in enumerate(offs):
            colX = X + 12 + i * colW
            cx = colX + colW // 2
            if i > 0:
                c.draw_fast_vline(colX, Y + 36, H - 44, G_LIGHT_GRAY)
            draw_centered_text_fr(c, cx, Y + 56, fonts["InterBold16px"], G_DARK_GRAY, dlbl)
            c.fill_round_rect(cx - 38, Y + 67, 76, 52, 6, G_LIGHT_GRAY)
            c.draw_round_rect(cx - 38, Y + 67, 76, 52, 6, G_BLACK)
            draw_centered_text_fr(c, cx, Y + 104, fonts["InterBold28px"], G_BLACK, str(cmax))
            draw_centered_text_fr(c, cx, Y + 142, fonts["InterRegular16px"], G_DARK_GRAY, "Basse mer")
            draw_centered_text_fr(c, cx, Y + 167, fonts["InterBold18px"], G_BLACK, bm)

    # Right Column: Single best COQUES slot (238px) + BOAT (178px)
    RX, RY, RW, COQUES_H, BOAT_H, GAP = 458, 48, 328, 238, 178, 10
    draw_thick_round_rect(c, RX, RY, RW, COQUES_H, 9, G_BLACK, 2)
    c.fill_round_rect(RX + 2, RY + 2, RW - 4, 28, 7, G_LIGHT_GRAY)
    draw_text_fr(c, RX + 12, RY + 21, fonts["InterBold16px"], G_BLACK, "PÊCHE AUX COQUES")

    cur_y = RY + 36
    box_h = 54
    fill_mist_round_rect(c, RX + 10, cur_y, RW - 20, box_h, 6)
    c.draw_round_rect(RX + 10, cur_y, RW - 20, box_h, 6, G_DARK_GRAY)
    l1 = "PÊCHE TOLÉRÉE"
    l2 = "Cuisson recommandée"
    f1 = fonts["InterBold16px"] if measure_text_fr(fonts["InterBold16px"], l1) <= (RW - 28) else (fonts["InterBold14px"] if measure_text_fr(fonts["InterBold14px"], l1) <= (RW - 28) else fonts["InterBold12px"])
    if measure_text_fr(fonts["InterRegular16px"], l2) <= (RW - 28):
        f2 = fonts["InterRegular16px"]
    elif measure_text_fr(fonts["InterRegular14px"], l2) <= (RW - 28):
        f2 = fonts["InterRegular14px"]
    else:
        f2 = fonts["InterRegular13px"]
    draw_centered_text_fr(c, RX + RW // 2, cur_y + 23, f1, G_BLACK, l1)
    draw_centered_text_fr(c, RX + RW // 2, cur_y + 45, f2, G_DARK_GRAY, l2)
    cur_y += box_h + 8

    card_h = (RY + COQUES_H - 10) - cur_y
    c.fill_round_rect(RX + 10, cur_y, RW - 20, card_h, 6, G_WHITE)
    c.draw_round_rect(RX + 10, cur_y, RW - 20, card_h, 6, G_DARK_GRAY)
    bm_txt = "Basse mer 14h48 (1.9m) · Coeff. 53"
    f_bm = fonts["InterRegular16px"] if measure_text_fr(fonts["InterRegular16px"], bm_txt) <= (RW - 36) else fonts["InterRegular14px"]
    quip = "Morte-eau... faudra chercher un peu !"
    fq = fonts["InterRegular16px"] if measure_text_fr(fonts["InterRegular16px"], quip) <= (RW - 36) else fonts["InterRegular14px"]
    qlines = wrap_two_lines(fq, RW - 36, quip)
    q_step = 21
    c_gap = max(32, min(42, (card_h - 60) // 2)) if len(qlines) <= 1 else max(27, min(36, (card_h - 74) // 2))
    c_content_h = (14 + c_gap * 2 + 2) if len(qlines) <= 1 else (14 + c_gap * 2 + q_step + 2)
    cy1 = cur_y + (card_h - c_content_h) // 2 + 14
    cy2 = cy1 + c_gap
    cy3 = cy2 + c_gap
    draw_star_rating(c, RX + 18, cy1 - 7, 7, 1, 3, G_BLACK)
    draw_text_fr(c, RX + 68, cy1, fonts["InterRegular18px"], G_BLACK, "Mar. 15")
    draw_right_text_fr(c, RX + RW - 18, cy1, fonts["InterRegular18px"], G_BLACK, "Départ 14h20")
    draw_text_fr(c, RX + 18, cy2, f_bm, G_DARK_GRAY, bm_txt)
    if len(qlines) <= 1:
        draw_text_fr(c, RX + 18, cy3, fq, G_BLACK, qlines[0])
    else:
        draw_text_fr(c, RX + 18, cy3, fq, G_BLACK, qlines[0])
        draw_text_fr(c, RX + 18, cy3 + q_step, fq, G_BLACK, qlines[1])

    # Bottom Card: SORTIE EN BATEAU (matching senior large print & style)
    BY = RY + COQUES_H + GAP
    draw_thick_round_rect(c, RX, BY, RW, BOAT_H, 9, G_BLACK, 2)
    c.fill_round_rect(RX + 2, BY + 2, RW - 4, 28, 7, G_LIGHT_GRAY)
    draw_text_fr(c, RX + 12, BY + 21, fonts["InterBold16px"], G_BLACK, "SORTIE EN BATEAU")
    c.fill_round_rect(RX + RW - 116, BY + 5, 108, 21, 4, G_DARK_GRAY)
    draw_centered_text_fr(c, RX + RW - 62, BY + 19, fonts["InterBold12px"], G_WHITE, "PORT OUVERT")

    b_card_y = BY + 36
    b_card_h = BOAT_H - 46
    c.fill_round_rect(RX + 10, b_card_y, RW - 20, b_card_h, 6, G_WHITE)
    c.draw_round_rect(RX + 10, b_card_y, RW - 20, b_card_h, 6, G_DARK_GRAY)
    if online:
        b_day, b_win = "Mar. 15", "08h50 - 11h00"
        b_l2 = "Durée 2h10 · 14 km/h · Houle 1.0m"
        b_l3 = "Mer calme, parfait pour flâner !"
    else:
        b_day, b_win = "Jeu. 17", "08h55 - 12h45"
        b_l2 = "Durée 3h50 · Hors-ligne"
        b_l3 = "Belle fenêtre de jour, cap au large !"
    max_b2_w = RW - 36
    if measure_text_fr(fonts["InterRegular16px"], b_l2) <= max_b2_w:
        fb2 = fonts["InterRegular16px"]
    elif measure_text_fr(fonts["InterRegular14px"], b_l2) <= max_b2_w:
        fb2 = fonts["InterRegular14px"]
    else:
        fb2 = fonts["InterRegular13px"]
    fb3 = fonts["InterRegular16px"] if measure_text_fr(fonts["InterRegular16px"], b_l3) <= (RW - 36) else fonts["InterRegular14px"]
    blines = wrap_two_lines(fb3, RW - 36, b_l3)
    b_gap = max(32, min(42, (b_card_h - 60) // 2)) if len(blines) <= 1 else max(27, min(36, (b_card_h - 74) // 2))
    b_content_h = (14 + b_gap * 2 + 2) if len(blines) <= 1 else (14 + b_gap * 2 + q_step + 2)
    by1 = b_card_y + (b_card_h - b_content_h) // 2 + 14
    by2 = by1 + b_gap
    by3 = by2 + b_gap
    draw_star_rating(c, RX + 18, by1 - 7, 7, 2 if online else 3, 3, G_BLACK)
    draw_text_fr(c, RX + 68, by1, fonts["InterRegular18px"], G_BLACK, b_day)
    draw_right_text_fr(c, RX + RW - 18, by1, fonts["InterRegular18px"], G_BLACK, b_win)
    draw_text_fr(c, RX + 18, by2, fb2, G_DARK_GRAY, b_l2)
    if len(blines) <= 1:
        draw_text_fr(c, RX + 18, by3, fb3, G_BLACK, blines[0])
    else:
        draw_text_fr(c, RX + 18, by3, fb3, G_BLACK, blines[0])
        draw_text_fr(c, RX + 18, by3 + q_step, fb3, G_BLACK, blines[1])
    return c.to_image()


def render_card2(fonts):
    c = Gray4Canvas()
    c.fill_screen(G_WHITE)
    draw_header_bar(c, fonts, True)
    draw_text_fr(c, 16, 65, fonts["InterBold16px"], G_BLACK, "PROCHAINES MARÉES")
    draw_right_text_fr(c, 784, 65, fonts["InterRegular14px"], G_DARK_GRAY, "Baie de La Baule · Le Pouliguen")

    TX, TY, TW, HDR_H, ROW_H = 16, 76, 768, 28, 74
    c.fill_round_rect(TX, TY, TW, HDR_H, 5, G_BLACK)
    draw_text_fr(c, TX + 12, TY + 19, fonts["InterBold14px"], G_WHITE, "Date & Vent")
    draw_centered_text_fr(c, TX + 232, TY + 19, fonts["InterBold14px"], G_WHITE, "Coefficient")
    draw_centered_text_fr(c, TX + 344, TY + 19, fonts["InterBold14px"], G_WHITE, "Marée 1")
    draw_centered_text_fr(c, TX + 462, TY + 19, fonts["InterBold14px"], G_WHITE, "Marée 2")
    draw_centered_text_fr(c, TX + 580, TY + 19, fonts["InterBold14px"], G_WHITE, "Marée 3")
    draw_centered_text_fr(c, TX + 698, TY + 19, fonts["InterBold14px"], G_WHITE, "Marée 4")

    days = [
        ("Aujourd'hui 13 Déc.", 19, "O", "67 / 64", [("Basse 01h00", "1.62 m"), ("Pleine 06h34", "4.98 m"), ("Basse 13h27", "1.59 m"), ("Pleine 18h54", "4.64 m")]),
        ("Lundi 14 Déc.", 15, "SO", "62 / 59", [("Basse 01h37", "1.78 m"), ("Pleine 07h09", "4.84 m"), ("Basse 14h06", "1.75 m"), ("Pleine 19h31", "4.50 m")]),
        ("Mardi 15 Déc.", 15, "S", "56 / 53", [("Basse 02h16", "1.95 m"), ("Pleine 07h47", "4.69 m"), ("Basse 14h48", "1.90 m"), ("Pleine 20h13", "4.37 m")]),
        ("Mercredi 16 Déc.", 31, "S", "50 / 48", [("Basse 03h00", "2.10 m"), ("Pleine 08h31", "4.54 m"), ("Basse 15h35", "2.03 m"), ("Pleine 21h04", "4.25 m")]),
        ("Jeudi 17 Déc.", 25, "S", "46 / 45", [("Basse 03h52", "2.22 m"), ("Pleine 09h26", "4.41 m"), ("Basse 16h31", "2.11 m"), ("Pleine 22h12", "4.19 m")]),
    ]
    col_cx = [344, 462, 580, 698]
    for i, (lbl, wspd, wdir, coef, tides) in enumerate(days):
        ry = TY + HDR_H + i * ROW_H
        c.draw_fast_hline(TX, ry + ROW_H, TW, G_DARK_GRAY)
        draw_text_fr(c, TX + 12, ry + 28, fonts["InterRegular14px"], G_BLACK, lbl)
        draw_wind_icon(c, TX + 12, ry + 43, 13, G_DARK_GRAY)
        wbase = f"Vent : {wspd} km/h"
        draw_text_fr(c, TX + 29, ry + 53, fonts["InterRegular13px"], G_DARK_GRAY, wbase)
        arrow_cx = TX + 29 + measure_text_fr(fonts["InterRegular13px"], wbase) + 10
        draw_compass_arrow(c, arrow_cx, ry + 48, DIR_OCT[wdir], G_BLACK)
        draw_text_fr(c, arrow_cx + 8, ry + 53, fonts["InterBold14px"], G_BLACK, wdir)
        draw_centered_text_fr(c, TX + 232, ry + 43, fonts["InterBold18px"], G_BLACK, coef)
        for e, (l1, l2) in enumerate(tides):
            draw_centered_text_fr(c, TX + col_cx[e], ry + 30, fonts["InterBold14px"], G_BLACK, l1)
            draw_centered_text_fr(c, TX + col_cx[e], ry + 53, fonts["InterRegular13px"], G_DARK_GRAY, l2)

    return c.to_image()


def render_card3(fonts):
    c = Gray4Canvas()
    c.fill_screen(G_WHITE)
    draw_header_bar(c, fonts, True)
    draw_text_fr(c, 16, 64, fonts["InterBold16px"], G_BLACK, "PÊCHE AUX COQUES")
    draw_right_text_fr(c, 784, 64, fonts["InterRegular14px"], G_DARK_GRAY, "Critères : sortie de jour, à basse mer")

    fill_mist_round_rect(c, 16, 72, 768, 56, 6)
    c.draw_round_rect(16, 72, 768, 56, 6, G_DARK_GRAY)
    l1 = "PÊCHE TOLÉRÉE · Cuisson recommandée · Plage Benoit : qualité moyenne (ARS 27/10)"
    l2 = "Conseils ARS : laver à l'eau de mer, garder au frais (< 10°C) et consommer < 24h"
    af1 = fonts["InterBold16px"] if measure_text_fr(fonts["InterBold16px"], l1) <= 744 else fonts["InterBold14px"]
    af2 = fonts["InterRegular14px"] if measure_text_fr(fonts["InterRegular14px"], l2) <= 744 else fonts["InterRegular13px"]
    draw_centered_text_fr(c, EPD_WIDTH // 2, 95, af1, G_BLACK, l1)
    draw_centered_text_fr(c, EPD_WIDTH // 2, 120, af2, G_DARK_GRAY, l2)

    TX, TY, TW, HDR_H, ROW_H = 16, 134, 768, 28, 62
    c.fill_round_rect(TX, TY, TW, HDR_H, 5, G_BLACK)
    draw_text_fr(c, TX + 10, TY + 19, fonts["InterBold14px"], G_WHITE, "Jour")
    draw_centered_text_fr(c, TX + 180, TY + 19, fonts["InterBold14px"], G_WHITE, "Note")
    draw_centered_text_fr(c, TX + 248, TY + 19, fonts["InterBold14px"], G_WHITE, "Départ")
    draw_centered_text_fr(c, TX + 354, TY + 19, fonts["InterBold14px"], G_WHITE, "Basse mer")
    draw_centered_text_fr(c, TX + 442, TY + 19, fonts["InterBold14px"], G_WHITE, "Coeff.")
    draw_text_fr(c, TX + 486, TY + 19, fonts["InterBold14px"], G_WHITE, "Météo & Conditions")

    rows = [
        ("Aujourd'hui 13 Déc.", 1, "12h55", "13h27 · 1.6m", "64", 3, "À l'heure du déjeuner", "Couvert · vent 20 km/h", False),
        ("Lundi 14 Déc.", 1, "13h35", "14h06 · 1.7m", "59", 3, "À l'heure du déjeuner", "Couvert · vent 17 km/h", False),
        ("Mardi 15 Déc.", 1, "14h20", "14h48 · 1.9m", "53", 3, "Meilleur créneau", "Couvert · vent 13 km/h", True),
        ("Mercredi 16 Déc.", 1, "15h05", "15h35 · 2.0m", "48", 53, "Un peu de bruine", "Bruine · vent 30 km/h", False),
        ("Jeudi 17 Déc.", 1, "16h00", "16h31 · 2.1m", "45", 53, "Un peu de bruine", "Bruine · vent 32 km/h", False),
    ]
    for i, (day_s, stars, dep_s, bm_s, coef_s, wmo, st_s, sub_s, best) in enumerate(rows):
        ry = TY + HDR_H + i * ROW_H
        mid = ry + ROW_H // 2 + 5
        if best:
            c.fill_rect(TX, ry + 1, TW, ROW_H - 2, G_LIGHT_GRAY)
            c.fill_rect(TX, ry + 1, 5, ROW_H - 2, G_BLACK)
        c.draw_fast_hline(TX, ry + ROW_H, TW, G_DARK_GRAY)
        draw_text_fr(c, TX + 10, mid, fonts["InterBold14px"] if best else fonts["InterRegular14px"], G_BLACK, day_s)
        draw_star_rating(c, TX + 160, mid - 5, 5, stars, 3, G_BLACK)
        draw_centered_text_fr(c, TX + 248, mid, fonts["InterBold16px"], G_BLACK, dep_s)
        draw_centered_text_fr(c, TX + 354, mid, fonts["InterRegular14px"], G_BLACK, bm_s)
        draw_centered_text_fr(c, TX + 442, mid, fonts["InterBold16px"], G_BLACK, coef_s)
        draw_weather_icon(c, TX + 496, ry + ROW_H // 2, 20, wmo)
        draw_text_fr(c, TX + 516, mid - 8, fonts["InterBold14px"], G_BLACK, st_s)
        draw_text_fr(c, TX + 516, mid + 13, fonts["InterRegular13px"], G_DARK_GRAY, sub_s)

    return c.to_image()


def render_card4(fonts):
    c = Gray4Canvas()
    c.fill_screen(G_WHITE)
    draw_header_bar(c, fonts, True)
    draw_text_fr(c, 16, 64, fonts["InterBold16px"], G_BLACK, "SORTIE EN BATEAU")
    boat_crit = "Critères : sortie de jour, port ouvert > 2h (eau > 3.1m, marge 30 min), vent < 30 km/h, houle < 1.2m"
    bcf = fonts["InterRegular13px"] if measure_text_fr(fonts["InterRegular13px"], boat_crit) <= 594 else fonts["InterRegular11px"]
    draw_right_text_fr(c, 784, 64, bcf, G_DARK_GRAY, boat_crit)

    TX, TY, TW, HDR_H, ROW_H = 16, 76, 768, 28, 74
    c.fill_round_rect(TX, TY, TW, HDR_H, 5, G_BLACK)
    draw_text_fr(c, TX + 10, TY + 19, fonts["InterBold14px"], G_WHITE, "Jour")
    draw_text_fr(c, TX + 104, TY + 19, fonts["InterBold14px"], G_WHITE, "Port ouvert")
    draw_centered_text_fr(c, TX + 226, TY + 19, fonts["InterBold14px"], G_WHITE, "Note")
    draw_centered_text_fr(c, TX + 324, TY + 19, fonts["InterBold14px"], G_WHITE, "Plage max")
    draw_centered_text_fr(c, TX + 424, TY + 19, fonts["InterBold14px"], G_WHITE, "Vent")
    draw_centered_text_fr(c, TX + 496, TY + 19, fonts["InterBold14px"], G_WHITE, "Houle")
    draw_text_fr(c, TX + 538, TY + 19, fonts["InterBold14px"], G_WHITE, "Météo & Avis")

    rows = [
        ("Auj. 13 Déc.", "03h35-10h15", "16h10-22h26", 0, None, None, "20 km/h O", "0.9 m", "Port < 2h de jour", "Couvert", False),
        ("Lun. 14 Déc.", "04h09-10h55", "16h47-23h07", 0, None, None, "15 km/h SO", "0.7 m", "Port < 2h de jour", "Couvert", False),
        ("Mar. 15 Déc.", "04h45-11h37", "17h28-23h53", 2, "08h50 - 11h05", "Durée 2h15", "14 km/h S", "1.0 m", "Meilleure sortie", "Couvert", True),
        ("Mer. 16 Déc.", "05h27-12h23", "18h16-24h00", 0, "08h50 - 11h55", "Durée 3h05", "34 km/h S", "1.6 m", "Houle > 1.2m", "Couvert", False),
        ("Jeu. 17 Déc.", "00h00-00h46", "06h19-13h18", 0, "08h50 - 12h50", "Durée 4h00", "20 km/h S", "2.1 m", "Houle > 1.2m", "Couvert", False),
    ]
    for i, (day_s, w0, w1, stars, slot_s, dur_s, wind_s, wave_s, avis_s, sub_s, best) in enumerate(rows):
        ry = TY + HDR_H + i * ROW_H
        mid = ry + ROW_H // 2 + 5
        if best:
            c.fill_rect(TX, ry + 1, TW, ROW_H - 2, G_LIGHT_GRAY)
            c.fill_rect(TX, ry + 1, 5, ROW_H - 2, G_BLACK)
        c.draw_fast_hline(TX, ry + ROW_H, TW, G_DARK_GRAY)
        draw_text_fr(c, TX + 10, mid, fonts["InterBold14px"] if best else fonts["InterRegular14px"], G_BLACK, day_s)
        draw_text_fr(c, TX + 104, mid - 9, fonts["InterRegular13px"], G_BLACK, w0)
        draw_text_fr(c, TX + 104, mid + 13, fonts["InterRegular13px"], G_BLACK, w1)
        if stars > 0:
            draw_star_rating(c, TX + 206, mid - 5, 5, stars, 3, G_BLACK)
        else:
            draw_no_entry_icon(c, TX + 226, mid - 5, 7, G_BLACK)
        if slot_s:
            elig = stars > 0
            draw_centered_text_fr(c, TX + 324, mid - 8, fonts["InterBold14px"] if elig else fonts["InterRegular14px"], G_BLACK if elig else G_DARK_GRAY, slot_s)
            draw_centered_text_fr(c, TX + 324, mid + 13, fonts["InterRegular13px"], G_DARK_GRAY, dur_s)
        else:
            draw_centered_text_fr(c, TX + 324, mid, fonts["InterRegular14px"], G_DARK_GRAY, "—")
        draw_centered_text_fr(c, TX + 424, mid, fonts["InterRegular14px"], G_BLACK, wind_s)
        draw_centered_text_fr(c, TX + 496, mid, fonts["InterRegular14px"], G_BLACK, wave_s)
        draw_weather_icon(c, TX + 548, ry + ROW_H // 2, 20, 3)
        elig = stars > 0
        draw_text_fr(c, TX + 568, mid - 8, fonts["InterBold14px"] if elig else fonts["InterRegular14px"], G_BLACK if elig else G_DARK_GRAY, avis_s)
        draw_text_fr(c, TX + 568, mid + 13, fonts["InterRegular13px"], G_DARK_GRAY, sub_s)

    return c.to_image()


def render_card5(fonts):
    c = Gray4Canvas()
    c.fill_screen(G_WHITE)
    draw_header_bar(c, fonts, True)
    draw_text_fr(c, 16, 64, fonts["InterBold16px"], G_BLACK, "SORTIE EN HOBIE CAT")
    hobie_crit = "Critères : sortie de jour, départ plage (eau > 3.1m), vent 10-28 km/h, houle < 1.4m"
    hcf = fonts["InterRegular13px"] if measure_text_fr(fonts["InterRegular13px"], hobie_crit) <= 570 else fonts["InterRegular11px"]
    draw_right_text_fr(c, 784, 64, hcf, G_DARK_GRAY, hobie_crit)

    TX, TY, TW, HDR_H, ROW_H = 16, 76, 768, 28, 74
    c.fill_round_rect(TX, TY, TW, HDR_H, 5, G_BLACK)
    draw_text_fr(c, TX + 10, TY + 19, fonts["InterBold14px"], G_WHITE, "Jour")
    draw_centered_text_fr(c, TX + 158, TY + 19, fonts["InterBold14px"], G_WHITE, "Note")
    draw_centered_text_fr(c, TX + 276, TY + 19, fonts["InterBold14px"], G_WHITE, "Plage eau > 3.1m")
    draw_centered_text_fr(c, TX + 402, TY + 19, fonts["InterBold14px"], G_WHITE, "Vent")
    draw_centered_text_fr(c, TX + 482, TY + 19, fonts["InterBold14px"], G_WHITE, "Houle")
    draw_text_fr(c, TX + 528, TY + 19, fonts["InterBold14px"], G_WHITE, "Météo & Avis")

    rows = [
        ("Auj. 13 Déc.", 0, None, None, "20 km/h O", "0.9 m", "Eau > 3.1m < 2h de jour", None),
        ("Lun. 14 Déc.", 3, "08h50 - 10h55", "Durée 2h05", "15 km/h SO", "0.7 m", "Bonne brise idéale", "Couvert"),
        ("Mar. 15 Déc.", 3, "08h50 - 11h35", "Durée 2h45", "14 km/h S", "1.0 m", "Bonne brise idéale", "Couvert"),
        ("Mer. 16 Déc.", 0, "08h50 - 12h20", "Durée 3h30", "34 km/h S", "1.6 m", "Houle > 1.4m", "Couvert"),
        ("Jeu. 17 Déc.", 0, "08h50 - 13h15", "Durée 4h25", "20 km/h S", "2.1 m", "Houle > 1.4m", "Couvert"),
    ]
    for i, (day_s, stars, slot_s, dur_s, wind_s, wave_s, avis_s, sub_s) in enumerate(rows):
        ry = TY + HDR_H + i * ROW_H
        mid = ry + ROW_H // 2 + 5
        best = (i == 2)
        if best:
            c.fill_rect(TX, ry + 1, TW, ROW_H - 2, G_LIGHT_GRAY)
            c.fill_rect(TX, ry + 1, 5, ROW_H - 2, G_BLACK)
        c.draw_fast_hline(TX, ry + ROW_H, TW, G_DARK_GRAY)
        draw_text_fr(c, TX + 10, mid, fonts["InterBold14px"] if best else fonts["InterRegular14px"], G_BLACK, day_s)
        if stars > 0:
            draw_star_rating(c, TX + 138, mid - 5, 5, stars, 3, G_BLACK)
        else:
            draw_no_entry_icon(c, TX + 158, mid - 5, 7, G_BLACK)
        if slot_s:
            elig = stars > 0
            draw_centered_text_fr(c, TX + 276, mid - 8, fonts["InterBold14px"] if elig else fonts["InterRegular14px"], G_BLACK if elig else G_DARK_GRAY, slot_s)
            draw_centered_text_fr(c, TX + 276, mid + 13, fonts["InterRegular13px"], G_DARK_GRAY, dur_s)
            draw_centered_text_fr(c, TX + 402, mid, fonts["InterRegular14px"], G_BLACK, wind_s)
            draw_centered_text_fr(c, TX + 482, mid, fonts["InterRegular14px"], G_BLACK, wave_s)
            draw_weather_icon(c, TX + 538, ry + ROW_H // 2, 20, 3)
            draw_text_fr(c, TX + 558, mid - 8, fonts["InterBold14px"] if elig else fonts["InterRegular14px"], G_BLACK if elig else G_DARK_GRAY, "Meilleure sortie" if best else avis_s)
            draw_text_fr(c, TX + 558, mid + 13, fonts["InterRegular13px"], G_DARK_GRAY, sub_s)
        else:
            draw_centered_text_fr(c, TX + 276, mid, fonts["InterRegular14px"], G_DARK_GRAY, "—")
            draw_centered_text_fr(c, TX + 402, mid, fonts["InterRegular14px"], G_DARK_GRAY, wind_s)
            draw_centered_text_fr(c, TX + 482, mid, fonts["InterRegular14px"], G_DARK_GRAY, wave_s)
            draw_text_fr(c, TX + 528, mid, fonts["InterRegular13px"], G_DARK_GRAY, avis_s)

    return c.to_image()


def read_fw_version(config_path: Path) -> str:
    try:
        text = config_path.read_text(encoding="utf-8")
        m = re.search(r'#define\s+FW_VERSION\s+"([^"]+)"', text)
        if m:
            return m.group(1)
    except OSError:
        pass
    return "1.1.0"


def render_card6(fonts, selected_idx=0, chime_enabled=True, fw_version="1.1.0"):
    c = Gray4Canvas()
    c.fill_screen(G_WHITE)
    draw_header_bar(c, fonts, True)
    draw_text_fr(c, 16, 65, fonts["InterBold16px"], G_BLACK, "RÉGLAGES")
    months_fr = ["Jan.", "Fév.", "Mar.", "Avr.", "Mai", "Juin", "Juil.", "Août", "Sep.", "Oct.", "Nov.", "Déc."]
    now_dt = datetime.now()
    build_date_fr = f"{now_dt.day} {months_fr[now_dt.month - 1]} {now_dt.year}"
    ver_hdr = f"Hubault Technologies · v{fw_version} ({build_date_fr})"
    vf = fonts["InterRegular14px"] if measure_text_fr(fonts["InterRegular14px"], ver_hdr) <= 580 else fonts["InterRegular13px"]
    draw_right_text_fr(c, 784, 65, vf, G_DARK_GRAY, ver_hdr)

    LX, LY, LW, LH = 16, 78, 320, 392
    draw_thick_round_rect(c, LX, LY, LW, LH, 9, G_BLACK, 2)
    c.fill_round_rect(LX + 2, LY + 2, LW - 4, 26, 7, G_LIGHT_GRAY)
    draw_text_fr(c, LX + 12, LY + 20, fonts["InterBold14px"], G_BLACK, "ÉTAT DU SYSTÈME")

    info_rows = [
        (LY + 46, "Réseau Wi-Fi enregistré", "MonWiFi-LaBaule", False),
        (LY + 97, "Dernière synchro météo / ARS", "À l'instant", False),
        (LY + 148, "Batterie LiPo", "96% · 4.13 V", True),
        (LY + 199, "Prochaine vérif. mise à jour", "Dim. 20 Déc. (auto. 7j)", False),
        (LY + 250, "Climat intérieur (Maison)", "23.3°C · 53% hum.", False),
    ]
    for ry, lbl, val, is_bat in info_rows:
        draw_text_fr(c, LX + 14, ry, fonts["InterBold14px"], G_DARK_GRAY, lbl)
        draw_text_fr(c, LX + 14, ry + 19, fonts["InterRegular14px"], G_BLACK, val)
        if is_bat:
            draw_battery_icon(c, LX + LW - 46, ry + 2, 96, False, G_BLACK, G_WHITE)
        c.draw_fast_hline(LX + 14, ry + 29, LW - 28, G_LIGHT_GRAY)

    draw_text_fr(c, LX + 14, LY + 302, fonts["InterBold14px"], G_DARK_GRAY, "Hauteurs d'eau requises")
    draw_text_fr(c, LX + 14, LY + 324, fonts["InterRegular14px"], G_BLACK, "Port du Pouliguen : > 3.10 m")
    draw_text_fr(c, LX + 14, LY + 345, fonts["InterRegular14px"], G_BLACK, "Hobie Cat (plage) : > 3.10 m")

    RX, RY, RW, RH = 346, 78, 438, 392
    draw_thick_round_rect(c, RX, RY, RW, RH, 9, G_BLACK, 2)
    c.fill_round_rect(RX + 2, RY + 2, RW - 4, 26, 7, G_LIGHT_GRAY)
    draw_text_fr(c, RX + 12, RY + 20, fonts["InterBold14px"], G_BLACK, "ACTIONS")
    mode_badge = "Blancs : choisir · Vert : valider"
    bw = measure_text_fr(fonts["InterBold12px"], mode_badge) + 16
    c.fill_round_rect(RX + RW - bw - 8, RY + 5, bw, 19, 4, G_BLACK)
    draw_centered_text_fr(c, RX + RW - 8 - bw // 2, RY + 19, fonts["InterBold12px"], G_WHITE, mode_badge)

    opts = [
        ("Synchroniser maintenant", "Mettre à jour météo, houle, ARS et logiciel"),
        ("Carillon coques", "Alerte sonore au meilleur départ (de jour)"),
        ("Tester le carillon coques", "Jouer la mélodie de départ maintenant"),
        ("Configurer le Wi-Fi", 'Ouvrir le portail "LaBaule-Maree" sur tél.'),
        ("Oublier le Wi-Fi", "Effacer le réseau (mode 100% hors-ligne)"),
        ("Retour à l'accueil", "Revenir au tableau des marées du jour"),
    ]
    for i, (title, sub) in enumerate(opts):
        oy = RY + 33 + i * 59
        OH = 54
        sel = (i == selected_idx)
        title_col = G_WHITE if sel else G_BLACK
        sub_col = G_LIGHT_GRAY if sel else G_DARK_GRAY
        if sel:
            c.fill_round_rect(RX + 12, oy, RW - 24, OH, 6, G_BLACK)
            c.fill_triangle(RX + 22, oy + 19, RX + 22, oy + 35, RX + 33, oy + 27, G_WHITE)
        else:
            c.fill_round_rect(RX + 12, oy, RW - 24, OH, 6, G_WHITE)
            c.draw_round_rect(RX + 12, oy, RW - 24, OH, 6, G_DARK_GRAY)
        tx = (RX + 40) if sel else (RX + 24)
        draw_text_fr(c, tx, oy + 22, fonts["InterBold14px"], title_col, title)
        sf = fonts["InterRegular13px"] if measure_text_fr(fonts["InterRegular13px"], sub) <= (RW - 54) else fonts["InterRegular11px"]
        draw_text_fr(c, tx, oy + 43, sf, sub_col, sub)
        if i == 1:
            pill_txt = "ACTIVÉ" if chime_enabled else "DÉSACTIVÉ"
            pill_bg = (G_WHITE if sel else G_BLACK) if chime_enabled else (G_DARK_GRAY if sel else G_LIGHT_GRAY)
            pill_fg = (G_BLACK if sel else G_WHITE) if chime_enabled else (G_WHITE if sel else G_BLACK)
            c.fill_round_rect(RX + RW - 96, oy + 5, 76, 20, 4, pill_bg)
            draw_centered_text_fr(c, RX + RW - 58, oy + 19, fonts["InterBold12px"], pill_fg, pill_txt)

    return c.to_image()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--out-dir",
        default=os.path.join(os.path.dirname(__file__), "..", ".pio", "preview"),
    )
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    fonts = load_inter_fonts(repo_root / "include" / "fonts" / "inter_fonts.h")
    fw_version = read_fw_version(repo_root / "include" / "config.h")
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    outputs = {
        "preview_card1_online.png": render_card1(fonts, True),
        "preview_card1_offline.png": render_card1(fonts, False),
        "preview_card2_tides.png": render_card2(fonts),
        "preview_card3_coques.png": render_card3(fonts),
        "preview_card4_boat.png": render_card4(fonts),
        "preview_card5_hobie.png": render_card5(fonts),
        "preview_card6_settings.png": render_card6(fonts, selected_idx=0, chime_enabled=True, fw_version=fw_version),
    }
    for fname, im in outputs.items():
        dest = out_dir / fname
        im.save(dest, "PNG")
        print(f"Rendered {dest} ({im.size[0]}x{im.size[1]})")


if __name__ == "__main__":
    main()
