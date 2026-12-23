#include "dashboard.h"
#include "config.h"
#include "fonts/inter_fonts.h"
#include "ui/icons.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {

static const char* const kWeekdaysShort[] = {
    "Dim.", "Lun.", "Mar.", "Mer.", "Jeu.", "Ven.", "Sam."
};

static const char* const kWeekdaysFull[] = {
    "Dimanche", "Lundi", "Mardi", "Mercredi", "Jeudi", "Vendredi", "Samedi"
};

static const char* const kMonthsShort[] = {
    "Jan.", "Fév.", "Mars", "Avr.", "Mai", "Juin",
    "Juil.", "Août", "Sept.", "Oct.", "Nov.", "Déc."
};

void drawThickLine(Gray4Canvas& c, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                   uint8_t color, int thickness) {
    c.drawLine(x0, y0, x1, y1, color);
    if (thickness >= 2) {
        c.drawLine(x0, y0 + 1, x1, y1 + 1, color);
        c.drawLine(x0, y0 - 1, x1, y1 - 1, color);
    }
    if (thickness >= 3) {
        c.drawLine(x0 + 1, y0, x1 + 1, y1, color);
    }
}

void drawThickRoundRect(Gray4Canvas& c, int16_t x, int16_t y, int16_t w, int16_t h,
                        int16_t r, uint8_t color, int thickness) {
    c.drawRoundRect(x, y, w, h, r, color);
    if (thickness >= 2 && w > 4 && h > 4) {
        c.drawRoundRect(x + 1, y + 1, w - 2, h - 2, max<int16_t>(1, r - 1), color);
    }
}

void fillMistRoundRect(Gray4Canvas& c, int16_t x, int16_t y,
                       int16_t w, int16_t h, int16_t r) {
    c.fillRoundRect(x, y, w, h, r, G_WHITE);
    for (int16_t dy = 0; dy < h; ++dy) {
        int16_t inset = 0;
        if (dy < r) {
            const int16_t cy = r - dy;
            while (inset < r && (r - inset) * (r - inset) + cy * cy > r * r) {
                ++inset;
            }
        } else if (dy >= h - r) {
            const int16_t cy = dy - (h - 1 - r);
            while (inset < r && (r - inset) * (r - inset) + cy * cy > r * r) {
                ++inset;
            }
        }
        const int16_t py = y + dy;
        for (int16_t dx = inset; dx < w - inset; ++dx) {
            const int16_t px = x + dx;
            if (((px + py) & 1) == 0) {
                c.drawPixel(px, py, G_LIGHT_GRAY);
            }
        }
    }
}

void drawDashedHLine(Gray4Canvas& c, int16_t x0, int16_t x1, int16_t y,
                     uint8_t color, int16_t dash = 3, int16_t gap = 5) {
    for (int16_t x = x0; x <= x1; x += (dash + gap)) {
        const int16_t endX = min<int16_t>(x1, x + dash - 1);
        c.drawFastHLine(x, y, endX - x + 1, color);
    }
}

int wrapTwoLines(const Gray2Font* font, int16_t maxWidthPx, const char* text,
                 char* outLine1, size_t max1, char* outLine2, size_t max2) {
    outLine1[0] = '\0';
    outLine2[0] = '\0';
    if (!text || text[0] == '\0') return 0;

    if (measureTextFR(font, text) <= maxWidthPx) {
        strncpy(outLine1, text, max1 - 1);
        outLine1[max1 - 1] = '\0';
        return 1;
    }

    size_t splitPos = 0;
    size_t i = 0;
    const size_t len = strlen(text);
    while (i < len && i + 1 < max1) {
        outLine1[i] = text[i];
        outLine1[i + 1] = '\0';
        const bool nextIsCont = (i + 1 < len) &&
                                ((static_cast<uint8_t>(text[i + 1]) & 0xC0) == 0x80);
        if (!nextIsCont) {
            if (measureTextFR(font, outLine1) > maxWidthPx) {
                break;
            }
            if (text[i + 1] == ' ' || text[i + 1] == '\0') {
                splitPos = i + 1;
            } else if (text[i] == ' ') {
                splitPos = i;
            }
        }
        ++i;
    }

    if (splitPos == 0) {
        while (i > 0 && ((static_cast<uint8_t>(text[i]) & 0xC0) == 0x80)) {
            --i;
        }
        splitPos = i;
    }

    const size_t l1Len = min<size_t>(splitPos, max1 - 1);
    memcpy(outLine1, text, l1Len);
    outLine1[l1Len] = '\0';
    size_t trim = strlen(outLine1);
    while (trim > 0 && outLine1[trim - 1] == ' ') {
        outLine1[--trim] = '\0';
    }

    const char* rest = text + splitPos;
    while (*rest == ' ') ++rest;
    strncpy(outLine2, rest, max2 - 1);
    outLine2[max2 - 1] = '\0';

    if (measureTextFR(font, outLine2) > maxWidthPx) {
        size_t l2Len = strlen(outLine2);
        while (l2Len > 4) {
            --l2Len;
            while (l2Len > 4 && ((static_cast<uint8_t>(outLine2[l2Len]) & 0xC0) == 0x80)) {
                --l2Len;
            }
            char tmp[128];
            memcpy(tmp, outLine2, l2Len);
            strcpy(tmp + l2Len, "...");
            if (measureTextFR(font, tmp) <= maxWidthPx) {
                strncpy(outLine2, tmp, max2 - 1);
                outLine2[max2 - 1] = '\0';
                break;
            }
        }
    }

    return (outLine2[0] != '\0') ? 2 : 1;
}

bool isWeatherFresh(const DashboardState& st) {
    return st.weather.valid &&
           st.weather.fetchedAtUtc > 0 &&
           st.nowUtc >= st.weather.fetchedAtUtc &&
           (st.nowUtc - st.weather.fetchedAtUtc) <= WEATHER_MAX_AGE_SEC;
}

void formatArsDetailForMain(const char* raw, char* out, size_t len) {
    if (!raw || len == 0) {
        if (len > 0) out[0] = '\0';
        return;
    }
    const char* sep = strstr(raw, " : ");
    const char* src = (sep != nullptr) ? (sep + 3) : raw;
    while (*src == ' ') ++src;

    char tmp[128];
    size_t ti = 0;
    for (size_t i = 0; src[i] != '\0' && ti + 1 < sizeof(tmp); ++i) {
        if (src[i] == '(') {
            const char* close = strchr(src + i + 1, ')');
            if (close != nullptr) {
                bool hasArs = false;
                for (const char* p = src + i + 1; p + 2 < close; ++p) {
                    if ((p[0] == 'a' || p[0] == 'A') &&
                        (p[1] == 'r' || p[1] == 'R') &&
                        (p[2] == 's' || p[2] == 'S')) {
                        hasArs = true;
                        break;
                    }
                }
                if (hasArs) {
                    while (ti > 0 && tmp[ti - 1] == ' ') --ti;
                    i = static_cast<size_t>(close - src);
                    continue;
                }
            }
        }
        tmp[ti++] = src[i];
    }
    while (ti > 0 && tmp[ti - 1] == ' ') --ti;
    tmp[ti] = '\0';

    strncpy(out, tmp, len - 1);
    out[len - 1] = '\0';
    if (out[0] >= 'a' && out[0] <= 'z') {
        out[0] = static_cast<char>(out[0] - ('a' - 'A'));
    }
}

