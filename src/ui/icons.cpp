#include "icons.h"
#include <math.h>

namespace ui {

void drawMoonPhaseIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t r, float phaseFrac) {
    // phaseFrac: 0.0=New, 0.25=First Quarter, 0.5=Full, 0.75=Last Quarter
    const float theta = phaseFrac * 2.0f * static_cast<float>(M_PI);
    const float cosT  = cosf(theta);
    const bool  waxing = (phaseFrac < 0.5f);

    for (int16_t dy = -r; dy <= r; ++dy) {
        const float yf = static_cast<float>(dy) / static_cast<float>(r);
        const float rowHalf = sqrtf(fmaxf(0.0f, 1.0f - yf * yf));
        const int16_t maxDx = static_cast<int16_t>(rowHalf * r + 0.5f);

        for (int16_t dx = -maxDx; dx <= maxDx; ++dx) {
            const float xf = static_cast<float>(dx) / static_cast<float>(r);
            // Terminator boundary x_term = +/- rowHalf * cos(theta)
            bool lit = false;
            if (waxing) {
                // Right side lit; terminator sweeps right->left as cosT goes +1 -> -1
                lit = (xf >= rowHalf * cosT);
            } else {
                // Left side lit; terminator sweeps right->left as cosT goes -1 -> +1
                lit = (xf <= -rowHalf * cosT);
            }
            c.drawPixel(cx + dx, cy + dy, lit ? G_WHITE : G_DARK_GRAY);
        }
    }

    // Crisp outer ring
    c.drawCircle(cx, cy, r, G_BLACK);
}

static void drawCloudShape(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t s,
                           uint8_t fillColor, uint8_t outlineColor) {
    const int16_t rL    = max<int16_t>(3, s * 21 / 100);
    const int16_t rM    = max<int16_t>(4, s * 27 / 100);
    const int16_t rR    = max<int16_t>(3, s * 19 / 100);
    const int16_t baseY = cy + s * 19 / 100;

    const int16_t xL = cx - s * 21 / 100;
    const int16_t yL = baseY - rL;
    const int16_t xM = cx + s * 2 / 100;
    const int16_t yM = baseY - rM * 125 / 100;
    const int16_t xR = cx + s * 23 / 100;
    const int16_t yR = baseY - rR;
    const int16_t pad = (s >= 28) ? 2 : 1;

    // Outline pass
    c.fillCircle(xL, yL, rL + pad, outlineColor);
    c.fillCircle(xM, yM, rM + pad, outlineColor);
    c.fillCircle(xR, yR, rR + pad, outlineColor);
    c.fillRect(xL, baseY - rL, xR - xL + 1, rL + pad + 1, outlineColor);

    // Interior fill pass (flat bottom)
    c.fillCircle(xL, yL, rL, fillColor);
    c.fillCircle(xM, yM, rM, fillColor);
    c.fillCircle(xR, yR, rR, fillColor);
    c.fillRect(xL, baseY - rL, xR - xL + 1, rL, fillColor);
    c.drawFastHLine(xL - 1, baseY, xR - xL + 3, outlineColor);
    if (s >= 28) {
        c.drawFastHLine(xL - 1, baseY + 1, xR - xL + 3, outlineColor);
    }
}

static void drawSunShape(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t r) {
    c.fillCircle(cx, cy, r, G_LIGHT_GRAY);
    c.drawCircle(cx, cy, r, G_BLACK);

    const int16_t rIn  = r + max<int16_t>(2, r / 3);
    const int16_t rOut = rIn + max<int16_t>(2, r / 2);
    for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * static_cast<float>(M_PI) / 4.0f;
        const int16_t x0 = cx + static_cast<int16_t>(roundf(cosf(a) * rIn));
        const int16_t y0 = cy + static_cast<int16_t>(roundf(sinf(a) * rIn));
        const int16_t x1 = cx + static_cast<int16_t>(roundf(cosf(a) * rOut));
        const int16_t y1 = cy + static_cast<int16_t>(roundf(sinf(a) * rOut));
        c.drawLine(x0, y0, x1, y1, G_BLACK);
    }
}

void drawWeatherIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t size, uint8_t wmoCode) {
    const int16_t sunR = max<int16_t>(3, size * 20 / 100);

    if (wmoCode == 0) {
        drawSunShape(c, cx, cy, sunR + (size >= 30 ? 2 : 0));
        return;
    }

    if (wmoCode == 1 || wmoCode == 2) {
        drawSunShape(c, cx - size * 14 / 100, cy - size * 16 / 100, max<int16_t>(3, sunR - 1));
        drawCloudShape(c, cx + size * 6 / 100, cy + size * 4 / 100, size * 86 / 100,
                       G_WHITE, G_BLACK);
        return;
    }

    if (wmoCode == 3) {
        drawCloudShape(c, cx, cy, size, G_LIGHT_GRAY, G_BLACK);
        return;
    }

    if (wmoCode == 45 || wmoCode == 48) {
        drawCloudShape(c, cx, cy - size * 10 / 100, size * 82 / 100, G_LIGHT_GRAY, G_DARK_GRAY);
        const int16_t step = max<int16_t>(3, size * 10 / 100);
        for (int i = 0; i < 3; ++i) {
            const int16_t fy = cy + size * 16 / 100 + i * step;
            c.drawFastHLine(cx - size * 28 / 100, fy, size * 56 / 100, G_BLACK);
        }
        return;
    }

    drawCloudShape(c, cx, cy - size * 14 / 100, size * 90 / 100, G_LIGHT_GRAY, G_BLACK);

    if (wmoCode >= 95) {
        const int16_t bx = cx;
        const int16_t by = cy + size * 10 / 100;
        const int16_t lh = max<int16_t>(5, size * 20 / 100);
        c.fillTriangle(bx + 2, by, bx - lh / 2, by + lh / 2, bx + 1, by + lh / 2, G_BLACK);
        c.fillTriangle(bx - 1, by + lh / 2 - 1, bx + lh / 2, by + lh / 2 - 1, bx - 2, by + lh, G_BLACK);
    } else if (wmoCode == 71 || wmoCode == 73 || wmoCode == 75 || wmoCode == 77 ||
               wmoCode == 85 || wmoCode == 86) {
        const int16_t fr = (size >= 28) ? 2 : 1;
        for (int i = -1; i <= 1; ++i) {
            const int16_t sx = cx + i * (size * 18 / 100);
            const int16_t sy = cy + size * 24 / 100 + ((i == 0) ? 2 : 0);
            c.fillCircle(sx, sy, fr, G_BLACK);
        }
    } else {
        const int drops = (wmoCode == 65 || wmoCode == 82) ? 4 : 3;
        const int16_t span = size * 42 / 100;
        const int16_t dLen = max<int16_t>(3, size * 18 / 100);
        for (int i = 0; i < drops; ++i) {
            const int16_t rx = cx - span / 2 + (i * span) / max(1, drops - 1);
            const int16_t ry = cy + size * 14 / 100 + ((i & 1) ? 2 : 0);
            c.drawLine(rx, ry, rx - 2, ry + dLen, G_BLACK);
            if (size >= 24) c.drawLine(rx + 1, ry, rx - 1, ry + dLen, G_BLACK);
        }
    }
}

void drawTideArrow(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t size, bool isRising) {
    const int16_t half = size / 2;
    if (isRising) {
        // Upward bold arrow
        c.fillTriangle(cx, cy - half, cx - half + 1, cy + 1, cx + half - 1, cy + 1, G_BLACK);
        c.fillRect(cx - 2, cy, 5, half, G_BLACK);
    } else {
        // Downward bold arrow
        c.fillRect(cx - 2, cy - half, 5, half, G_BLACK);
        c.fillTriangle(cx, cy + half, cx - half + 1, cy - 1, cx + half - 1, cy - 1, G_BLACK);
    }
}

void drawSunHorizonIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t size, bool isSunrise) {
    const int16_t r = size * 28 / 100;
    const int16_t hy = cy + 2;
    c.drawFastHLine(cx - size / 2, hy, size, G_BLACK);
    // Half sun above horizon
    for (int16_t dy = -r; dy <= 0; ++dy) {
        for (int16_t dx = -r; dx <= r; ++dx) {
            if (dx * dx + dy * dy <= r * r) {
                c.drawPixel(cx + dx, hy + dy, G_DARK_GRAY);
            }
        }
    }
    // Small direction arrow
    const int16_t ay = hy - r - 6;
    if (isSunrise) {
        c.fillTriangle(cx, ay - 3, cx - 3, ay + 1, cx + 3, ay + 1, G_BLACK);
    } else {
        c.fillTriangle(cx, ay + 2, cx - 3, ay - 2, cx + 3, ay - 2, G_BLACK);
    }
}