void formatBuildDateFR(char* out, size_t len) {
    static const char* const kBuildMonths[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    char mon[8] = {};
    int day = 0, year = 0;
    if (sscanf(__DATE__, "%3s %d %d", mon, &day, &year) == 3) {
        for (int i = 0; i < 12; ++i) {
            if (strcmp(mon, kBuildMonths[i]) == 0) {
                snprintf(out, len, "%d %s %d", day, kMonthsShort[i], year);
                return;
            }
        }
    }
    snprintf(out, len, "%s", __DATE__);
}

void drawHeaderBar(Gray4Canvas& c, const DashboardState& st) {
    // #H2: Light-gray rounded header matching card title headers across all 6 cards
    drawThickRoundRect(c, 14, 6, 772, 34, 8, G_BLACK, 2);
    c.fillRoundRect(16, 8, 768, 30, 6, G_LIGHT_GRAY);

    // Left: Location + French Date (NO indoor temp on top bar, NO digital clock)
    struct tm tmLoc = {};
    localtime_r(&st.nowUtc, &tmLoc);
    const bool isNight = (tmLoc.tm_hour >= QUIET_HOURS_START || tmLoc.tm_hour < QUIET_HOURS_END);

    char locDateBuf[40];
    snprintf(locDateBuf, sizeof(locDateBuf), "LA BAULE · %s %d %s",
             kWeekdaysShort[tmLoc.tm_wday % 7],
             tmLoc.tm_mday,
             kMonthsShort[tmLoc.tm_mon % 12]);
    drawTextFR(c, 26, 28, &InterBold16px, G_BLACK, locDateBuf);
    const int16_t leftEnd = 26 + measureTextFR(&InterBold16px, locDateBuf);

    const int16_t brandLeft = 772 - measureTextFR(&InterRegular13px, BRAND_NAME);
    int16_t rightStart      = brandLeft - 8;

    // Battery icon shown ONLY when it is time to recharge (< 3.55V)
    if (st.sensors.batteryLow) {
        const int16_t batBadgeLeft = brandLeft - 78;
        ui::drawBatteryIcon(c, batBadgeLeft + 16, 9, st.sensors.batteryPct, true, G_BLACK, G_LIGHT_GRAY);
        c.fillRoundRect(batBadgeLeft, 24, 68, 13, 3, G_BLACK);
        drawCenteredTextFR(c, batBadgeLeft + 34, 34, &InterRegular11px, G_WHITE, "CHARGER");
        rightStart = batBadgeLeft - 6;
    }

    // Slashed Wi-Fi icon shown ONLY when disconnected during daytime (never at night)
    if (!st.lastWifiOk && !isNight) {
        const int16_t wifiX = st.sensors.batteryLow ? (brandLeft - 98) : 606;
        ui::drawWifiIcon(c, wifiX, 28, false, G_BLACK, G_DARK_GRAY);
        rightStart = wifiX - 10;
    }

    char sunBuf[24] = {};
    int16_t sunW    = 0;
    if (st.astro.sunValid) {
        char sr[8], ss[8];
        formatFrenchHour(st.astro.sunriseLocalH, sr, sizeof(sr));
        formatFrenchHour(st.astro.sunsetLocalH, ss, sizeof(ss));
        snprintf(sunBuf, sizeof(sunBuf), "%s - %s", sr, ss);
        sunW = 18 + measureTextFR(&InterRegular14px, sunBuf);
    }

    if (st.activeView == VIEW_DASHBOARD && st.tides.valid) {
        char coeffBuf[18];
        snprintf(coeffBuf, sizeof(coeffBuf), "Coeff. %u", st.tides.currentCoeff);
        const int16_t coeffW = max<int16_t>(86, measureTextFR(&InterBold14px, coeffBuf) + 18);
        constexpr int16_t coeffH = 22;
        const int16_t numGaps    = (sunW > 0) ? 3 : 2;
        const int16_t gap        = max<int16_t>(8, (rightStart - leftEnd - coeffW - sunW) / numGaps);
        const int16_t coeffX     = leftEnd + gap;
        c.fillRoundRect(coeffX, 12, coeffW, coeffH, 5, G_DARK_GRAY);
        drawCenteredTextFR(c, coeffX + coeffW / 2, 28, &InterBold14px, G_WHITE, coeffBuf);

        if (sunW > 0) {
            const int16_t sunX = coeffX + coeffW + gap;
            c.drawFastHLine(sunX, 25, 14, G_BLACK);
            c.fillCircle(sunX + 7, 22, 4, G_WHITE);
            c.drawCircle(sunX + 7, 22, 4, G_BLACK);
            drawTextFR(c, sunX + 18, 28, &InterRegular14px, G_BLACK, sunBuf);
        }
    } else if (sunW > 0) {
        const int16_t sunX = (EPD_WIDTH - sunW) / 2;
        c.drawFastHLine(sunX, 25, 14, G_BLACK);
        c.fillCircle(sunX + 7, 22, 4, G_WHITE);
        c.drawCircle(sunX + 7, 22, 4, G_BLACK);
        drawTextFR(c, sunX + 18, 28, &InterRegular14px, G_BLACK, sunBuf);
    }

    drawRightTextFR(c, 772, 27, &InterRegular13px, G_BLACK, BRAND_NAME);
}

void drawTodayCurveAndHourlyBar(Gray4Canvas& c, const DashboardState& st) {
    const TideSnapshot& ts = st.tides;
    if (!ts.valid) return;

    // Left column bounds: x=14..446 (w=432), starts cleanly right under #H2 header
    constexpr int16_t GX = 40;
    constexpr int16_t GW = 404;
    constexpr int16_t plotTop = 48;
    constexpr int16_t plotBot = 262;
    constexpr int16_t plotH   = plotBot - plotTop;

    const float minM  = floorf(ts.minHeightM * 2.0f) / 2.0f;
    const float maxM  = ceilf(ts.maxHeightM * 2.0f) / 2.0f;
    const float spanM = fmaxf(1.0f, maxM - minM);

    constexpr int16_t topPad = 28;
    constexpr int16_t botPad = 30;
    auto heightToY = [&](float hM) -> int16_t {
        const float norm = (hM - minM) / spanM;
        const int16_t py = (plotBot - botPad) - static_cast<int16_t>(norm * (plotH - topPad - botPad));
        return constrain(py, static_cast<int16_t>(plotTop + topPad), static_cast<int16_t>(plotBot - botPad));
    };

    auto hourToX = [&](float hr) -> int16_t {
        return GX + static_cast<int16_t>((hr / 24.0f) * GW + 0.5f);
    };

    // Soft editorial open plot: distinctly darker nighttime shading + dashed dawn/dusk guides
    if (st.astro.sunValid) {
        const int16_t srX = hourToX(st.astro.sunriseLocalH);
        const int16_t ssX = hourToX(st.astro.sunsetLocalH);
        auto shadeNight = [&](int16_t x0, int16_t x1) {
            for (int16_t y = plotTop; y < plotBot; ++y) {
                for (int16_t x = x0; x < x1; ++x) {
                    if (((x + y) & 1) == 0) {
                        c.drawPixel(x, y, G_LIGHT_GRAY);
                    } else if ((x & 3) == 0 && (y & 3) == 0) {
                        c.drawPixel(x, y, G_DARK_GRAY);
                    }
                }
            }
        };
        if (srX > GX + 1) shadeNight(GX + 1, srX);
        if (ssX < GX + GW) shadeNight(ssX, GX + GW);
        for (int16_t y = plotTop; y < plotBot; y += 6) {
            if (srX > GX + 2 && srX < GX + GW - 2) c.drawFastVLine(srX, y, min<int16_t>(3, plotBot - y), G_DARK_GRAY);
            if (ssX > GX + 2 && ssX < GX + GW - 2) c.drawFastVLine(ssX, y, min<int16_t>(3, plotBot - y), G_DARK_GRAY);
        }
    }

    for (int m = static_cast<int>(ceilf(minM)); m <= static_cast<int>(floorf(maxM)); m += 2) {
        const int16_t y = heightToY(static_cast<float>(m));
        drawDashedHLine(c, GX, GX + GW, y, G_DARK_GRAY, 4, 5);
        char mBuf[8];
        snprintf(mBuf, sizeof(mBuf), "%dm", m);
        drawRightTextFR(c, GX - 4, y + 5, &InterRegular14px, G_DARK_GRAY, mBuf);
    }

    // Water fill below curve
    int16_t prevPx = -1, prevPy = -1;
    for (int s = 0; s < TIDE_SAMPLES_PER_DAY; ++s) {
        const float hr = static_cast<float>(s) * (24.0f / TIDE_SAMPLES_PER_DAY);
        const int16_t px = hourToX(hr);
        const int16_t py = heightToY(ts.todaySamples[s]);
        if (prevPx >= 0 && px > prevPx) {
            for (int16_t ix = prevPx; ix < px; ++ix) {
                const float t = static_cast<float>(ix - prevPx) / static_cast<float>(px - prevPx);
                const int16_t iy = prevPy + static_cast<int16_t>((py - prevPy) * t);
                if (iy + 2 < plotBot) {
                    c.drawFastVLine(ix, iy + 2, plotBot - (iy + 2), G_LIGHT_GRAY);
                }
            }
        }
        prevPx = px;
        prevPy = py;
    }

    // Solid black 3px tide sinusoid
    prevPx = -1;
    prevPy = -1;
    for (int s = 0; s < TIDE_SAMPLES_PER_DAY; ++s) {
        const float hr = static_cast<float>(s) * (24.0f / TIDE_SAMPLES_PER_DAY);
        const int16_t px = hourToX(hr);
        const int16_t py = heightToY(ts.todaySamples[s]);
        if (prevPx >= 0) {
            drawThickLine(c, prevPx, prevPy, px, py, G_BLACK, 3);
        }
        prevPx = px;
        prevPy = py;
    }

    // Crisp bottom X-axis line
    c.drawFastHLine(GX, plotBot, GW + 1, G_DARK_GRAY);

    // Live 2px vertical progression line drawn BEFORE extrema labels & Coeff badge
    const int16_t nowX = hourToX(ts.nowLocalHour);
    const int16_t nowY = heightToY(ts.currentHeightM);
    c.drawFastVLine(nowX, plotTop, plotH, G_BLACK);
    if (nowX + 1 <= GX + GW) {
        c.drawFastVLine(nowX + 1, plotTop, plotH, G_BLACK);
    }
    c.fillCircle(nowX, nowY, 7, G_BLACK);
    c.fillCircle(nowX, nowY, 4, G_WHITE);
    c.fillCircle(nowX, nowY, 2, G_BLACK);

    // Single-line bold extrema annotations WITH crisp white halo/pill drawn AFTER needle
    const CompactTideDayMeta& today = ts.days[0];
    for (int e = 0; e < today.numEvents; ++e) {
        const CompactTideEvent& ev = today.events[e];
        const int16_t ex = hourToX(ev.localHour);
        const int16_t ey = heightToY(ev.heightM);
        c.fillCircle(ex, ey, 3, G_BLACK);

        char tBuf[8], lbl[24];
        formatFrenchHour(ev.localHour, tBuf, sizeof(tBuf));
        snprintf(lbl, sizeof(lbl), "%s · %.1fm", tBuf, ev.heightM);
        const int16_t lw = measureTextFR(&InterBold16px, lbl);
        const int16_t cx = constrain(ex, static_cast<int16_t>(GX + lw / 2 + 5),
                                     static_cast<int16_t>(GX + GW - lw / 2 - 5));

        const int16_t ty = ev.isHigh
                               ? max<int16_t>(plotTop + 17, ey - 10)
                               : min<int16_t>(plotBot - 7, ey + 22);
        const int16_t pillX = max<int16_t>(GX + 1, cx - lw / 2 - 4);
        const int16_t pillY = ty - 15;
        const int16_t pillW = min<int16_t>(lw + 8, (GX + GW - 1) - pillX);
        constexpr int16_t pillH = 20;
        c.fillRoundRect(pillX, pillY, pillW, pillH, 4, G_WHITE);
        drawCenteredTextFR(c, cx, ty, &InterBold16px, G_BLACK, lbl);
    }

    // Hour ticks along bottom of sinusoid (00h..24h every 3h)
    for (int hr = 0; hr <= 24; hr += 3) {
        const int16_t tx = hourToX(static_cast<float>(hr));
        c.drawFastVLine(tx, plotBot, 4, G_DARK_GRAY);
        char hLbl[6];
        snprintf(hLbl, sizeof(hLbl), "%02dh", hr % 24);
        if (hr == 0) {
            drawTextFR(c, tx, plotBot + 17, &InterRegular14px, G_DARK_GRAY, hLbl);
        } else if (hr == 24) {
            drawRightTextFR(c, tx, plotBot + 17, &InterRegular14px, G_DARK_GRAY, "00h");
        } else {
            drawCenteredTextFR(c, tx, plotBot + 17, &InterRegular14px, G_DARK_GRAY, hLbl);
        }
    }
}

void drawWeatherAndSeaCard(Gray4Canvas& c, const DashboardState& st, bool weatherFresh) {
    constexpr int16_t X = 14;
    constexpr int16_t Y = 290;
    constexpr int16_t W = 432;
    constexpr int16_t H = 184;

    drawThickRoundRect(c, X, Y, W, H, 8, G_BLACK, 2);
    c.fillRoundRect(X + 2, Y + 2, W - 4, 28, 6, G_LIGHT_GRAY);

    if (weatherFresh) {
        drawTextFR(c, X + 12, Y + 21, &InterBold16px, G_BLACK, "MÉTÉO & MER");

        // Age indicator only if weather hasn't been checked for more than 12 hours
        const long ageSec = static_cast<long>(st.nowUtc - st.weather.fetchedAtUtc);
        if (ageSec > 12L * 3600L) {
            const long ageH = ageSec / 3600L;
            char ageBuf[24];
            snprintf(ageBuf, sizeof(ageBuf), "il y a %ldh", ageH);
            drawRightTextFR(c, X + W - 12, Y + 21, &InterRegular13px, G_DARK_GRAY, ageBuf);
        }

        // Left half: Enlarged Air °C (28px), bold WMO label, wind/rafales, softer Mer + Houle pill
        ui::drawWeatherIcon(c, X + 40, Y + 68, 44, st.weather.wmoCode);
        char airBuf[16];
        snprintf(airBuf, sizeof(airBuf), "%.0f°C", st.weather.tempC);
        drawTextFR(c, X + 74, Y + 80, &InterBold28px, G_BLACK, airBuf);

        const char* wmoLbl = wmoToFrenchLabel(st.weather.wmoCode);
        const Gray2Font* wmoFont = (measureTextFR(&InterBold18px, wmoLbl) <= 204)
                                       ? &InterBold18px : &InterBold16px;
        drawTextFR(c, X + 14, Y + 109, wmoFont, G_BLACK, wmoLbl);

        ui::drawWindIcon(c, X + 14, Y + 120, 15, G_BLACK);
        char windBuf[40];
        snprintf(windBuf, sizeof(windBuf), "%.0f km/h (rafales %.0f km/h)",
                 st.weather.windKmh, st.weather.windGustKmh);
        const Gray2Font* wf = (measureTextFR(&InterRegular14px, windBuf) <= 186)
                                  ? &InterRegular14px
                                  : ((measureTextFR(&InterRegular13px, windBuf) <= 186)
                                         ? &InterRegular13px : &InterRegular11px);
        drawTextFR(c, X + 34, Y + 131, wf, G_DARK_GRAY, windBuf);

        c.fillRoundRect(X + 12, Y + 142, 208, 32, 5, G_DARK_GRAY);
        char marineBuf[36];
        if (st.weather.marineValid) {
            snprintf(marineBuf, sizeof(marineBuf), "Mer %.0f°C · Houle %.1fm",
                     st.weather.seaTempC, st.weather.waveHeightM);
        } else {
            snprintf(marineBuf, sizeof(marineBuf), "Mer --°C · Houle --m");
        }
        const Gray2Font* mf = (measureTextFR(&InterBold16px, marineBuf) <= 198)
                                  ? &InterBold16px : &InterBold14px;
        drawCenteredTextFR(c, X + 116, Y + 164, mf, G_WHITE, marineBuf);

        // Right half: 3-day forecast (enlarged readable print & icons)
        const int16_t FX   = X + 226;
        const int16_t colW = 68;
        for (int d = 1; d <= 3; ++d) {
            const int16_t cx = FX + (d - 1) * colW + colW / 2;
            c.drawFastVLine(FX + (d - 1) * colW, Y + 36, H - 44, G_LIGHT_GRAY);

            char dayLbl[16];
            if (st.tides.valid && d < TIDE_DAYS_WINDOW) {
                snprintf(dayLbl, sizeof(dayLbl), "%s %d",
                         kWeekdaysShort[st.tides.days[d].weekday % 7],
                         st.tides.days[d].day);
            } else {
                snprintf(dayLbl, sizeof(dayLbl), "J+%d", d);
            }
            const Gray2Font* df = (measureTextFR(&InterBold16px, dayLbl) <= (colW - 4))
                                      ? &InterBold16px : &InterBold14px;
            drawCenteredTextFR(c, cx, Y + 56, df, G_BLACK, dayLbl);

            ui::drawWeatherIcon(c, cx, Y + 92, 32, st.weather.days[d].wmoCode);

            char maxStr[12], minStr[12];
            snprintf(maxStr, sizeof(maxStr), "%.0f°C", st.weather.days[d].tempMaxC);
            snprintf(minStr, sizeof(minStr), "%.0f°C", st.weather.days[d].tempMinC);
            drawCenteredTextFR(c, cx, Y + 138, &InterBold18px, G_BLACK, maxStr);
            drawCenteredTextFR(c, cx, Y + 164, &InterRegular16px, G_DARK_GRAY, minStr);
        }
    } else {
        // Graceful offline alternative: large-print 4-day Coefficient numbers WITHOUT "Dem."
        drawTextFR(c, X + 12, Y + 21, &InterBold16px, G_BLACK, "COEFFICIENTS À VENIR");

        const int16_t colW = (W - 24) / 4;
        for (int i = 0; i < 4; ++i) {
            const CompactTideDayMeta& d = st.tides.days[i];
            const int16_t colX = X + 12 + i * colW;
            const int16_t cx   = colX + colW / 2;
            const uint8_t cMax = max(d.amCoeff, d.pmCoeff);

            if (i > 0) {
                c.drawFastVLine(colX, Y + 36, H - 44, G_LIGHT_GRAY);
            }

            char dLbl[16];
            if (i == 0) snprintf(dLbl, sizeof(dLbl), "Auj.");
            else snprintf(dLbl, sizeof(dLbl), "%s %d", kWeekdaysShort[d.weekday % 7], d.day);
            drawCenteredTextFR(c, cx, Y + 56, &InterBold16px, G_DARK_GRAY, dLbl);

            c.fillRoundRect(cx - 38, Y + 67, 76, 52, 6, G_LIGHT_GRAY);
            c.drawRoundRect(cx - 38, Y + 67, 76, 52, 6, G_BLACK);
            char cStr[8];
            snprintf(cStr, sizeof(cStr), "%u", cMax);
            drawCenteredTextFR(c, cx, Y + 104, &InterBold28px, G_BLACK, cStr);

            float bestBmH = -1.0f;
            float minBmM  = 99.0f;
            for (int e = 0; e < d.numEvents; ++e) {
                if (!d.events[e].isHigh && d.events[e].heightM < minBmM) {
                    minBmM  = d.events[e].heightM;
                    bestBmH = d.events[e].localHour;
                }
            }
            if (bestBmH >= 0.0f) {
                char bmStr[8];
                formatFrenchHour(bestBmH, bmStr, sizeof(bmStr));
                drawCenteredTextFR(c, cx, Y + 142, &InterRegular16px, G_DARK_GRAY, "Basse mer");
                drawCenteredTextFR(c, cx, Y + 167, &InterBold18px, G_BLACK, bmStr);
            }
        }
    }
}

void formatPortWin(const PortAccessWindow& w, char* out, size_t len, bool compact) {
    char s[8], e[8];
    if (w.startsBeforeMidnight) {
        snprintf(s, sizeof(s), "00h00");
    } else {
        formatFrenchHour(w.openHour, s, sizeof(s));
    }
    if (w.endsAfterMidnight) {
        snprintf(e, sizeof(e), "00h00");
    } else {
        formatFrenchHour(w.closeHour, e, sizeof(e));
    }
    snprintf(out, len, compact ? "%s-%s" : "%s - %s", s, e);
}

const char* pickCoquesQuip(const CoquesSlot& sl, uint32_t& usedMask, bool weatherFresh) {
    struct QuipEntry { uint8_t id; const char* text; };
    auto pickUnseen = [&](const QuipEntry* list, size_t n) -> const char* {
        for (size_t i = 0; i < n; ++i) {
            if (!(usedMask & (1U << list[i].id))) {
                usedMask |= (1U << list[i].id);
                return list[i].text;
            }
        }
        return nullptr;
    };

    if (sl.lightRainFallback) {
        static const QuipEntry kRainQuips[] = {
            { 0, "Un peu de bruine : sors le ciré jaune !" },
            { 1, "Ciré jaune requis, elles s'en fichent" }
        };
        if (const char* q = pickUnseen(kRainQuips, 2)) return q;
    }

    if (sl.coeff >= 90) {
        static const QuipEntry kHugeQuips[] = {
            { 2, "Grande marée : sors vite le râteau !" },
            { 3, "Coeff. géant : la baie se découvre loin" }
        };
        if (const char* q = pickUnseen(kHugeQuips, 2)) return q;
    }

    if (sl.weekday == 0 || sl.weekday == 6) {
        static const QuipEntry kWkndQuips[] = {
            { 4, "Sortie week-end, sans rater le repas !" },
            { 5, "Bon plan du week-end à marée basse" }
        };
        if (const char* q = pickUnseen(kWkndQuips, 2)) return q;
    }

    if (sl.depHour < 9.5f) {
        static const QuipEntry kMornQuips[] = {
            { 6, "À la fraîche, avant les touristes !" },
            { 7, "Réveil matin, panier plein garanti" }
        };
        if (const char* q = pickUnseen(kMornQuips, 2)) return q;
    }

    if (sl.coeff >= COQUES_MIN_GOOD_COEFF) {
        static const QuipEntry kGoodQuips[] = {
            { 8,  "Top semaine ! En avant avec le seau" },
            { 9,  "Belle marée sèche, parfait avant dîner" },
            { 10, "Marée généreuse : elles sont de sortie" }
        };
        if (const char* q = pickUnseen(kGoodQuips, 3)) return q;
    }

    if (weatherFresh && sl.dayIdx < 7 && sl.weatherWmo <= 2) {
        static const QuipEntry kSunQuips[] = {
            { 11, "Ciel dégagé : balade au sec sur l'estran" },
            { 12, "Grand beau temps, bottes recommandées" }
        };
        if (const char* q = pickUnseen(kSunQuips, 2)) return q;
    }

    static const QuipEntry kFallbackQuips[] = {
        { 13, "Morte-eau... faudra chercher un peu !" },
        { 14, "Petite marée, mais meilleur qu'un lundi" },
        { 15, "Le râteau s'ennuie dans le garage" },
        { 16, "Créneau tranquille hors des repas" }
    };
    if (const char* q = pickUnseen(kFallbackQuips, 4)) return q;
    return "Créneau sec entre deux marées";
}

void formatSlotDayLabel(uint8_t dayIdx, uint8_t weekday, uint8_t day,
                        char* out, size_t len) {
    if (dayIdx == 0) snprintf(out, len, "Auj. %d", day);
    else snprintf(out, len, "%s %d", kWeekdaysShort[weekday % 7], day);
}

void formatContextWeatherDesc(uint8_t wmo, bool weatherFresh, uint8_t avgWindKmh,
                              uint8_t windDirOct, bool includeWindDir, float avgWaveM,
                              char* out, size_t len) {
    if (!weatherFresh) {
        out[0] = '\0';
        return;
    }
    const char* sky = "Ciel sec";
    if (isRainyWmo(wmo)) sky = "Risque d'averse";
    else if (wmo == 0)   sky = "Grand soleil";
    else if (wmo <= 2)   sky = "Éclaircies";

    const char* dir = includeWindDir ? windOctantToFrench(windDirOct) : "";
    char windPart[24] = {};
    if (avgWindKmh > 0 && dir[0] != '\0') snprintf(windPart, sizeof(windPart), "%u km/h %s", avgWindKmh, dir);
    else if (avgWindKmh > 0)              snprintf(windPart, sizeof(windPart), "%u km/h", avgWindKmh);

    if (windPart[0] != '\0' && avgWaveM >= 0.0f) {
        snprintf(out, len, "%s · %s · houle %.1fm", sky, windPart, avgWaveM);
    } else if (windPart[0] != '\0') {
        snprintf(out, len, "%s · %s", sky, windPart);
    } else if (avgWaveM >= 0.0f) {
        snprintf(out, len, "%s · houle %.1fm", sky, avgWaveM);
    } else {
        snprintf(out, len, "%s", sky);
    }
}

const char* pickBoatQuip(const BoatTourSlot& bt, bool weatherFresh) {
    if (!weatherFresh) return "Belle fenêtre de jour, cap au large !";
    if (bt.maxWmo <= 1 && bt.avgWindKmh <= BOAT_CALM_WIND_KMH) {
        return "Grand beau temps, cap au large !";
    }
    if (bt.avgWaveM >= 0.0f && bt.avgWaveM <= 1.0f && bt.avgWindKmh <= BOAT_CALM_WIND_KMH) {
        return "Mer calme, parfait pour flâner !";
    }
    if (!bt.dryWeather) return "Quelques gouttes : ciré conseillé !";
    return "Belle fenêtre calme sur la baie !";
}

void drawSortieBateauCard(Gray4Canvas& c, int16_t x, int16_t y, int16_t w, int16_t h,
                          const PortAccessInfo& port, bool weatherFresh) {
    if (!port.valid) return;

    drawThickRoundRect(c, x, y, w, h, 9, G_BLACK, 2);
    c.fillRoundRect(x + 2, y + 2, w - 4, 28, 7, G_LIGHT_GRAY);
    drawTextFR(c, x + 12, y + 21, &InterBold16px, G_BLACK, "SORTIE EN BATEAU");

    const char* badgeTxt = port.openNow ? "PORT OUVERT" : "PORT FERMÉ";
    if (port.openNow) {
        c.fillRoundRect(x + w - 116, y + 5, 108, 21, 4, G_DARK_GRAY);
        drawCenteredTextFR(c, x + w - 62, y + 19, &InterBold12px, G_WHITE, badgeTxt);
    } else {
        c.fillRoundRect(x + w - 116, y + 5, 108, 21, 4, G_WHITE);
        c.drawRoundRect(x + w - 116, y + 5, 108, 21, 4, G_BLACK);
        drawCenteredTextFR(c, x + w - 62, y + 19, &InterBold12px, G_BLACK, badgeTxt);
    }

    const int16_t cardY = y + 36;
    const int16_t cardH = h - 46;
    c.fillRoundRect(x + 10, cardY, w - 20, cardH, 6, G_WHITE);
    c.drawRoundRect(x + 10, cardY, w - 20, cardH, 6, G_DARK_GRAY);

    // Unified senior large-print card (18px primary row, 16px context + wrapped quip)
    const BoatTourSlot& bt = port.bestTour3h;
    if (!bt.valid) {
        drawCenteredTextFR(c, x + w / 2, cardY + cardH / 2 - 8, &InterBold16px, G_DARK_GRAY,
                           bt.unsafeWeek ? "Conditions trop agitées"
                                         : "Pas de fenêtre > 2h de jour");
        drawCenteredTextFR(c, x + w / 2, cardY + cardH / 2 + 20, &InterRegular14px, G_DARK_GRAY,
                           "Voir détail complet sur la carte Bateau");
        return;
    }

    char dayStr[16], sStr[8], eStr[8], winTxt[24], durBuf[16];
    formatSlotDayLabel(bt.dayIdx, bt.weekday, bt.day, dayStr, sizeof(dayStr));
    formatFrenchHour(bt.startHour, sStr, sizeof(sStr));
    formatFrenchHour(bt.endHour, eStr, sizeof(eStr));
    snprintf(winTxt, sizeof(winTxt), "%s - %s", sStr, eStr);

    const int durMin = max(120, static_cast<int>(roundf((bt.endHour - bt.startHour) * 60.0f)));
    snprintf(durBuf, sizeof(durBuf), "%dh%02d", durMin / 60, durMin % 60);

    char line2[84];
    if (weatherFresh) {
        if (bt.avgWindKmh > 0 && bt.avgWaveM >= 0.0f) {
            snprintf(line2, sizeof(line2), "Durée %s · %u km/h · Houle %.1fm",
                     durBuf, bt.avgWindKmh, bt.avgWaveM);
        } else if (bt.avgWindKmh > 0) {
            snprintf(line2, sizeof(line2), "Durée %s · Vent %u km/h",
                     durBuf, bt.avgWindKmh);
        } else if (bt.avgWaveM >= 0.0f) {
            snprintf(line2, sizeof(line2), "Durée %s · Houle %.1fm",
                     durBuf, bt.avgWaveM);
        } else {
            snprintf(line2, sizeof(line2), "Durée %s · %s",
                     durBuf, wmoToFrenchLabel(bt.maxWmo));
        }
    } else {
        snprintf(line2, sizeof(line2), "Durée %s · Hors-ligne", durBuf);
    }
    const int16_t maxLine2W = w - 36;
    const Gray2Font* f2 = &InterRegular13px;
    if (measureTextFR(&InterRegular16px, line2) <= maxLine2W) {
        f2 = &InterRegular16px;
    } else if (measureTextFR(&InterRegular14px, line2) <= maxLine2W) {
        f2 = &InterRegular14px;
    }

    const char* quip = pickBoatQuip(bt, weatherFresh);
    const Gray2Font* fq = (measureTextFR(&InterRegular16px, quip) <= (w - 36))
                              ? &InterRegular16px : &InterRegular14px;
    char q1[64], q2[64];
    const int nLines = wrapTwoLines(fq, w - 36, quip, q1, sizeof(q1), q2, sizeof(q2));

    constexpr int16_t qStep = 21;
    const int16_t gap = (nLines <= 1)
                            ? constrain(static_cast<int16_t>((cardH - 60) / 2), 32, 42)
                            : constrain(static_cast<int16_t>((cardH - 74) / 2), 27, 36);
    const int16_t contentH = (nLines <= 1) ? (14 + gap * 2 + 2)
                                           : (14 + gap * 2 + qStep + 2);
    const int16_t y1 = cardY + (cardH - contentH) / 2 + 14;
    const int16_t y2 = y1 + gap;
    const int16_t y3 = y2 + gap;

    ui::drawStarRating(c, x + 18, y1 - 7, 7, bt.stars > 0 ? bt.stars : 2, 3, G_BLACK);
    drawTextFR(c, x + 68, y1, &InterRegular18px, G_BLACK, dayStr);
    drawRightTextFR(c, x + w - 18, y1, &InterRegular18px, G_BLACK, winTxt);
    drawTextFR(c, x + 18, y2, f2, G_DARK_GRAY, line2);
    if (nLines <= 1) {
        drawTextFR(c, x + 18, y3, fq, G_BLACK, q1);
    } else {
        drawTextFR(c, x + 18, y3, fq, G_BLACK, q1);
        drawTextFR(c, x + 18, y3 + qStep, fq, G_BLACK, q2);
    }
}

void drawCoquesAndSailingColumn(Gray4Canvas& c, const DashboardState& st, bool weatherFresh) {
    constexpr int16_t X     = 458;
    constexpr int16_t Y     = 48;
    constexpr int16_t W     = 328;
    constexpr int16_t Y_END = 474;
    constexpr int16_t GAP   = 10;

    const bool arsClosed  = (st.weather.arsLevel == 3);
    const bool arsWarn    = (st.weather.arsLevel == 2);
    const bool arsToleree = (st.weather.arsLevel == 1);
    const bool rainAlert  = weatherFresh && st.weather.rainAlert48h;
    const bool windAlert  = weatherFresh && (st.weather.windGustKmh >= COQUES_WIND_GUST_ALERT_KMH);
    const bool waveAlert  = weatherFresh && st.weather.marineValid &&
                            (st.weather.waveHeightM >= COQUES_WAVE_ALERT_M);
    const bool hasAlert   = arsClosed || arsWarn || arsToleree || rainAlert || windAlert || waveAlert;

    const int16_t COQUES_H = hasAlert ? 238 : 208;
    const int16_t BOAT_H   = (Y_END - Y) - COQUES_H - GAP; // 178 with alert, 208 without

    // 1. Top Card: PÊCHE AUX COQUES (single best outing of next 5 days, senior large print)
    drawThickRoundRect(c, X, Y, W, COQUES_H, 9, G_BLACK, 2);
    c.fillRoundRect(X + 2, Y + 2, W - 4, 28, 7, G_LIGHT_GRAY);
    drawTextFR(c, X + 12, Y + 21, &InterBold16px, G_BLACK, "PÊCHE AUX COQUES");

    int16_t curY = Y + 36;
    if (hasAlert) {
        char arsNoSite[96] = {};
        formatArsDetailForMain(st.weather.arsDetail, arsNoSite, sizeof(arsNoSite));

        char line1[64] = {};
        char line2[72] = {};
        bool isLightCard = false;
        uint8_t boxCol   = G_DARK_GRAY;

        if (arsClosed) {
            boxCol = G_BLACK;
            snprintf(line1, sizeof(line1), "PÊCHE INTERDITE");
            snprintf(line2, sizeof(line2), "%s",
                     (arsNoSite[0] != '\0') ? arsNoSite : "Arrêté préfectoral / sanitaire");
        } else if (rainAlert) {
            snprintf(line1, sizeof(line1), "PÊCHE DÉCONSEILLÉE");
            snprintf(line2, sizeof(line2), "Attendre 48h après les fortes pluies");
        } else if (arsWarn) {
            snprintf(line1, sizeof(line1), "PÊCHE DÉCONSEILLÉE");
            snprintf(line2, sizeof(line2), "%s",
                     (st.weather.arsAdvice[0] != '\0') ? st.weather.arsAdvice
                                                       : "Cuisson indispensable");
        } else if (arsToleree) {
            isLightCard = true;
            boxCol      = G_LIGHT_GRAY;
            snprintf(line1, sizeof(line1), "PÊCHE TOLÉRÉE");
            snprintf(line2, sizeof(line2), "%s",
                     (st.weather.arsAdvice[0] != '\0') ? st.weather.arsAdvice
                                                       : "Cuisson recommandée");
        } else if (windAlert) {
            snprintf(line1, sizeof(line1), "PRUDENCE : VENT FORT");
            snprintf(line2, sizeof(line2), "Rafales à %.0f km/h sur l'estran",
                     st.weather.windGustKmh);
        } else if (waveAlert) {
            snprintf(line1, sizeof(line1), "PRUDENCE : FORTE HOULE");
            snprintf(line2, sizeof(line2), "Houle de %.1f m au bord de l'eau",
                     st.weather.waveHeightM);
        }

        constexpr int16_t boxH = 54;
        if (isLightCard) {
            fillMistRoundRect(c, X + 10, curY, W - 20, boxH, 6);
            c.drawRoundRect(X + 10, curY, W - 20, boxH, 6, G_DARK_GRAY);
        } else {
            c.fillRoundRect(X + 10, curY, W - 20, boxH, 6, boxCol);
        }
        const uint8_t tCol = isLightCard ? G_BLACK : G_WHITE;
        const uint8_t dCol = isLightCard ? G_DARK_GRAY : G_LIGHT_GRAY;
        const Gray2Font* f1 = (measureTextFR(&InterBold16px, line1) <= (W - 28))
                                  ? &InterBold16px
                                  : ((measureTextFR(&InterBold14px, line1) <= (W - 28))
                                         ? &InterBold14px : &InterBold12px);
        const Gray2Font* f2 = &InterRegular11px;
        if (measureTextFR(&InterRegular16px, line2) <= (W - 28)) {
            f2 = &InterRegular16px;
        } else if (measureTextFR(&InterRegular14px, line2) <= (W - 28)) {
            f2 = &InterRegular14px;
        } else if (measureTextFR(&InterRegular13px, line2) <= (W - 28)) {
            f2 = &InterRegular13px;
        }
        drawCenteredTextFR(c, X + W / 2, curY + 23, f1, tCol, line1);
        drawCenteredTextFR(c, X + W / 2, curY + 45, f2, dCol, line2);
        curY += boxH + 8;
    }

    const int16_t cardH = (Y + COQUES_H - 10) - curY;
    c.fillRoundRect(X + 10, curY, W - 20, cardH, 6, G_WHITE);
    c.drawRoundRect(X + 10, curY, W - 20, cardH, 6, G_DARK_GRAY);

    const CoquesPlan& plan = st.tides.coques;
    if (plan.count == 0) {
        drawCenteredTextFR(c, X + W / 2, curY + cardH / 2 - 8, &InterBold16px, G_BLACK,
                           "Aucun créneau optimal");
        drawCenteredTextFR(c, X + W / 2, curY + cardH / 2 + 20, &InterRegular14px, G_DARK_GRAY,
                           "Les coques font la grasse mat'");
    } else {
        const int bestIdx = (plan.bestIndex >= 0 && plan.bestIndex < plan.count) ? plan.bestIndex : 0;
        const CoquesSlot& sl = plan.slots[bestIdx];

        char dayTxt[20], depStr[8], rightTxt[24], bmStr[8], bmCoeffTxt[48];
        formatSlotDayLabel(sl.dayIdx, sl.weekday, sl.day, dayTxt, sizeof(dayTxt));
        formatFrenchHour(sl.depHour, depStr, sizeof(depStr));
        formatFrenchHour(sl.bmHour, bmStr, sizeof(bmStr));
        snprintf(rightTxt, sizeof(rightTxt), "Départ %s", depStr);
        snprintf(bmCoeffTxt, sizeof(bmCoeffTxt), "Basse mer %s (%.1fm) · Coeff. %u",
                 bmStr, sl.bmHeightM, sl.coeff);

        uint32_t usedQuipMask = 0;
        const char* quip = pickCoquesQuip(sl, usedQuipMask, weatherFresh);

        const Gray2Font* fBm = (measureTextFR(&InterRegular16px, bmCoeffTxt) <= (W - 36))
                                   ? &InterRegular16px : &InterRegular14px;
        const Gray2Font* fQuip = (measureTextFR(&InterRegular16px, quip) <= (W - 36))
                                     ? &InterRegular16px : &InterRegular14px;
        char q1[64], q2[64];
        const int nLines = wrapTwoLines(fQuip, W - 36, quip, q1, sizeof(q1), q2, sizeof(q2));

        constexpr int16_t qStep = 21;
        const int16_t gap = (nLines <= 1)
                                ? constrain(static_cast<int16_t>((cardH - 60) / 2), 32, 42)
                                : constrain(static_cast<int16_t>((cardH - 74) / 2), 27, 36);
        const int16_t contentH = (nLines <= 1) ? (14 + gap * 2 + 2)
                                               : (14 + gap * 2 + qStep + 2);
        const int16_t y1 = curY + (cardH - contentH) / 2 + 14;
        const int16_t y2 = y1 + gap;
        const int16_t y3 = y2 + gap;

        ui::drawStarRating(c, X + 18, y1 - 7, 7, sl.stars, 3, G_BLACK);
        drawTextFR(c, X + 68, y1, &InterRegular18px, G_BLACK, dayTxt);
        drawRightTextFR(c, X + W - 18, y1, &InterRegular18px, G_BLACK, rightTxt);
        drawTextFR(c, X + 18, y2, fBm, G_DARK_GRAY, bmCoeffTxt);
        if (nLines <= 1) {
            drawTextFR(c, X + 18, y3, fQuip, G_BLACK, q1);
        } else {
            drawTextFR(c, X + 18, y3, fQuip, G_BLACK, q1);
            drawTextFR(c, X + 18, y3 + qStep, fQuip, G_BLACK, q2);
        }
    }

    // 2. Bottom Card: SORTIE EN BATEAU (maximum safe range, matching large print)
    const int16_t boatY = Y + COQUES_H + GAP;
    drawSortieBateauCard(c, X, boatY, W, BOAT_H, st.tides.portPouliguen, weatherFresh);
}

void renderViewDashboardMain(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    const bool weatherFresh = isWeatherFresh(st);
    drawHeaderBar(c, st);
    drawTodayCurveAndHourlyBar(c, st);
    drawWeatherAndSeaCard(c, st, weatherFresh);
    drawCoquesAndSailingColumn(c, st, weatherFresh);
}

void formatPortWinsShort(const PortAccessWindow* wins, uint8_t count, char* out, size_t len) {
    if (count == 0) {
        snprintf(out, len, "Aucun passage");
        return;
    }
    char w0[16];
    formatPortWin(wins[0], w0, sizeof(w0), true);
    if (count == 1) {
        snprintf(out, len, "%s", w0);
    } else {
        char w1[16];
        formatPortWin(wins[1], w1, sizeof(w1), true);
        snprintf(out, len, "%s · %s", w0, w1);
    }
}

void formatWindCompact(uint8_t avgWindKmh, uint8_t dirOct, bool weatherFresh,
                       char* out, size_t len) {
    if (!weatherFresh || avgWindKmh == 0) {
        snprintf(out, len, "--");
        return;
    }
    const char* dir = windOctantToFrench(dirOct);
    if (dir[0] != '\0') snprintf(out, len, "%u km/h %s", avgWindKmh, dir);
    else                snprintf(out, len, "%u km/h", avgWindKmh);
}

void drawDetailDayLabel(Gray4Canvas& c, int16_t x, int16_t y, uint8_t dayIdx,
                        uint8_t weekday, uint8_t day, uint8_t month,
                        bool highlight, bool fullName) {
    char dTxt[28];
    if (dayIdx == 0) {
        snprintf(dTxt, sizeof(dTxt), fullName ? "Aujourd'hui %d %s" : "Auj. %d %s",
                 day, kMonthsShort[(month - 1) % 12]);
    } else if (fullName) {
        snprintf(dTxt, sizeof(dTxt), "%s %d %s",
                 kWeekdaysFull[weekday % 7], day, kMonthsShort[(month - 1) % 12]);
    } else {
        snprintf(dTxt, sizeof(dTxt), "%s %d %s",
                 kWeekdaysShort[weekday % 7], day, kMonthsShort[(month - 1) % 12]);
    }
    drawTextFR(c, x, y, highlight ? &InterBold14px : &InterRegular14px, G_BLACK, dTxt);
}

void renderViewTides5d(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);
    drawHeaderBar(c, st);

    const bool weatherFresh = isWeatherFresh(st);

    drawTextFR(c, 16, 65, &InterBold16px, G_BLACK, "PROCHAINES MARÉES");
    drawRightTextFR(c, 784, 65, &InterRegular14px,
                    G_DARK_GRAY, "Baie de La Baule · Le Pouliguen");

    constexpr int16_t TX    = 16;
    constexpr int16_t TY    = 76;
    constexpr int16_t TW    = 768;
    constexpr int16_t HDR_H = 28;
    constexpr int16_t ROW_H = 74;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 12,  TY + 19, &InterBold14px, G_WHITE, "Date & Vent");
    drawCenteredTextFR(c, TX + 232, TY + 19, &InterBold14px, G_WHITE, "Coefficient");
    drawCenteredTextFR(c, TX + 344, TY + 19, &InterBold14px, G_WHITE, "Marée 1");
    drawCenteredTextFR(c, TX + 462, TY + 19, &InterBold14px, G_WHITE, "Marée 2");
    drawCenteredTextFR(c, TX + 580, TY + 19, &InterBold14px, G_WHITE, "Marée 3");
    drawCenteredTextFR(c, TX + 698, TY + 19, &InterBold14px, G_WHITE, "Marée 4");

    for (int dIdx = 0; dIdx < 5; ++dIdx) {
        const CompactTideDayMeta& d = st.tides.days[dIdx];
        const DayWindSummary& ws    = st.tides.dayWind[dIdx];
        const int16_t ry = TY + HDR_H + dIdx * ROW_H;

        c.drawFastHLine(TX, ry + ROW_H, TW, G_DARK_GRAY);

        drawDetailDayLabel(c, TX + 12, ry + 28, static_cast<uint8_t>(dIdx),
                           d.weekday, d.day, d.month, false, true);

        // Wind speed + literal cardinal compass arrow (no Today highlight, no port info)
        ui::drawWindIcon(c, TX + 12, ry + 43, 13, G_DARK_GRAY);
        if (weatherFresh && ws.avgWindKmh > 0) {
            char windBase[24];
            snprintf(windBase, sizeof(windBase), "Vent : %u km/h", ws.avgWindKmh);
            drawTextFR(c, TX + 29, ry + 53, &InterRegular13px, G_DARK_GRAY, windBase);
            const char* dir = windOctantToFrench(ws.dirOctant);
            if (dir[0] != '\0') {
                const int16_t arrowCx = TX + 29 + measureTextFR(&InterRegular13px, windBase) + 10;
                ui::drawCompassArrow(c, arrowCx, ry + 48, ws.dirOctant, G_BLACK);
                drawTextFR(c, arrowCx + 8, ry + 53, &InterBold14px, G_BLACK, dir);
            }
        } else {
            drawTextFR(c, TX + 29, ry + 53, &InterRegular13px, G_DARK_GRAY, "Vent : -- (hors-ligne)");
        }

        char coeffBuf[16];
        snprintf(coeffBuf, sizeof(coeffBuf), "%u / %u", d.amCoeff, d.pmCoeff);
        drawCenteredTextFR(c, TX + 232, ry + 43, &InterBold18px, G_BLACK, coeffBuf);

        static const int16_t colCx[4] = { 344, 462, 580, 698 };
        for (int e = 0; e < 4; ++e) {
            if (e < d.numEvents) {
                char tb[8], line1[20], line2[12];
                formatFrenchHour(d.events[e].localHour, tb, sizeof(tb));
                snprintf(line1, sizeof(line1), "%s %s",
                         d.events[e].isHigh ? "Pleine" : "Basse", tb);
                snprintf(line2, sizeof(line2), "%.2f m", d.events[e].heightM);
                drawCenteredTextFR(c, TX + colCx[e], ry + 30, &InterBold14px, G_BLACK, line1);
                drawCenteredTextFR(c, TX + colCx[e], ry + 53, &InterRegular13px, G_DARK_GRAY, line2);
            } else {
                drawCenteredTextFR(c, TX + colCx[e], ry + 42, &InterRegular14px, G_DARK_GRAY, "-");
            }
        }
    }
}

void renderViewCoques5d(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);
    drawHeaderBar(c, st);

    const bool weatherFresh = isWeatherFresh(st);
    const bool arsClosed    = (st.weather.arsLevel == 3);
    const bool arsWarn      = (st.weather.arsLevel == 2);
    const bool arsToleree   = (st.weather.arsLevel == 1);
    const bool rainAlert    = weatherFresh && st.weather.rainAlert48h;
    const bool hasAlert     = arsClosed || arsWarn || arsToleree || rainAlert;

    drawTextFR(c, 16, 64, &InterBold16px, G_BLACK, "PÊCHE AUX COQUES");
    drawRightTextFR(c, 784, 64, &InterRegular14px, G_DARK_GRAY,
                    "Critères : sortie de jour, à basse mer");

    int16_t TY = 76;
    if (hasAlert) {
        char alertLine1[100] = {};
        char alertLine2[110] = {};
        uint8_t bg = G_DARK_GRAY;
        uint8_t fg = G_WHITE;
        uint8_t sub = G_LIGHT_GRAY;
        bool outline = false;

        const bool highEcoli = (st.weather.arsEcoli > 700);
        if (arsClosed) {
            bg = G_BLACK;
            snprintf(alertLine1, sizeof(alertLine1), "PÊCHE INTERDITE · %s",
                     (st.weather.arsDetail[0] != '\0') ? st.weather.arsDetail : "Arrêté préfectoral / ARS");
            if (highEcoli) {
                snprintf(alertLine2, sizeof(alertLine2),
                         "Forte contamination (E. coli : %u / 100g) — ne pas consommer de coquillages",
                         st.weather.arsEcoli);
            } else {
                snprintf(alertLine2, sizeof(alertLine2),
                         "Fermeture sanitaire ou préfectorale en cours — ne pas consommer de coquillages");
            }
        } else if (rainAlert) {
            snprintf(alertLine1, sizeof(alertLine1),
                     "PÊCHE DÉCONSEILLÉE · Fortes pluies récentes (%.0f mm / 48h)",
                     st.weather.rainPast48hMm);
            snprintf(alertLine2, sizeof(alertLine2),
                     "Les ruissellements polluent l'estran : attendre 48h après les fortes pluies");
        } else if (arsWarn) {
            snprintf(alertLine1, sizeof(alertLine1), "PÊCHE DÉCONSEILLÉE · %s · %s",
                     (st.weather.arsAdvice[0] != '\0') ? st.weather.arsAdvice : "Cuisson indispensable",
                     st.weather.arsDetail);
            if (highEcoli) {
                snprintf(alertLine2, sizeof(alertLine2),
                         "Contamination significative (E. coli : %u / 100g) · rincer et bien cuire (< 24h)",
                         st.weather.arsEcoli);
            } else {
                snprintf(alertLine2, sizeof(alertLine2),
                         "Épisodes de contamination possibles : rincer à l'eau de mer et bien cuire (< 24h)");
            }
        } else {
            bg = G_LIGHT_GRAY;
            fg = G_BLACK;
            sub = G_DARK_GRAY;
            outline = true;
            snprintf(alertLine1, sizeof(alertLine1), "PÊCHE TOLÉRÉE · %s · %s",
                     (st.weather.arsAdvice[0] != '\0') ? st.weather.arsAdvice : "Cuisson recommandée",
                     st.weather.arsDetail);
            if (highEcoli) {
                snprintf(alertLine2, sizeof(alertLine2),
                         "E. coli : %u / 100g · laver à l'eau de mer, garder au frais (< 10°C) et cuire",
                         st.weather.arsEcoli);
            } else {
                snprintf(alertLine2, sizeof(alertLine2),
                         "Conseils ARS : laver à l'eau de mer, garder au frais (< 10°C) et consommer < 24h");
            }
        }
        if (outline) {
            fillMistRoundRect(c, 16, 72, 768, 56, 6);
            c.drawRoundRect(16, 72, 768, 56, 6, G_DARK_GRAY);
        } else {
            c.fillRoundRect(16, 72, 768, 56, 6, bg);
        }
        const Gray2Font* af1 = (measureTextFR(&InterBold16px, alertLine1) <= 744)
                                   ? &InterBold16px : &InterBold14px;
        const Gray2Font* af2 = (measureTextFR(&InterRegular14px, alertLine2) <= 744)
                                   ? &InterRegular14px : &InterRegular13px;
        drawCenteredTextFR(c, EPD_WIDTH / 2, 95, af1, fg, alertLine1);
        drawCenteredTextFR(c, EPD_WIDTH / 2, 120, af2, sub, alertLine2);
        TY = 134;
    }

    constexpr int16_t TX    = 16;
    constexpr int16_t TW    = 768;
    constexpr int16_t HDR_H = 28;
    const int16_t ROW_H = hasAlert ? 62 : 74;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 10,  TY + 19, &InterBold14px, G_WHITE, "Jour");
    drawCenteredTextFR(c, TX + 180, TY + 19, &InterBold14px, G_WHITE, "Note");
    drawCenteredTextFR(c, TX + 248, TY + 19, &InterBold14px, G_WHITE, "Départ");
    drawCenteredTextFR(c, TX + 354, TY + 19, &InterBold14px, G_WHITE, "Basse mer");
    drawCenteredTextFR(c, TX + 442, TY + 19, &InterBold14px, G_WHITE, "Coeff.");
    drawTextFR(c, TX + 486, TY + 19, &InterBold14px, G_WHITE, "Météo & Conditions");

    for (int dIdx = 0; dIdx < DETAIL_PLAN_DAYS; ++dIdx) {
        const CoquesDayDetail& dd = st.tides.coquesDays[dIdx];
        const int16_t ry  = TY + HDR_H + dIdx * ROW_H;
        const int16_t mid = ry + ROW_H / 2 + 5;

        if (dd.isBestDay) {
            c.fillRect(TX, ry + 1, TW, ROW_H - 2, G_LIGHT_GRAY);
            c.fillRect(TX, ry + 1, 5, ROW_H - 2, G_BLACK);
        }
        c.drawFastHLine(TX, ry + ROW_H, TW, G_DARK_GRAY);

        drawDetailDayLabel(c, TX + 10, mid, static_cast<uint8_t>(dIdx),
                           dd.weekday, dd.day, dd.month, dd.isBestDay, true);

        if (dd.bmHour > 0.0f) {
            if (dd.stars > 0) {
                ui::drawStarRating(c, TX + 160, mid - 5, 5, dd.stars, 3, G_BLACK);
            } else {
                ui::drawNoEntryIcon(c, TX + 180, mid - 5, 7, G_BLACK);
            }

            char depStr[8];
            formatFrenchHour(dd.depHour, depStr, sizeof(depStr));
            drawCenteredTextFR(c, TX + 248, mid,
                               dd.eligible ? &InterBold16px : &InterRegular14px,
                               dd.eligible ? G_BLACK : G_DARK_GRAY, depStr);

            char bmStr[8], bmBuf[24];
            formatFrenchHour(dd.bmHour, bmStr, sizeof(bmStr));
            snprintf(bmBuf, sizeof(bmBuf), "%s · %.1fm", bmStr, dd.bmHeightM);
            drawCenteredTextFR(c, TX + 354, mid, &InterRegular14px, G_BLACK, bmBuf);

            char cBuf[8];
            snprintf(cBuf, sizeof(cBuf), "%u", dd.coeff);
            drawCenteredTextFR(c, TX + 442, mid, &InterBold16px, G_BLACK, cBuf);

            int16_t txStart = TX + 486;
            if (weatherFresh) {
                ui::drawWeatherIcon(c, TX + 496, ry + ROW_H / 2, 20, dd.weatherWmo);
                txStart = TX + 516;
            }

            const char* baseStatus = "Conditions favorables";
            if (dd.isBestDay)                             baseStatus = "Meilleur créneau";
            else if (dd.drawbackCode == DRAWBACK_HEAVY_RAIN) baseStatus = "Pluie forte / orage";
            else if (dd.drawbackCode == DRAWBACK_LIGHT_RAIN) baseStatus = "Un peu de bruine";
            else if (dd.drawbackCode == DRAWBACK_LUNCH)      baseStatus = "À l'heure du déjeuner";

            drawTextFR(c, txStart, mid - 8,
                       dd.eligible ? &InterBold14px : &InterRegular14px,
                       dd.eligible ? G_BLACK : G_DARK_GRAY, baseStatus);

            if (weatherFresh) {
                char condSub[48];
                if (dd.avgWindKmh > 0) {
                    snprintf(condSub, sizeof(condSub), "%s · vent %u km/h",
                             wmoToFrenchLabel(dd.weatherWmo), dd.avgWindKmh);
                } else {
                    snprintf(condSub, sizeof(condSub), "%s", wmoToFrenchLabel(dd.weatherWmo));
                }
                drawTextFR(c, txStart, mid + 13, &InterRegular13px, G_DARK_GRAY, condSub);
            } else {
                drawTextFR(c, txStart, mid + 13, &InterRegular13px, G_DARK_GRAY,
                           "Météo hors-ligne (marée seule)");
            }
        } else {
            ui::drawNoEntryIcon(c, TX + 180, mid - 5, 7, G_BLACK);
            drawCenteredTextFR(c, TX + 248, mid, &InterRegular14px, G_DARK_GRAY, "—");
            drawCenteredTextFR(c, TX + 354, mid, &InterRegular14px, G_DARK_GRAY, "—");
            drawCenteredTextFR(c, TX + 442, mid, &InterRegular14px, G_DARK_GRAY, "—");
            drawTextFR(c, TX + 486, mid, &InterRegular14px, G_DARK_GRAY,
                       "Aucune basse mer de jour");
        }
    }
}