void drawBatteryIcon(Gray4Canvas& c, int16_t x, int16_t y, uint8_t pct, bool isLow,
                     uint8_t fgColor, uint8_t bgColor) {
    constexpr int16_t bw = 24;
    constexpr int16_t bh = 12;
    c.drawRect(x, y, bw, bh, fgColor);
    c.fillRect(x + bw, y + 3, 3, bh - 6, fgColor);
    c.fillRect(x + 1, y + 1, bw - 2, bh - 2, bgColor);

    const int16_t fillW = static_cast<int16_t>((static_cast<uint32_t>(bw - 4) * pct) / 100U);
    if (fillW > 0) {
        c.fillRect(x + 2, y + 2, fillW, bh - 4, fgColor);
    }
    if (isLow) {
        // Exclamation mark inside battery
        c.fillRect(x + bw / 2 - 1, y + 2, 2, 5, fgColor);
        c.fillRect(x + bw / 2 - 1, y + 8, 2, 2, fgColor);
    }
}

void drawWifiIcon(Gray4Canvas& c, int16_t cx, int16_t bottomY, bool connected,
                  uint8_t fgColor, uint8_t dimColor) {
    const uint8_t col = connected ? fgColor : dimColor;
    c.fillCircle(cx, bottomY - 1, 1, col);
    for (int r = 4; r <= 10; r += 3) {
        for (int deg = -48; deg <= 48; deg += 4) {
            const float rad = static_cast<float>(deg) * static_cast<float>(M_PI) / 180.0f;
            const int16_t px = cx + static_cast<int16_t>(sinf(rad) * r);
            const int16_t py = bottomY - 1 - static_cast<int16_t>(cosf(rad) * r);
            c.drawPixel(px, py, col);
        }
    }
    if (!connected) {
        c.drawLine(cx - 8, bottomY - 11, cx + 8, bottomY + 1, fgColor);
        c.drawLine(cx - 7, bottomY - 11, cx + 9, bottomY + 1, fgColor);
    }
}

void drawWindIcon(Gray4Canvas& c, int16_t x, int16_t y, int16_t size, uint8_t color) {
    // 3 horizontal streamlines with small curled gusts
    const int16_t w1 = size * 75 / 100;
    const int16_t w2 = size;
    const int16_t w3 = size * 60 / 100;
    const int16_t dy = max<int16_t>(3, size * 26 / 100);

    // Top line + upward curl
    c.drawFastHLine(x, y, w1, color);
    c.drawFastVLine(x + w1, y - 2, 3, color);
    c.drawFastHLine(x + w1 - 2, y - 2, 2, color);

    // Middle line + upward curl
    c.drawFastHLine(x + 2, y + dy, w2 - 2, color);
    c.drawFastVLine(x + w2, y + dy - 2, 3, color);
    c.drawFastHLine(x + w2 - 2, y + dy - 2, 2, color);

    // Bottom line + downward curl
    c.drawFastHLine(x, y + dy * 2, w3, color);
    c.drawFastVLine(x + w3, y + dy * 2, 3, color);
    c.drawFastHLine(x + w3 - 2, y + dy * 2 + 2, 2, color);
}

void drawStarIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t rOuter, uint8_t color) {
    const float rInner = static_cast<float>(rOuter) * 0.40f;
    int16_t px[10];
    int16_t py[10];
    for (int i = 0; i < 10; ++i) {
        const float angle = -static_cast<float>(M_PI) / 2.0f +
                            static_cast<float>(i) * (static_cast<float>(M_PI) / 5.0f);
        const float rad = (i & 1) ? rInner : static_cast<float>(rOuter);
        px[i] = cx + static_cast<int16_t>(roundf(cosf(angle) * rad));
        py[i] = cy + static_cast<int16_t>(roundf(sinf(angle) * rad));
    }
    for (int i = 0; i < 10; ++i) {
        const int next = (i + 1) % 10;
        c.fillTriangle(cx, cy, px[i], py[i], px[next], py[next], color);
    }
}

void drawStarOutlineIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t rOuter, uint8_t color) {
    const float rInner = static_cast<float>(rOuter) * 0.42f;
    int16_t px[10];
    int16_t py[10];
    for (int i = 0; i < 10; ++i) {
        const float angle = -static_cast<float>(M_PI) / 2.0f +
                            static_cast<float>(i) * (static_cast<float>(M_PI) / 5.0f);
        const float rad = (i & 1) ? rInner : static_cast<float>(rOuter);
        px[i] = cx + static_cast<int16_t>(roundf(cosf(angle) * rad));
        py[i] = cy + static_cast<int16_t>(roundf(sinf(angle) * rad));
    }
    for (int i = 0; i < 10; ++i) {
        const int next = (i + 1) % 10;
        c.drawLine(px[i], py[i], px[next], py[next], color);
    }
}

void drawStarRating(Gray4Canvas& c, int16_t startX, int16_t cy, int16_t rOuter,
                    uint8_t filledCount, uint8_t totalCount, uint8_t color) {
    const int16_t step = rOuter * 2 + 2;
    for (uint8_t i = 0; i < totalCount; ++i) {
        const int16_t sx = startX + rOuter + static_cast<int16_t>(i) * step;
        if (i < filledCount) {
            drawStarIcon(c, sx, cy, rOuter, color);
        } else {
            drawStarOutlineIcon(c, sx, cy, rOuter, color);
        }
    }
}

void drawNoEntryIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t r, uint8_t color) {
    if (r < 3) return;
    c.fillCircle(cx, cy, r - 1, G_WHITE);
    c.drawCircle(cx, cy, r, color);
    c.drawCircle(cx, cy, r - 1, color);
    const int16_t d = static_cast<int16_t>(roundf(static_cast<float>(r) * 0.68f));
    c.drawLine(cx - d, cy - d, cx + d, cy + d, color);
    c.drawLine(cx - d + 1, cy - d, cx + d, cy + d - 1, color);
    c.drawLine(cx - d, cy - d + 1, cx + d - 1, cy + d, color);
}

void drawCompassArrow(Gray4Canvas& c, int16_t cx, int16_t cy, uint8_t dirOctant, uint8_t color) {
    if (dirOctant > 7) return;
    // Literal cardinal points: 0=N (up), 1=NE, 2=E (right), 3=SE, 4=S (down), 5=SO, 6=O (left), 7=NO
    const float rad = static_cast<float>(dirOctant) * (static_cast<float>(M_PI) / 4.0f);
    const float dx = sinf(rad);
    const float dy = -cosf(rad);
    const float px = -dy;
    const float py = dx;

    const int16_t xTail = cx - static_cast<int16_t>(roundf(dx * 4.0f));
    const int16_t yTail = cy - static_cast<int16_t>(roundf(dy * 4.0f));
    const int16_t xBase = cx + static_cast<int16_t>(roundf(dx * 1.5f));
    const int16_t yBase = cy + static_cast<int16_t>(roundf(dy * 1.5f));
    const int16_t xTip  = cx + static_cast<int16_t>(roundf(dx * 5.0f));
    const int16_t yTip  = cy + static_cast<int16_t>(roundf(dy * 5.0f));

    c.drawLine(xTail, yTail, xBase, yBase, color);
    if (fabsf(dx) >= fabsf(dy)) c.drawLine(xTail, yTail + 1, xBase, yBase + 1, color);
    else                        c.drawLine(xTail + 1, yTail, xBase + 1, yBase, color);

    const int16_t xL = cx + static_cast<int16_t>(roundf(dx * 0.5f + px * 2.8f));
    const int16_t yL = cy + static_cast<int16_t>(roundf(dy * 0.5f + py * 2.8f));
    const int16_t xR = cx + static_cast<int16_t>(roundf(dx * 0.5f - px * 2.8f));
    const int16_t yR = cy + static_cast<int16_t>(roundf(dy * 0.5f - py * 2.8f));
    c.fillTriangle(xTip, yTip, xL, yL, xR, yR, color);
}

} // namespace ui