void renderViewBoat5d(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);
    drawHeaderBar(c, st);

    const bool weatherFresh = isWeatherFresh(st);

    drawTextFR(c, 16, 64, &InterBold16px, G_BLACK, "SORTIE EN BATEAU");
    const char* boatCrit =
        "Critères : sortie de jour, port ouvert > 2h (eau > 3.1m, marge 30 min), vent < 30 km/h, houle < 1.2m";
    const Gray2Font* bcf = (measureTextFR(&InterRegular13px, boatCrit) <= 594)
                               ? &InterRegular13px : &InterRegular11px;
    drawRightTextFR(c, 784, 64, bcf, G_DARK_GRAY, boatCrit);

    constexpr int16_t TX    = 16;
    constexpr int16_t TY    = 76;
    constexpr int16_t TW    = 768;
    constexpr int16_t HDR_H = 28;
    constexpr int16_t ROW_H = 74;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 10,  TY + 19, &InterBold14px, G_WHITE, "Jour");
    drawTextFR(c, TX + 104, TY + 19, &InterBold14px, G_WHITE, "Port ouvert");
    drawCenteredTextFR(c, TX + 226, TY + 19, &InterBold14px, G_WHITE, "Note");
    drawCenteredTextFR(c, TX + 324, TY + 19, &InterBold14px, G_WHITE, "Plage max");
    drawCenteredTextFR(c, TX + 424, TY + 19, &InterBold14px, G_WHITE, "Vent");
    drawCenteredTextFR(c, TX + 496, TY + 19, &InterBold14px, G_WHITE, "Houle");
    drawTextFR(c, TX + 538, TY + 19, &InterBold14px, G_WHITE, "Météo & Avis");

    for (int dIdx = 0; dIdx < DETAIL_PLAN_DAYS; ++dIdx) {
        const BoatDayDetail& bd = st.tides.boatDays[dIdx];
        const int16_t ry  = TY + HDR_H + dIdx * ROW_H;
        const int16_t mid = ry + ROW_H / 2 + 5;

        if (bd.isBestDay) {
            c.fillRect(TX, ry + 1, TW, ROW_H - 2, G_LIGHT_GRAY);
            c.fillRect(TX, ry + 1, 5, ROW_H - 2, G_BLACK);
        }
        c.drawFastHLine(TX, ry + ROW_H, TW, G_DARK_GRAY);

        drawDetailDayLabel(c, TX + 10, mid, static_cast<uint8_t>(dIdx),
                           bd.weekday, bd.day, bd.month, bd.isBestDay, false);

        // Daily Port du Pouliguen open intervals
        if (bd.portWinCount == 0) {
            drawTextFR(c, TX + 104, mid, &InterRegular13px, G_DARK_GRAY, "Fermé");
        } else if (bd.portWinCount == 1) {
            char w0[20];
            formatPortWin(bd.portWins[0], w0, sizeof(w0), true);
            drawTextFR(c, TX + 104, mid, &InterRegular13px, G_BLACK, w0);
        } else {
            char w0[20], w1[20];
            formatPortWin(bd.portWins[0], w0, sizeof(w0), true);
            formatPortWin(bd.portWins[1], w1, sizeof(w1), true);
            drawTextFR(c, TX + 104, mid - 9,  &InterRegular13px, G_BLACK, w0);
            drawTextFR(c, TX + 104, mid + 13, &InterRegular13px, G_BLACK, w1);
        }

        if (bd.stars > 0) {
            ui::drawStarRating(c, TX + 206, mid - 5, 5, bd.stars, 3, G_BLACK);
        } else {
            ui::drawNoEntryIcon(c, TX + 226, mid - 5, 7, G_BLACK);
        }

        if (bd.endHour > bd.startHour + 0.1f) {
            char sStr[8], eStr[8], slotTxt[22], durTxt[16];
            formatFrenchHour(bd.startHour, sStr, sizeof(sStr));
            formatFrenchHour(bd.endHour, eStr, sizeof(eStr));
            snprintf(slotTxt, sizeof(slotTxt), "%s - %s", sStr, eStr);
            const int durMin = static_cast<int>(roundf((bd.endHour - bd.startHour) * 60.0f));
            snprintf(durTxt, sizeof(durTxt), "Durée %dh%02d", durMin / 60, durMin % 60);
            drawCenteredTextFR(c, TX + 324, mid - 8,
                               bd.eligible ? &InterBold14px : &InterRegular14px,
                               bd.eligible ? G_BLACK : G_DARK_GRAY, slotTxt);
            drawCenteredTextFR(c, TX + 324, mid + 13, &InterRegular13px, G_DARK_GRAY, durTxt);
        } else {
            drawCenteredTextFR(c, TX + 324, mid, &InterRegular14px, G_DARK_GRAY, "—");
        }

        char windTxt[20], waveTxt[12];
        formatWindCompact(bd.avgWindKmh, bd.windDirOct, weatherFresh, windTxt, sizeof(windTxt));
        if (weatherFresh && bd.avgWaveM >= 0.0f) snprintf(waveTxt, sizeof(waveTxt), "%.1f m", bd.avgWaveM);
        else snprintf(waveTxt, sizeof(waveTxt), "--");

        drawCenteredTextFR(c, TX + 424, mid, &InterRegular14px, G_BLACK, windTxt);
        drawCenteredTextFR(c, TX + 496, mid, &InterRegular14px, G_BLACK, waveTxt);

        int16_t txStart = TX + 538;
        if (weatherFresh) {
            ui::drawWeatherIcon(c, TX + 548, ry + ROW_H / 2, 20, bd.maxWmo);
            txStart = TX + 568;
        }
        const char* avis = "Sortie possible";
        if (bd.isBestDay)                                avis = "Meilleure sortie";
        else if (bd.drawbackCode == DRAWBACK_HIGH_WAVE)  avis = "Houle > 1.2m";
        else if (bd.drawbackCode == DRAWBACK_HIGH_WIND)  avis = "Vent > 30 km/h";
        else if (bd.drawbackCode == DRAWBACK_HEAVY_RAIN) avis = "Pluie forte";
        else if (bd.drawbackCode == DRAWBACK_LIGHT_RAIN) avis = "Un peu de bruine";
        else if (bd.drawbackCode == DRAWBACK_PORT_TOO_SHORT) avis = "Port < 2h de jour";
        else if (weatherFresh && bd.avgWindKmh <= BOAT_CALM_WIND_KMH) avis = "Mer calme";

        drawTextFR(c, txStart, mid - 8, bd.eligible ? &InterBold14px : &InterRegular14px,
                   bd.eligible ? G_BLACK : G_DARK_GRAY, avis);
        drawTextFR(c, txStart, mid + 13, &InterRegular13px, G_DARK_GRAY,
                   weatherFresh ? wmoToFrenchLabel(bd.maxWmo) : "Météo hors-ligne");
    }
}

void renderViewHobie5d(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);
    drawHeaderBar(c, st);

    const bool weatherFresh = isWeatherFresh(st);
    drawTextFR(c, 16, 64, &InterBold16px, G_BLACK, "SORTIE EN HOBIE CAT");
    const char* hobieCrit =
        "Critères : sortie de jour, départ plage (eau > 3.1m), vent 10-28 km/h, houle < 1.4m";
    const Gray2Font* hcf = (measureTextFR(&InterRegular13px, hobieCrit) <= 570)
                               ? &InterRegular13px : &InterRegular11px;
    drawRightTextFR(c, 784, 64, hcf, G_DARK_GRAY, hobieCrit);

    constexpr int16_t TX    = 16;
    constexpr int16_t TY    = 76;
    constexpr int16_t TW    = 768;
    constexpr int16_t HDR_H = 28;
    constexpr int16_t ROW_H = 74;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 10,  TY + 19, &InterBold14px, G_WHITE, "Jour");
    drawCenteredTextFR(c, TX + 158, TY + 19, &InterBold14px, G_WHITE, "Note");
    drawCenteredTextFR(c, TX + 276, TY + 19, &InterBold14px, G_WHITE, "Plage eau > 3.1m");
    drawCenteredTextFR(c, TX + 402, TY + 19, &InterBold14px, G_WHITE, "Vent");
    drawCenteredTextFR(c, TX + 482, TY + 19, &InterBold14px, G_WHITE, "Houle");
    drawTextFR(c, TX + 528, TY + 19, &InterBold14px, G_WHITE, "Météo & Avis");

    for (int dIdx = 0; dIdx < DETAIL_PLAN_DAYS; ++dIdx) {
        const HobieDayDetail& hd = st.tides.hobieDays[dIdx];
        const int16_t ry  = TY + HDR_H + dIdx * ROW_H;
        const int16_t mid = ry + ROW_H / 2 + 5;

        if (hd.isBestDay) {
            c.fillRect(TX, ry + 1, TW, ROW_H - 2, G_LIGHT_GRAY);
            c.fillRect(TX, ry + 1, 5, ROW_H - 2, G_BLACK);
        }
        c.drawFastHLine(TX, ry + ROW_H, TW, G_DARK_GRAY);

        drawDetailDayLabel(c, TX + 10, mid, static_cast<uint8_t>(dIdx),
                           hd.weekday, hd.day, hd.month, hd.isBestDay, false);

        if (hd.stars > 0) {
            ui::drawStarRating(c, TX + 138, mid - 5, 5, hd.stars, 3, G_BLACK);
        } else {
            ui::drawNoEntryIcon(c, TX + 158, mid - 5, 7, G_BLACK);
        }

        char windTxt[20], waveTxt[12];
        formatWindCompact(hd.avgWindKmh, hd.windDirOct, weatherFresh, windTxt, sizeof(windTxt));
        if (weatherFresh && hd.avgWaveM >= 0.0f) snprintf(waveTxt, sizeof(waveTxt), "%.1f m", hd.avgWaveM);
        else snprintf(waveTxt, sizeof(waveTxt), "--");

        if (hd.endHour > hd.startHour + 0.1f) {
            char sStr[8], eStr[8], slotTxt[22], durTxt[16];
            formatFrenchHour(hd.startHour, sStr, sizeof(sStr));
            formatFrenchHour(hd.endHour, eStr, sizeof(eStr));
            snprintf(slotTxt, sizeof(slotTxt), "%s - %s", sStr, eStr);
            const int durMin = static_cast<int>(roundf((hd.endHour - hd.startHour) * 60.0f));
            snprintf(durTxt, sizeof(durTxt), "Durée %dh%02d", durMin / 60, durMin % 60);

            drawCenteredTextFR(c, TX + 276, mid - 8,
                               hd.eligible ? &InterBold14px : &InterRegular14px,
                               hd.eligible ? G_BLACK : G_DARK_GRAY, slotTxt);
            drawCenteredTextFR(c, TX + 276, mid + 13, &InterRegular13px, G_DARK_GRAY, durTxt);

            drawCenteredTextFR(c, TX + 402, mid, &InterRegular14px, G_BLACK, windTxt);
            drawCenteredTextFR(c, TX + 482, mid, &InterRegular14px, G_BLACK, waveTxt);

            int16_t txStart = TX + 528;
            if (weatherFresh) {
                ui::drawWeatherIcon(c, TX + 538, ry + ROW_H / 2, 20, hd.maxWmo);
                txStart = TX + 558;
            }
            const char* avis = "Créneau possible";
            if (hd.isBestDay) {
                avis = hd.lunchOverlap ? "Meilleure (déjeuner)" : "Meilleure sortie";
            } else if (hd.drawbackCode == DRAWBACK_HIGH_WAVE) {
                avis = "Houle > 1.4m";
            } else if (hd.drawbackCode == DRAWBACK_HIGH_WIND) {
                avis = "Vent > 28 km/h";
            } else if (hd.drawbackCode == DRAWBACK_LOW_WIND) {
                avis = "Vent < 10 km/h";
            } else if (hd.drawbackCode == DRAWBACK_HEAVY_RAIN) {
                avis = "Pluie forte";
            } else if (hd.drawbackCode == DRAWBACK_LUNCH) {
                avis = "À l'heure du déjeuner";
            } else if (hd.drawbackCode == DRAWBACK_LIGHT_RAIN) {
                avis = "Un peu de bruine";
            } else if (weatherFresh && hd.avgWindKmh >= HOBIE_MIN_IDEAL_WIND_KMH &&
                       hd.avgWindKmh <= HOBIE_MAX_IDEAL_WIND_KMH) {
                avis = "Bonne brise idéale";
            }

            drawTextFR(c, txStart, mid - 8, hd.eligible ? &InterBold14px : &InterRegular14px,
                       hd.eligible ? G_BLACK : G_DARK_GRAY, avis);
            drawTextFR(c, txStart, mid + 13, &InterRegular13px, G_DARK_GRAY,
                       weatherFresh ? wmoToFrenchLabel(hd.maxWmo) : "Météo hors-ligne");
        } else {
            drawCenteredTextFR(c, TX + 276, mid, &InterRegular14px, G_DARK_GRAY, "—");
            drawCenteredTextFR(c, TX + 402, mid, &InterRegular14px, G_DARK_GRAY, windTxt);
            drawCenteredTextFR(c, TX + 482, mid, &InterRegular14px, G_DARK_GRAY, waveTxt);
            drawTextFR(c, TX + 528, mid, &InterRegular13px, G_DARK_GRAY, "Eau > 3.1m < 2h de jour");
        }
    }
}

void renderViewSettings(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);
    drawHeaderBar(c, st);

    drawTextFR(c, 16, 65, &InterBold16px, G_BLACK, "RÉGLAGES");
    char dateBuf[24], verHdr[72];
    formatBuildDateFR(dateBuf, sizeof(dateBuf));
    snprintf(verHdr, sizeof(verHdr), "%s · v%s (%s)", BRAND_NAME, FW_VERSION, dateBuf);
    const Gray2Font* vf = (measureTextFR(&InterRegular14px, verHdr) <= 580)
                              ? &InterRegular14px : &InterRegular13px;
    drawRightTextFR(c, 784, 65, vf, G_DARK_GRAY, verHdr);

    // Left Card: Device & Sync Status + Read-only water heights
    constexpr int16_t LX = 16, LY = 78, LW = 320, LH = 392;
    drawThickRoundRect(c, LX, LY, LW, LH, 9, G_BLACK, 2);
    c.fillRoundRect(LX + 2, LY + 2, LW - 4, 26, 7, G_LIGHT_GRAY);
    drawTextFR(c, LX + 12, LY + 20, &InterBold14px, G_BLACK, "ÉTAT DU SYSTÈME");

    auto drawInfoRow = [&](int16_t rowY, const char* label, const char* val) {
        drawTextFR(c, LX + 14, rowY, &InterBold14px, G_DARK_GRAY, label);
        drawTextFR(c, LX + 14, rowY + 19, &InterRegular14px, G_BLACK, val);
        c.drawFastHLine(LX + 14, rowY + 29, LW - 28, G_LIGHT_GRAY);
    };

    char wifiTxt[44];
    if (st.savedWifiSsid[0] != '\0') {
        snprintf(wifiTxt, sizeof(wifiTxt), "%.28s%s", st.savedWifiSsid,
                 strlen(st.savedWifiSsid) > 28 ? "..." : "");
    } else {
        snprintf(wifiTxt, sizeof(wifiTxt), "Aucun réseau (hors-ligne)");
    }
    drawInfoRow(LY + 46, "Réseau Wi-Fi enregistré", wifiTxt);

    char syncTxt[36];
    if (!st.weather.valid || st.weather.fetchedAtUtc <= 0 || st.nowUtc < st.weather.fetchedAtUtc) {
        snprintf(syncTxt, sizeof(syncTxt), "Jamais synchronisé");
    } else {
        const long ageMin = static_cast<long>((st.nowUtc - st.weather.fetchedAtUtc) / 60);
        if (ageMin < 2) snprintf(syncTxt, sizeof(syncTxt), "À l'instant");
        else if (ageMin < 60) snprintf(syncTxt, sizeof(syncTxt), "Il y a %ld min", ageMin);
        else snprintf(syncTxt, sizeof(syncTxt), "Il y a %ldh%02ld", ageMin / 60, ageMin % 60);
    }
    drawInfoRow(LY + 97, "Dernière synchro météo / ARS", syncTxt);

    char batTxt[32];
    snprintf(batTxt, sizeof(batTxt), "%u%% · %.2f V", st.sensors.batteryPct, st.sensors.batteryV);
    drawTextFR(c, LX + 14, LY + 148, &InterBold14px, G_DARK_GRAY, "Batterie LiPo");
    drawTextFR(c, LX + 14, LY + 167, &InterRegular14px, G_BLACK, batTxt);
    ui::drawBatteryIcon(c, LX + LW - 46, LY + 150, st.sensors.batteryPct,
                        st.sensors.batteryLow, G_BLACK, G_WHITE);
    c.drawFastHLine(LX + 14, LY + 177, LW - 28, G_LIGHT_GRAY);

    const time_t baseOta = (st.lastOtaCheckUtc > 0) ? st.lastOtaCheckUtc : st.nowUtc;
    const time_t nextOta = baseOta + static_cast<time_t>(OTA_CHECK_INTERVAL_SEC);
    struct tm tmNext = {};
    localtime_r(&nextOta, &tmNext);
    char otaTxt[40];
    snprintf(otaTxt, sizeof(otaTxt), "%s %d %s (auto. 7j)",
             kWeekdaysShort[tmNext.tm_wday % 7], tmNext.tm_mday,
             kMonthsShort[tmNext.tm_mon % 12]);
    drawInfoRow(LY + 199, "Prochaine vérif. mise à jour", otaTxt);

    char houseTxt[28];
    if (st.sensors.shtValid) {
        snprintf(houseTxt, sizeof(houseTxt), "%.1f°C · %.0f%% hum.",
                 st.sensors.tempC, st.sensors.humidityPct);
    } else {
        snprintf(houseTxt, sizeof(houseTxt), "Capteur indisponible");
    }
    drawInfoRow(LY + 250, "Climat intérieur (Maison)", houseTxt);

    // Read-only water height thresholds
    char portMinTxt[44], hobieMinTxt[44];
    snprintf(portMinTxt, sizeof(portMinTxt), "Port du Pouliguen : > %.2f m", PORT_POULIGUEN_MIN_HEIGHT_M);
    snprintf(hobieMinTxt, sizeof(hobieMinTxt), "Hobie Cat (plage) : > %.2f m", HOBIE_MIN_HEIGHT_M);
    drawTextFR(c, LX + 14, LY + 302, &InterBold14px, G_DARK_GRAY, "Hauteurs d'eau requises");
    drawTextFR(c, LX + 14, LY + 324, &InterRegular14px, G_BLACK, portMinTxt);
    drawTextFR(c, LX + 14, LY + 345, &InterRegular14px, G_BLACK, hobieMinTxt);

    if (st.settingsNotice[0] != '\0') {
        c.fillRoundRect(LX + 12, LY + LH - 38, LW - 24, 30, 6, G_BLACK);
        drawCenteredTextFR(c, LX + LW / 2, LY + LH - 18, &InterBold12px, G_WHITE,
                           st.settingsNotice);
    }

    // Right Card: Interactive Actions (6 rows)
    constexpr int16_t RX = 346, RY = 78, RW = 438, RH = 392;
    drawThickRoundRect(c, RX, RY, RW, RH, 9, G_BLACK, 2);
    c.fillRoundRect(RX + 2, RY + 2, RW - 4, 26, 7, G_LIGHT_GRAY);
    drawTextFR(c, RX + 12, RY + 20, &InterBold14px, G_BLACK, "ACTIONS");

    const char* modeBadge = st.settingsEntered ? "Blancs : choisir · Vert : valider"
                                               : "Bouton Vert : entrer";
    const int16_t bw = measureTextFR(&InterBold12px, modeBadge) + 16;
    c.fillRoundRect(RX + RW - bw - 8, RY + 5, bw, 19, 4, G_BLACK);
    drawCenteredTextFR(c, RX + RW - 8 - bw / 2, RY + 19, &InterBold12px, G_WHITE, modeBadge);

    static const char* const kOptTitle[6] = {
        "Synchroniser maintenant",
        "Carillon coques",
        "Tester le carillon coques",
        "Configurer le Wi-Fi",
        "Oublier le Wi-Fi",
        "Retour à l'accueil"
    };
    const bool hasWifi = (st.savedWifiSsid[0] != '\0');
    const char* kOptSub[6] = {
        "Mettre à jour météo, houle, ARS et logiciel",
        "Alerte sonore au meilleur départ (de jour)",
        "Jouer la mélodie de départ maintenant",
        "Ouvrir le portail \"LaBaule-Maree\" sur tél.",
        hasWifi ? "Effacer le réseau (mode 100% hors-ligne)"
                : "Aucun réseau enregistré actuellement",
        "Revenir au tableau des marées du jour"
    };

    for (uint8_t i = 0; i < 6; ++i) {
        const int16_t oy = RY + 33 + i * 59;
        constexpr int16_t OH = 54;
        const bool selected = st.settingsEntered && (st.settingsCursor == i);
        const uint8_t titleCol = selected ? G_WHITE : G_BLACK;
        const uint8_t subCol   = selected ? G_LIGHT_GRAY : G_DARK_GRAY;

        if (selected) {
            c.fillRoundRect(RX + 12, oy, RW - 24, OH, 6, G_BLACK);
            c.fillTriangle(RX + 22, oy + 19, RX + 22, oy + 35, RX + 33, oy + 27, G_WHITE);
        } else {
            c.fillRoundRect(RX + 12, oy, RW - 24, OH, 6, G_WHITE);
            c.drawRoundRect(RX + 12, oy, RW - 24, OH, 6, G_DARK_GRAY);
        }

        const int16_t tx = selected ? (RX + 40) : (RX + 24);
        drawTextFR(c, tx, oy + 22, &InterBold14px, titleCol, kOptTitle[i]);
        const Gray2Font* sf = (measureTextFR(&InterRegular13px, kOptSub[i]) <= (RW - 54))
                                  ? &InterRegular13px : &InterRegular11px;
        drawTextFR(c, tx, oy + 43, sf, subCol, kOptSub[i]);

        if (i == 1) {
            const char* pillTxt = st.chimeEnabled ? "ACTIVÉ" : "DÉSACTIVÉ";
            const uint8_t pillBg = st.chimeEnabled
                                       ? (selected ? G_WHITE : G_BLACK)
                                       : (selected ? G_DARK_GRAY : G_LIGHT_GRAY);
            const uint8_t pillFg = st.chimeEnabled
                                       ? (selected ? G_BLACK : G_WHITE)
                                       : (selected ? G_WHITE : G_BLACK);
            c.fillRoundRect(RX + RW - 96, oy + 5, 76, 20, 4, pillBg);
            if (!st.chimeEnabled && !selected) {
                c.drawRoundRect(RX + RW - 96, oy + 5, 76, 20, 4, G_BLACK);
            }
            drawCenteredTextFR(c, RX + RW - 58, oy + 19, &InterBold12px, pillFg, pillTxt);
        }
    }
}

} // namespace

void renderDashboard(EpdGray4& epd, const DashboardState& state) {
    switch (state.activeView) {
        case VIEW_TIDES_5D:
            renderViewTides5d(epd, state);
            break;
        case VIEW_COQUES_5D:
            renderViewCoques5d(epd, state);
            break;
        case VIEW_BOAT_5D:
            renderViewBoat5d(epd, state);
            break;
        case VIEW_HOBIE_5D:
            renderViewHobie5d(epd, state);
            break;
        case VIEW_SETTINGS:
            renderViewSettings(epd, state);
            break;
        case VIEW_DASHBOARD:
        default:
            renderViewDashboardMain(epd, state);
            break;
    }
}
