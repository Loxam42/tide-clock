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

    // Center: Sunrise - Sunset evenly centered across the 800px header
    if (st.astro.sunValid) {
        char sr[8], ss[8], sunBuf[24];
        formatFrenchHour(st.astro.sunriseLocalH, sr, sizeof(sr));
        formatFrenchHour(st.astro.sunsetLocalH, ss, sizeof(ss));
        snprintf(sunBuf, sizeof(sunBuf), "%s - %s", sr, ss);
        const int16_t totalW = 18 + measureTextFR(&InterRegular14px, sunBuf);
        const int16_t sunX   = (EPD_WIDTH - totalW) / 2;
        c.drawFastHLine(sunX, 25, 14, G_BLACK);
        c.fillCircle(sunX + 7, 22, 4, G_WHITE);
        c.drawCircle(sunX + 7, 22, 4, G_BLACK);
        drawTextFR(c, sunX + 18, 28, &InterRegular14px, G_BLACK, sunBuf);
    }

    const int16_t brandLeft = 772 - measureTextFR(&InterRegular13px, BRAND_NAME);

    // Battery icon shown ONLY when it is time to recharge (< 3.55V)
    if (st.sensors.batteryLow) {
        const int16_t batBadgeLeft = brandLeft - 78;
        ui::drawBatteryIcon(c, batBadgeLeft + 16, 9, st.sensors.batteryPct, true, G_BLACK, G_LIGHT_GRAY);
        c.fillRoundRect(batBadgeLeft, 24, 68, 13, 3, G_BLACK);
        drawCenteredTextFR(c, batBadgeLeft + 34, 34, &InterRegular11px, G_WHITE, "CHARGER");
    }

    // Slashed Wi-Fi icon shown ONLY when disconnected during daytime (never at night)
    if (!st.lastWifiOk && !isNight) {
        const int16_t wifiX = st.sensors.batteryLow ? (brandLeft - 98) : 606;
        ui::drawWifiIcon(c, wifiX, 28, false, G_BLACK, G_DARK_GRAY);
    }

    drawRightTextFR(c, 772, 27, &InterRegular13px, G_BLACK, BRAND_NAME);
}

void drawTodayCurveAndHourlyBar(Gray4Canvas& c, const DashboardState& st, bool weatherFresh) {
    const TideSnapshot& ts = st.tides;
    if (!ts.valid) return;

    const bool hasHourlyBar = weatherFresh && st.weather.hourlyValid;

    // Left column bounds: x=14..446 (w=432)
    constexpr int16_t GX = 36;
    constexpr int16_t GY = 50;
    constexpr int16_t GW = 408;
    const int16_t plotBot = hasHourlyBar ? 250 : 298;
    const int16_t plotTop = GY + 26;
    const int16_t plotH   = plotBot - plotTop;

    const float minM  = floorf(ts.minHeightM * 2.0f) / 2.0f;
    const float maxM  = ceilf(ts.maxHeightM * 2.0f) / 2.0f;
    const float spanM = fmaxf(1.0f, maxM - minM);

    auto heightToY = [&](float hM) -> int16_t {
        const float norm = (hM - minM) / spanM;
        const int16_t py = plotBot - 16 - static_cast<int16_t>(norm * (plotH - 34));
        return constrain(py, static_cast<int16_t>(plotTop + 16), static_cast<int16_t>(plotBot - 14));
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
        drawRightTextFR(c, GX - 4, y + 4, &InterRegular11px, G_DARK_GRAY, mBuf);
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

    // Top status strip above plotTop (y=50..72): "Marée montante / descendante" + Uniform "Coeff." pill
    ui::drawTideArrow(c, GX + 7, GY + 10, 12, ts.isRising);
    char hdrStat[48];
    snprintf(hdrStat, sizeof(hdrStat), "%s · %.1fm",
             ts.isRising ? "Marée montante" : "Marée descendante", ts.currentHeightM);
    drawTextFR(c, GX + 20, GY + 15, &InterBold14px, G_BLACK, hdrStat);

    c.fillRoundRect(GX + GW - 98, GY + 1, 98, 21, 5, G_BLACK);
    char coeffBadge[18];
    snprintf(coeffBadge, sizeof(coeffBadge), "Coeff. %u", ts.currentCoeff);
    drawCenteredTextFR(c, GX + GW - 49, GY + 16, &InterBold14px, G_WHITE, coeffBadge);

    // Live 2px vertical progression line drawn BEFORE extrema labels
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
        const int16_t lw = measureTextFR(&InterBold12px, lbl);
        const int16_t cx = constrain(ex, static_cast<int16_t>(GX + lw / 2 + 5),
                                     static_cast<int16_t>(GX + GW - lw / 2 - 5));

        const int16_t ty = ev.isHigh
                               ? max<int16_t>(plotTop + 10, ey - 8)
                               : min<int16_t>(plotBot - 5, ey + 15);
        const int16_t pillX = max<int16_t>(GX + 1, cx - lw / 2 - 4);
        const int16_t pillW = min<int16_t>(lw + 8, (GX + GW - 1) - pillX);
        c.fillRoundRect(pillX, ty - 11, pillW, 14, 4, G_WHITE);
        drawCenteredTextFR(c, cx, ty, &InterBold12px, G_BLACK, lbl);
    }

    // Hour ticks along bottom of sinusoid (00h..24h every 3h)
    for (int hr = 0; hr <= 24; hr += 3) {
        const int16_t tx = hourToX(static_cast<float>(hr));
        c.drawFastVLine(tx, plotBot, 4, G_DARK_GRAY);
        char hLbl[6];
        snprintf(hLbl, sizeof(hLbl), "%02dh", hr % 24);
        if (hr == 0) {
            drawTextFR(c, tx, plotBot + 15, &InterRegular11px, G_DARK_GRAY, hLbl);
        } else if (hr == 24) {
            drawRightTextFR(c, tx, plotBot + 15, &InterRegular11px, G_DARK_GRAY, "00h");
        } else {
            drawCenteredTextFR(c, tx, plotBot + 15, &InterRegular11px, G_DARK_GRAY, hLbl);
        }
    }

    // Hourly weather bar BELOW the sinusoid (icon + temperature with just °, no C)
    if (hasHourlyBar) {
        const int16_t wy = plotBot + 20; // y=270..316
        c.fillRoundRect(GX, wy, GW, 46, 6, G_LIGHT_GRAY);
        for (int hr = 3; hr <= 21; hr += 3) {
            const int16_t cx = hourToX(static_cast<float>(hr));
            ui::drawWeatherIcon(c, cx, wy + 15, 20, st.weather.hourlyWmo[hr]);
            char tStr[8];
            snprintf(tStr, sizeof(tStr), "%d°", static_cast<int>(st.weather.hourlyTempC[hr]));
            drawCenteredTextFR(c, cx, wy + 40, &InterBold14px, G_BLACK, tStr);
        }
    }
}

void drawWeatherAndSeaCard(Gray4Canvas& c, const DashboardState& st, bool weatherFresh) {
    constexpr int16_t X = 14;
    constexpr int16_t Y = 324;
    constexpr int16_t W = 432;
    constexpr int16_t H = 140;

    drawThickRoundRect(c, X, Y, W, H, 8, G_BLACK, 2);
    c.fillRoundRect(X + 2, Y + 2, W - 4, 24, 6, G_LIGHT_GRAY);

    if (weatherFresh) {
        drawTextFR(c, X + 12, Y + 19, &InterBold14px, G_BLACK, "MÉTÉO & MER");

        // Age indicator only if older than 2 hours
        const long ageH = static_cast<long>((st.nowUtc - st.weather.fetchedAtUtc) / 3600);
        if (ageH >= 2) {
            char ageBuf[24];
            snprintf(ageBuf, sizeof(ageBuf), "il y a %ldh", ageH);
            drawRightTextFR(c, X + W - 12, Y + 18, &InterRegular11px, G_DARK_GRAY, ageBuf);
        }

        // Left half: Current Air (°C), WMO label, Wind icon + speed + dir, Mer + Houle pill
        ui::drawWeatherIcon(c, X + 34, Y + 56, 34, st.weather.wmoCode);
        char airBuf[16];
        snprintf(airBuf, sizeof(airBuf), "%.0f°C", st.weather.tempC);
        drawTextFR(c, X + 62, Y + 66, &InterBold24px, G_BLACK, airBuf);

        drawTextFR(c, X + 14, Y + 86, &InterRegular14px, G_BLACK,
                   wmoToFrenchLabel(st.weather.wmoCode));

        ui::drawWindIcon(c, X + 14, Y + 94, 14, G_BLACK);
        char windBuf[40];
        snprintf(windBuf, sizeof(windBuf), "%.0f km/h (rafales %.0f km/h)",
                 st.weather.windKmh, st.weather.windGustKmh);
        if (measureTextFR(&InterRegular13px, windBuf) <= 184) {
            drawTextFR(c, X + 33, Y + 104, &InterRegular13px, G_DARK_GRAY, windBuf);
        } else {
            drawTextFR(c, X + 33, Y + 104, &InterRegular11px, G_DARK_GRAY, windBuf);
        }

        c.fillRoundRect(X + 12, Y + 111, 202, 24, 5, G_BLACK);
        char marineBuf[36];
        if (st.weather.marineValid) {
            snprintf(marineBuf, sizeof(marineBuf), "Mer %.0f°C · Houle %.1fm",
                     st.weather.seaTempC, st.weather.waveHeightM);
        } else {
            snprintf(marineBuf, sizeof(marineBuf), "Mer --°C · Houle --m");
        }
        drawCenteredTextFR(c, X + 113, Y + 128, &InterBold14px, G_WHITE, marineBuf);

        // Right half: 3-day forecast (dates, NEVER "Dem.")
        const int16_t FX   = X + 220;
        const int16_t colW = 70;
        for (int d = 1; d <= 3; ++d) {
            const int16_t cx = FX + (d - 1) * colW + colW / 2;
            c.drawFastVLine(FX + (d - 1) * colW, Y + 32, H - 40, G_LIGHT_GRAY);

            char dayLbl[16];
            if (st.tides.valid && d < TIDE_DAYS_WINDOW) {
                snprintf(dayLbl, sizeof(dayLbl), "%s %d",
                         kWeekdaysShort[st.tides.days[d].weekday % 7],
                         st.tides.days[d].day);
            } else {
                snprintf(dayLbl, sizeof(dayLbl), "J+%d", d);
            }
            drawCenteredTextFR(c, cx, Y + 46, &InterBold14px, G_BLACK, dayLbl);

            ui::drawWeatherIcon(c, cx, Y + 72, 24, st.weather.days[d].wmoCode);

            char maxStr[12], minStr[12];
            snprintf(maxStr, sizeof(maxStr), "%.0f°C", st.weather.days[d].tempMaxC);
            snprintf(minStr, sizeof(minStr), "%.0f°C", st.weather.days[d].tempMinC);
            drawCenteredTextFR(c, cx, Y + 106, &InterBold16px, G_BLACK, maxStr);
            drawCenteredTextFR(c, cx, Y + 126, &InterRegular14px, G_DARK_GRAY, minStr);
        }
    } else {
        // Graceful offline alternative: 4-day Coefficient numbers WITHOUT "Dem."
        drawTextFR(c, X + 12, Y + 19, &InterBold14px, G_BLACK, "COEFFICIENTS À VENIR");

        const int16_t colW = (W - 24) / 4;
        for (int i = 0; i < 4; ++i) {
            const CompactTideDayMeta& d = st.tides.days[i];
            const int16_t colX = X + 12 + i * colW;
            const int16_t cx   = colX + colW / 2;
            const uint8_t cMax = max(d.amCoeff, d.pmCoeff);

            if (i > 0) {
                c.drawFastVLine(colX, Y + 32, H - 40, G_LIGHT_GRAY);
            }

            char dLbl[16];
            if (i == 0) snprintf(dLbl, sizeof(dLbl), "Auj.");
            else snprintf(dLbl, sizeof(dLbl), "%s %d", kWeekdaysShort[d.weekday % 7], d.day);
            drawCenteredTextFR(c, cx, Y + 46, &InterBold14px, G_DARK_GRAY, dLbl);

            c.fillRoundRect(cx - 34, Y + 54, 68, 42, 6, G_LIGHT_GRAY);
            c.drawRoundRect(cx - 34, Y + 54, 68, 42, 6, G_BLACK);
            char cStr[8];
            snprintf(cStr, sizeof(cStr), "%u", cMax);
            drawCenteredTextFR(c, cx, Y + 84, &InterBold24px, G_BLACK, cStr);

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
                drawCenteredTextFR(c, cx, Y + 114, &InterRegular11px, G_DARK_GRAY, "Basse mer");
                drawCenteredTextFR(c, cx, Y + 130, &InterBold14px, G_BLACK, bmStr);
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
    if (!bt.dryWeather) return "Quelques gouttes : ciré conseillé";
    return "Belle fenêtre calme sur la baie";
}

void drawSortieBateauCard(Gray4Canvas& c, int16_t x, int16_t y, int16_t w, int16_t h,
                          const PortAccessInfo& port, bool weatherFresh) {
    if (!port.valid) return;

    drawThickRoundRect(c, x, y, w, h, 9, G_BLACK, 2);
    c.fillRoundRect(x + 2, y + 2, w - 4, 26, 7, G_LIGHT_GRAY);
    drawTextFR(c, x + 12, y + 20, &InterBold14px, G_BLACK, "SORTIE EN BATEAU");

    const char* badgeTxt = port.openNow ? "OUVERT" : "FERMÉ";
    if (port.openNow) {
        c.fillRoundRect(x + w - 72, y + 5, 62, 19, 4, G_BLACK);
        drawCenteredTextFR(c, x + w - 41, y + 19, &InterBold12px, G_WHITE, badgeTxt);
    } else {
        c.fillRoundRect(x + w - 72, y + 5, 62, 19, 4, G_WHITE);
        c.drawRoundRect(x + w - 72, y + 5, 62, 19, 4, G_BLACK);
        drawCenteredTextFR(c, x + w - 41, y + 19, &InterBold12px, G_BLACK, badgeTxt);
    }

    const int16_t cardY = y + 34;
    const int16_t cardH = h - 42;
    c.fillRoundRect(x + 10, cardY, w - 20, cardH, 6, G_WHITE);
    c.drawRoundRect(x + 10, cardY, w - 20, cardH, 6, G_DARK_GRAY);

    // Unified styling with PÊCHE AUX COQUES (3-star rating + regular 16px row + 2 lines)
    const BoatTourSlot& bt = port.bestTour3h;
    if (!bt.valid) {
        drawCenteredTextFR(c, x + w / 2, cardY + 34, &InterBold14px, G_DARK_GRAY,
                           bt.unsafeWeek ? "Conditions trop agitées"
                                         : "Pas de fenêtre >= 2h de jour");
        drawCenteredTextFR(c, x + w / 2, cardY + 58, &InterRegular13px, G_DARK_GRAY,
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

    ui::drawStarRating(c, x + 18, cardY + 20, 6, bt.stars > 0 ? bt.stars : 2, 3, G_BLACK);
    drawTextFR(c, x + 62, cardY + 26, &InterRegular16px, G_BLACK, dayStr);
    drawRightTextFR(c, x + w - 18, cardY + 26, &InterRegular16px, G_BLACK, winTxt);

    char wxDesc[64], line2[84];
    formatContextWeatherDesc(bt.maxWmo, weatherFresh, bt.avgWindKmh, bt.windDirOct, false,
                             bt.avgWaveM, wxDesc, sizeof(wxDesc));
    if (wxDesc[0] != '\0') {
        snprintf(line2, sizeof(line2), "Durée %s · %s", durBuf, wxDesc);
    } else {
        snprintf(line2, sizeof(line2), "Durée %s · Plage max de jour (hors-ligne)", durBuf);
    }
    const Gray2Font* f2 = (measureTextFR(&InterRegular13px, line2) <= (w - 36))
                              ? &InterRegular13px : &InterRegular11px;
    drawTextFR(c, x + 18, cardY + 50, f2, G_DARK_GRAY, line2);

    const char* quip = pickBoatQuip(bt, weatherFresh);
    const Gray2Font* f3 = (measureTextFR(&InterRegular13px, quip) <= (w - 36))
                              ? &InterRegular13px : &InterRegular11px;
    drawTextFR(c, x + 18, cardY + min<int16_t>(72, cardH - 8), f3, G_BLACK, quip);
}

void drawCoquesAndSailingColumn(Gray4Canvas& c, const DashboardState& st, bool weatherFresh) {
    constexpr int16_t X     = 458;
    constexpr int16_t Y     = 50;
    constexpr int16_t W     = 328;
    constexpr int16_t Y_END = 464;
    constexpr int16_t GAP   = 8;
    constexpr int16_t BOAT_H  = 128;
    constexpr int16_t COQUES_H = (Y_END - Y) - BOAT_H - GAP; // 278 px (Hobie removed from Main!)

    // 1. Top Card: PÊCHE AUX COQUES (senior-friendly larger fonts, equal regular weight)
    drawThickRoundRect(c, X, Y, W, COQUES_H, 9, G_BLACK, 2);
    c.fillRoundRect(X + 2, Y + 2, W - 4, 26, 7, G_LIGHT_GRAY);
    drawTextFR(c, X + 12, Y + 20, &InterBold14px, G_BLACK, "PÊCHE AUX COQUES");

    const bool arsClosed  = (st.weather.arsLevel == 3);
    const bool arsWarn    = (st.weather.arsLevel == 2);
    const bool arsToleree = (st.weather.arsLevel == 1);
    const bool rainAlert  = weatherFresh && st.weather.rainAlert48h;
    const bool windAlert  = weatherFresh && (st.weather.windGustKmh >= COQUES_WIND_GUST_ALERT_KMH);
    const bool waveAlert  = weatherFresh && st.weather.marineValid &&
                            (st.weather.waveHeightM >= COQUES_WAVE_ALERT_M);
    const bool hasAlert   = arsClosed || arsWarn || arsToleree || rainAlert || windAlert || waveAlert;

    int16_t curY = Y + 34;
    if (hasAlert) {
        char line1[64] = {};
        char line2[72] = {};
        bool isLightCard = false;
        uint8_t boxCol   = G_DARK_GRAY;

        if (arsClosed) {
            boxCol = G_BLACK;
            snprintf(line1, sizeof(line1), "PÊCHE INTERDITE");
            snprintf(line2, sizeof(line2), "%s",
                     (st.weather.arsDetail[0] != '\0') ? st.weather.arsDetail
                                                       : "Arrêté préfectoral / sanitaire (ARS)");
        } else if (rainAlert) {
            snprintf(line1, sizeof(line1), "PÊCHE DÉCONSEILLÉE");
            snprintf(line2, sizeof(line2), "Attendre 48h après les fortes pluies");
        } else if (arsWarn) {
            snprintf(line1, sizeof(line1), "PÊCHE DÉCONSEILLÉE · %s",
                     (st.weather.arsAdvice[0] != '\0') ? st.weather.arsAdvice
                                                       : "Cuisson indispensable");
            snprintf(line2, sizeof(line2), "%s",
                     (st.weather.arsDetail[0] != '\0') ? st.weather.arsDetail
                                                       : "Qualité sanitaire médiocre (ARS)");
        } else if (arsToleree) {
            isLightCard = true;
            boxCol      = G_LIGHT_GRAY;
            snprintf(line1, sizeof(line1), "PÊCHE TOLÉRÉE · %s",
                     (st.weather.arsAdvice[0] != '\0') ? st.weather.arsAdvice
                                                       : "Cuisson recommandée");
            snprintf(line2, sizeof(line2), "%s",
                     (st.weather.arsDetail[0] != '\0') ? st.weather.arsDetail
                                                       : "Qualité sanitaire moyenne (ARS)");
        } else if (windAlert) {
            snprintf(line1, sizeof(line1), "PRUDENCE : VENT FORT");
            snprintf(line2, sizeof(line2), "Rafales à %.0f km/h sur l'estran",
                     st.weather.windGustKmh);
        } else if (waveAlert) {
            snprintf(line1, sizeof(line1), "PRUDENCE : FORTE HOULE");
            snprintf(line2, sizeof(line2), "Houle de %.1f m au bord de l'eau",
                     st.weather.waveHeightM);
        }

        constexpr int16_t boxH = 44;
        c.fillRoundRect(X + 10, curY, W - 20, boxH, 6, boxCol);
        if (isLightCard) {
            c.drawRoundRect(X + 10, curY, W - 20, boxH, 6, G_BLACK);
        }
        const uint8_t tCol = isLightCard ? G_BLACK : G_WHITE;
        const uint8_t dCol = isLightCard ? G_DARK_GRAY : G_LIGHT_GRAY;
        const Gray2Font* f1 = (measureTextFR(&InterBold14px, line1) <= (W - 28)) ? &InterBold14px : &InterBold12px;
        const Gray2Font* f2 = (measureTextFR(&InterRegular13px, line2) <= (W - 28)) ? &InterRegular13px : &InterRegular11px;
        drawCenteredTextFR(c, X + W / 2, curY + 18, f1, tCol, line1);
        drawCenteredTextFR(c, X + W / 2, curY + 36, f2, dCol, line2);
        curY += boxH + 7;
    }

    const CoquesPlan& plan = st.tides.coques;
    if (plan.count == 0) {
        drawCenteredTextFR(c, X + W / 2, curY + 60, &InterBold16px, G_BLACK,
                           "Aucun créneau optimal");
        drawCenteredTextFR(c, X + W / 2, curY + 86, &InterRegular14px, G_DARK_GRAY,
                           "Les coques font la grasse mat'");
    } else {
        const int16_t availH = (Y + COQUES_H - 8) - curY;
        const int16_t gap    = 7;
        int count = min<int>(plan.count, 2);
        if (plan.count >= 3 && availH >= 220) {
            count = 3;
        }
        const int16_t cardH = (count > 0) ? min<int16_t>(92, (availH - (count - 1) * gap) / count) : 84;

        uint32_t usedQuipMask = 0;
        for (int i = 0; i < count; ++i) {
            const CoquesSlot& sl = plan.slots[i];

            char dayTxt[20], depStr[8], rightTxt[24], bmStr[8], bmCoeffTxt[48];
            formatSlotDayLabel(sl.dayIdx, sl.weekday, sl.day, dayTxt, sizeof(dayTxt));
            formatFrenchHour(sl.depHour, depStr, sizeof(depStr));
            formatFrenchHour(sl.bmHour, bmStr, sizeof(bmStr));
            snprintf(rightTxt, sizeof(rightTxt), "Départ %s", depStr);
            snprintf(bmCoeffTxt, sizeof(bmCoeffTxt), "Basse mer %s (%.1fm) · Coeff. %u",
                     bmStr, sl.bmHeightM, sl.coeff);
            const char* quip = pickCoquesQuip(sl, usedQuipMask, weatherFresh);

            c.fillRoundRect(X + 10, curY, W - 20, cardH, 6, G_WHITE);
            c.drawRoundRect(X + 10, curY, W - 20, cardH, 6, G_DARK_GRAY);

            // Equalized regular weight (InterRegular16px) so the 3-star icons carry the hierarchy
            ui::drawStarRating(c, X + 18, curY + 20, 6, sl.stars, 3, G_BLACK);

            drawTextFR(c, X + 62, curY + 26, &InterRegular16px, G_BLACK, dayTxt);
            drawRightTextFR(c, X + W - 18, curY + 26, &InterRegular16px, G_BLACK, rightTxt);

            drawTextFR(c, X + 18, curY + 50, &InterRegular13px, G_DARK_GRAY, bmCoeffTxt);
            const Gray2Font* fQuip = (measureTextFR(&InterRegular13px, quip) <= (W - 36))
                                         ? &InterRegular13px : &InterRegular11px;
            drawTextFR(c, X + 18, curY + min<int16_t>(72, cardH - 8),
                       fQuip, G_BLACK, quip);

            curY += cardH + gap;
        }
    }

    // 2. Bottom Card: SORTIE EN BATEAU (maximum safe range, Hobie removed from Main)
    const int16_t boatY = Y + COQUES_H + GAP;
    drawSortieBateauCard(c, X, boatY, W, Y_END - boatY, st.tides.portPouliguen, weatherFresh);
}

void drawPageDots(Gray4Canvas& c, DisplayView activeView, bool withFooterBar,
                  const char* rightHint) {
    if (!withFooterBar) {
        // Subtle 6-dot page indicator centered at very bottom of Main Screen
        constexpr int16_t totalW = (VIEW_COUNT - 1) * 12;
        constexpr int16_t startX = (EPD_WIDTH - totalW) / 2;
        constexpr int16_t cy     = 473;
        for (uint8_t i = 0; i < VIEW_COUNT; ++i) {
            const int16_t dx = startX + i * 12;
            if (i == static_cast<uint8_t>(activeView)) {
                c.fillCircle(dx, cy, 3, G_BLACK);
            } else {
                c.fillCircle(dx, cy, 2, G_LIGHT_GRAY);
                c.drawCircle(dx, cy, 2, G_DARK_GRAY);
            }
        }
        return;
    }

    c.drawFastHLine(16, 452, EPD_WIDTH - 32, G_LIGHT_GRAY);
    constexpr int16_t cy = 466;
    for (uint8_t i = 0; i < VIEW_COUNT; ++i) {
        const int16_t dx = 24 + i * 12;
        if (i == static_cast<uint8_t>(activeView)) {
            c.fillCircle(dx, cy, 3, G_BLACK);
        } else {
            c.fillCircle(dx, cy, 2, G_WHITE);
            c.drawCircle(dx, cy, 2, G_DARK_GRAY);
        }
    }
    if (rightHint && rightHint[0] != '\0') {
        drawRightTextFR(c, 784, 470, &InterRegular11px, G_DARK_GRAY, rightHint);
    }
}

void renderViewDashboardMain(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    const bool weatherFresh = isWeatherFresh(st);
    drawHeaderBar(c, st);
    drawTodayCurveAndHourlyBar(c, st, weatherFresh);
    drawWeatherAndSeaCard(c, st, weatherFresh);
    drawCoquesAndSailingColumn(c, st, weatherFresh);
    drawPageDots(c, VIEW_DASHBOARD, false, nullptr);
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
    drawTextFR(c, x, y, highlight ? &InterBold14px : &InterRegular13px, G_BLACK, dTxt);
}

void renderViewTides5d(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);
    drawHeaderBar(c, st);

    const bool weatherFresh = isWeatherFresh(st);

    drawTextFR(c, 16, 68, &InterBold16px, G_BLACK, "PROCHAINES MARÉES");
    drawRightTextFR(c, 784, 68, &InterRegular13px,
                    G_DARK_GRAY, "Baie de La Baule · Le Pouliguen");

    constexpr int16_t TX    = 16;
    constexpr int16_t TY    = 78;
    constexpr int16_t TW    = 768;
    constexpr int16_t HDR_H = 26;
    constexpr int16_t ROW_H = 66;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 12,  TY + 18, &InterBold12px, G_WHITE, "Date & Vent");
    drawCenteredTextFR(c, TX + 236, TY + 18, &InterBold12px, G_WHITE, "Coefficient");
    drawCenteredTextFR(c, TX + 344, TY + 18, &InterBold12px, G_WHITE, "Marée 1");
    drawCenteredTextFR(c, TX + 462, TY + 18, &InterBold12px, G_WHITE, "Marée 2");
    drawCenteredTextFR(c, TX + 580, TY + 18, &InterBold12px, G_WHITE, "Marée 3");
    drawCenteredTextFR(c, TX + 698, TY + 18, &InterBold12px, G_WHITE, "Marée 4");

    for (int dIdx = 0; dIdx < 5; ++dIdx) {
        const CompactTideDayMeta& d = st.tides.days[dIdx];
        const DayWindSummary& ws    = st.tides.dayWind[dIdx];
        const int16_t ry = TY + HDR_H + dIdx * ROW_H;

        c.drawFastHLine(TX, ry + ROW_H, TW, G_DARK_GRAY);

        drawDetailDayLabel(c, TX + 14, ry + 26, static_cast<uint8_t>(dIdx),
                           d.weekday, d.day, d.month, false, true);

        // Wind speed + literal cardinal compass arrow (no Today highlight, no port info)
        ui::drawWindIcon(c, TX + 14, ry + 39, 12, G_DARK_GRAY);
        if (weatherFresh && ws.avgWindKmh > 0) {
            char windBase[24];
            snprintf(windBase, sizeof(windBase), "Vent : %u km/h", ws.avgWindKmh);
            drawTextFR(c, TX + 30, ry + 48, &InterRegular11px, G_DARK_GRAY, windBase);
            const char* dir = windOctantToFrench(ws.dirOctant);
            if (dir[0] != '\0') {
                const int16_t arrowCx = TX + 30 + measureTextFR(&InterRegular11px, windBase) + 10;
                ui::drawCompassArrow(c, arrowCx, ry + 44, ws.dirOctant, G_BLACK);
                drawTextFR(c, arrowCx + 8, ry + 48, &InterBold12px, G_BLACK, dir);
            }
        } else {
            drawTextFR(c, TX + 30, ry + 48, &InterRegular11px, G_DARK_GRAY, "Vent : -- (hors-ligne)");
        }

        char coeffBuf[16];
        snprintf(coeffBuf, sizeof(coeffBuf), "%u / %u", d.amCoeff, d.pmCoeff);
        drawCenteredTextFR(c, TX + 236, ry + 38, &InterBold16px, G_BLACK, coeffBuf);

        static const int16_t colCx[4] = { 344, 462, 580, 698 };
        for (int e = 0; e < 4; ++e) {
            if (e < d.numEvents) {
                char tb[8], line1[20], line2[12];
                formatFrenchHour(d.events[e].localHour, tb, sizeof(tb));
                snprintf(line1, sizeof(line1), "%s %s",
                         d.events[e].isHigh ? "Pleine" : "Basse", tb);
                snprintf(line2, sizeof(line2), "%.2f m", d.events[e].heightM);
                drawCenteredTextFR(c, TX + colCx[e], ry + 28, &InterBold12px, G_BLACK, line1);
                drawCenteredTextFR(c, TX + colCx[e], ry + 48, &InterRegular11px, G_DARK_GRAY, line2);
            } else {
                drawCenteredTextFR(c, TX + colCx[e], ry + 38, &InterRegular13px, G_DARK_GRAY, "-");
            }
        }
    }

    drawPageDots(c, VIEW_TIDES_5D, true, "Boutons blancs : changer de carte");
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

    drawTextFR(c, 16, 66, &InterBold16px, G_BLACK, "PÊCHE AUX COQUES");
    drawRightTextFR(c, 784, 66, &InterRegular11px, G_DARK_GRAY,
                    "Règles : de jour + Basse mer stricts · Repas 12h-14h & pluie en malus");

    int16_t TY = 78;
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
                         "E. coli : %u / 100g · laver à l'eau de mer, garder au frais (<= 10°C) et cuire",
                         st.weather.arsEcoli);
            } else {
                snprintf(alertLine2, sizeof(alertLine2),
                         "Conseils ARS : laver à l'eau de mer, garder au frais (<= 10°C) et consommer < 24h");
            }
        }
        c.fillRoundRect(16, 74, 768, 36, 5, bg);
        if (outline) c.drawRoundRect(16, 74, 768, 36, 5, G_BLACK);
        drawCenteredTextFR(c, EPD_WIDTH / 2, 88, &InterBold12px, fg, alertLine1);
        drawCenteredTextFR(c, EPD_WIDTH / 2, 103, &InterRegular11px, sub, alertLine2);
        TY = 115;
    }

    constexpr int16_t TX    = 16;
    constexpr int16_t TW    = 768;
    constexpr int16_t HDR_H = 26;
    const int16_t ROW_H = hasAlert ? 60 : 68;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 14,  TY + 18, &InterBold12px, G_WHITE, "Jour");
    drawCenteredTextFR(c, TX + 174, TY + 18, &InterBold12px, G_WHITE, "Note");
    drawCenteredTextFR(c, TX + 244, TY + 18, &InterBold12px, G_WHITE, "Départ");
    drawCenteredTextFR(c, TX + 350, TY + 18, &InterBold12px, G_WHITE, "Basse mer");
    drawCenteredTextFR(c, TX + 444, TY + 18, &InterBold12px, G_WHITE, "Coeff.");
    drawTextFR(c, TX + 494, TY + 18, &InterBold12px, G_WHITE, "Météo & Conditions");

    for (int dIdx = 0; dIdx < DETAIL_PLAN_DAYS; ++dIdx) {
        const CoquesDayDetail& dd = st.tides.coquesDays[dIdx];
        const int16_t ry  = TY + HDR_H + dIdx * ROW_H;
        const int16_t mid = ry + ROW_H / 2 + 5;

        if (dd.isBestDay) {
            c.fillRect(TX, ry + 1, TW, ROW_H - 2, G_LIGHT_GRAY);
            c.fillRect(TX, ry + 1, 5, ROW_H - 2, G_BLACK);
        }
        c.drawFastHLine(TX, ry + ROW_H, TW, G_DARK_GRAY);

        drawDetailDayLabel(c, TX + 14, mid, static_cast<uint8_t>(dIdx),
                           dd.weekday, dd.day, dd.month, dd.isBestDay, true);

        if (dd.bmHour > 0.0f) {
            if (dd.stars > 0) {
                ui::drawStarRating(c, TX + 154, mid - 5, 5, dd.stars, 3, G_BLACK);
            } else {
                ui::drawNoEntryIcon(c, TX + 174, mid - 5, 7, G_BLACK);
            }

            char depStr[8];
            formatFrenchHour(dd.depHour, depStr, sizeof(depStr));
            drawCenteredTextFR(c, TX + 244, mid,
                               dd.eligible ? &InterBold14px : &InterRegular13px,
                               dd.eligible ? G_BLACK : G_DARK_GRAY, depStr);

            char bmStr[8], bmBuf[24];
            formatFrenchHour(dd.bmHour, bmStr, sizeof(bmStr));
            snprintf(bmBuf, sizeof(bmBuf), "%s · %.1fm", bmStr, dd.bmHeightM);
            drawCenteredTextFR(c, TX + 350, mid, &InterRegular13px, G_BLACK, bmBuf);

            char cBuf[8];
            snprintf(cBuf, sizeof(cBuf), "%u", dd.coeff);
            drawCenteredTextFR(c, TX + 444, mid, &InterBold14px, G_BLACK, cBuf);

            int16_t txStart = TX + 494;
            if (weatherFresh) {
                ui::drawWeatherIcon(c, TX + 504, ry + ROW_H / 2, 20, dd.weatherWmo);
                txStart = TX + 524;
            }

            const char* baseStatus = "Conditions favorables";
            if (dd.isBestDay)                             baseStatus = "Meilleur créneau";
            else if (dd.drawbackCode == DRAWBACK_HEAVY_RAIN) baseStatus = "Pluie forte / orage";
            else if (dd.drawbackCode == DRAWBACK_LIGHT_RAIN) baseStatus = "Un peu de bruine";
            else if (dd.drawbackCode == DRAWBACK_LUNCH)      baseStatus = "À l'heure du déjeuner";

            drawTextFR(c, txStart, mid - 7,
                       dd.eligible ? &InterBold12px : &InterRegular13px,
                       dd.eligible ? G_BLACK : G_DARK_GRAY, baseStatus);

            if (weatherFresh) {
                char condSub[48];
                if (dd.avgWindKmh > 0) {
                    snprintf(condSub, sizeof(condSub), "%s · vent %u km/h",
                             wmoToFrenchLabel(dd.weatherWmo), dd.avgWindKmh);
                } else {
                    snprintf(condSub, sizeof(condSub), "%s", wmoToFrenchLabel(dd.weatherWmo));
                }
                drawTextFR(c, txStart, mid + 11, &InterRegular11px, G_DARK_GRAY, condSub);
            } else {
                drawTextFR(c, txStart, mid + 11, &InterRegular11px, G_DARK_GRAY,
                           "Météo hors-ligne (marée seule)");
            }
        } else {
            ui::drawNoEntryIcon(c, TX + 174, mid - 5, 7, G_BLACK);
            drawCenteredTextFR(c, TX + 244, mid, &InterRegular13px, G_DARK_GRAY, "—");
            drawCenteredTextFR(c, TX + 350, mid, &InterRegular13px, G_DARK_GRAY, "—");
            drawCenteredTextFR(c, TX + 444, mid, &InterRegular13px, G_DARK_GRAY, "—");
            drawTextFR(c, TX + 494, mid, &InterRegular13px, G_DARK_GRAY,
                       "Aucune basse mer de jour");
        }
    }

    drawPageDots(c, VIEW_COQUES_5D, true, "Boutons blancs : changer de carte");
}

void renderViewBoat5d(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);
    drawHeaderBar(c, st);

    const bool weatherFresh = isWeatherFresh(st);
    const PortAccessInfo& port = st.tides.portPouliguen;

    drawTextFR(c, 16, 64, &InterBold16px, G_BLACK, "SORTIE EN BATEAU");
    char portBadge[40];
    snprintf(portBadge, sizeof(portBadge), "Port du Pouliguen : %s",
             port.openNow ? "OUVERT" : "FERMÉ");
    c.fillRoundRect(574, 48, 210, 21, 5, port.openNow ? G_BLACK : G_LIGHT_GRAY);
    if (!port.openNow) c.drawRoundRect(574, 48, 210, 21, 5, G_BLACK);
    drawCenteredTextFR(c, 679, 62, &InterBold12px, port.openNow ? G_WHITE : G_BLACK, portBadge);

    drawTextFR(c, 16, 82, &InterRegular11px, G_DARK_GRAY,
               "Strict : de jour + Port du Pouliguen ouvert >= 2h (eau >= 2.6m, marge 30 min)  ·  Sécurité : vent <= 30 km/h, houle <= 1.2m");

    constexpr int16_t TX    = 16;
    constexpr int16_t TY    = 90;
    constexpr int16_t TW    = 768;
    constexpr int16_t HDR_H = 26;
    constexpr int16_t ROW_H = 66;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 10,  TY + 18, &InterBold12px, G_WHITE, "Jour");
    drawTextFR(c, TX + 104, TY + 18, &InterBold12px, G_WHITE, "Port ouvert");
    drawCenteredTextFR(c, TX + 234, TY + 18, &InterBold12px, G_WHITE, "Note");
    drawCenteredTextFR(c, TX + 328, TY + 18, &InterBold12px, G_WHITE, "Plage max");
    drawCenteredTextFR(c, TX + 432, TY + 18, &InterBold12px, G_WHITE, "Vent");
    drawCenteredTextFR(c, TX + 506, TY + 18, &InterBold12px, G_WHITE, "Houle");
    drawTextFR(c, TX + 550, TY + 18, &InterBold12px, G_WHITE, "Météo & Avis");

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

        // Daily Port du Pouliguen open intervals moved onto Boat card
        if (bd.portWinCount == 0) {
            drawTextFR(c, TX + 104, mid, &InterRegular11px, G_DARK_GRAY, "Fermé");
        } else if (bd.portWinCount == 1) {
            char w0[20];
            formatPortWin(bd.portWins[0], w0, sizeof(w0), true);
            drawTextFR(c, TX + 104, mid, &InterRegular11px, G_BLACK, w0);
        } else {
            char w0[20], w1[20];
            formatPortWin(bd.portWins[0], w0, sizeof(w0), true);
            formatPortWin(bd.portWins[1], w1, sizeof(w1), true);
            drawTextFR(c, TX + 104, mid - 8,  &InterRegular11px, G_BLACK, w0);
            drawTextFR(c, TX + 104, mid + 11, &InterRegular11px, G_BLACK, w1);
        }

        if (bd.stars > 0) {
            ui::drawStarRating(c, TX + 214, mid - 5, 5, bd.stars, 3, G_BLACK);
        } else {
            ui::drawNoEntryIcon(c, TX + 234, mid - 5, 7, G_BLACK);
        }

        if (bd.endHour > bd.startHour + 0.1f) {
            char sStr[8], eStr[8], slotTxt[22], durTxt[16];
            formatFrenchHour(bd.startHour, sStr, sizeof(sStr));
            formatFrenchHour(bd.endHour, eStr, sizeof(eStr));
            snprintf(slotTxt, sizeof(slotTxt), "%s - %s", sStr, eStr);
            const int durMin = static_cast<int>(roundf((bd.endHour - bd.startHour) * 60.0f));
            snprintf(durTxt, sizeof(durTxt), "Durée %dh%02d", durMin / 60, durMin % 60);
            drawCenteredTextFR(c, TX + 328, mid - 7,
                               bd.eligible ? &InterBold14px : &InterRegular13px,
                               bd.eligible ? G_BLACK : G_DARK_GRAY, slotTxt);
            drawCenteredTextFR(c, TX + 328, mid + 11, &InterRegular11px, G_DARK_GRAY, durTxt);
        } else {
            drawCenteredTextFR(c, TX + 328, mid, &InterRegular13px, G_DARK_GRAY, "—");
        }

        char windTxt[20], waveTxt[12];
        formatWindCompact(bd.avgWindKmh, bd.windDirOct, weatherFresh, windTxt, sizeof(windTxt));
        if (weatherFresh && bd.avgWaveM >= 0.0f) snprintf(waveTxt, sizeof(waveTxt), "%.1f m", bd.avgWaveM);
        else snprintf(waveTxt, sizeof(waveTxt), "--");

        drawCenteredTextFR(c, TX + 432, mid, &InterRegular13px, G_BLACK, windTxt);
        drawCenteredTextFR(c, TX + 506, mid, &InterRegular13px, G_BLACK, waveTxt);

        int16_t txStart = TX + 550;
        if (weatherFresh) {
            ui::drawWeatherIcon(c, TX + 560, ry + ROW_H / 2, 20, bd.maxWmo);
            txStart = TX + 580;
        }
        const char* avis = "Sortie possible";
        if (bd.isBestDay)                                avis = "Meilleure sortie";
        else if (bd.drawbackCode == DRAWBACK_HIGH_WAVE)  avis = "Houle > 1.2m";
        else if (bd.drawbackCode == DRAWBACK_HIGH_WIND)  avis = "Vent > 30 km/h";
        else if (bd.drawbackCode == DRAWBACK_HEAVY_RAIN) avis = "Pluie forte";
        else if (bd.drawbackCode == DRAWBACK_LIGHT_RAIN) avis = "Un peu de bruine";
        else if (bd.drawbackCode == DRAWBACK_PORT_TOO_SHORT) avis = "Port < 2h de jour";
        else if (weatherFresh && bd.avgWindKmh <= BOAT_CALM_WIND_KMH) avis = "Mer calme";

        drawTextFR(c, txStart, mid - 7, bd.eligible ? &InterBold12px : &InterRegular13px,
                   bd.eligible ? G_BLACK : G_DARK_GRAY, avis);
        drawTextFR(c, txStart, mid + 11, &InterRegular11px, G_DARK_GRAY,
                   weatherFresh ? wmoToFrenchLabel(bd.maxWmo) : "Météo hors-ligne");
    }

    drawPageDots(c, VIEW_BOAT_5D, true, "Boutons blancs : changer de carte");
}

void renderViewHobie5d(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);
    drawHeaderBar(c, st);

    const bool weatherFresh = isWeatherFresh(st);
    drawTextFR(c, 16, 64, &InterBold16px, G_BLACK, "SORTIE EN HOBIE CAT");
    drawRightTextFR(c, 784, 64, &InterRegular13px, G_DARK_GRAY,
                    "Départ plage");
    drawTextFR(c, 16, 82, &InterRegular11px, G_DARK_GRAY,
               "Sortie de 2h, à marée haute  ·  Strict : de jour + Pleine mer  ·  Idéal : 12-26 km/h, houle <= 1.4m, hors 12h-14h");

    constexpr int16_t TX    = 16;
    constexpr int16_t TY    = 90;
    constexpr int16_t TW    = 768;
    constexpr int16_t HDR_H = 26;
    constexpr int16_t ROW_H = 66;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 10,  TY + 18, &InterBold12px, G_WHITE, "Jour");
    drawCenteredTextFR(c, TX + 144, TY + 18, &InterBold12px, G_WHITE, "Note");
    drawCenteredTextFR(c, TX + 216, TY + 18, &InterBold12px, G_WHITE, "Pleine mer");
    drawCenteredTextFR(c, TX + 314, TY + 18, &InterBold12px, G_WHITE, "Créneau 2h");
    drawCenteredTextFR(c, TX + 428, TY + 18, &InterBold12px, G_WHITE, "Vent");
    drawCenteredTextFR(c, TX + 506, TY + 18, &InterBold12px, G_WHITE, "Houle");
    drawTextFR(c, TX + 550, TY + 18, &InterBold12px, G_WHITE, "Météo & Avis");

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
            ui::drawStarRating(c, TX + 124, mid - 5, 5, hd.stars, 3, G_BLACK);
        } else {
            ui::drawNoEntryIcon(c, TX + 144, mid - 5, 7, G_BLACK);
        }

        if (hd.pmHour > 0.0f) {
            char pmStr[8], sStr[8], eStr[8], slotTxt[22], hTxt[16];
            formatFrenchHour(hd.pmHour, pmStr, sizeof(pmStr));
            formatFrenchHour(hd.startHour, sStr, sizeof(sStr));
            formatFrenchHour(hd.endHour, eStr, sizeof(eStr));
            snprintf(slotTxt, sizeof(slotTxt), "%s - %s", sStr, eStr);
            snprintf(hTxt, sizeof(hTxt), "Eau %.1fm", hd.minHeightM);

            drawCenteredTextFR(c, TX + 216, mid, &InterRegular13px, G_BLACK, pmStr);
            drawCenteredTextFR(c, TX + 314, mid - 7,
                               hd.eligible ? &InterBold14px : &InterRegular13px,
                               hd.eligible ? G_BLACK : G_DARK_GRAY, slotTxt);
            drawCenteredTextFR(c, TX + 314, mid + 11, &InterRegular11px, G_DARK_GRAY, hTxt);

            char windTxt[20], waveTxt[12];
            formatWindCompact(hd.avgWindKmh, hd.windDirOct, weatherFresh, windTxt, sizeof(windTxt));
            if (weatherFresh && hd.avgWaveM >= 0.0f) snprintf(waveTxt, sizeof(waveTxt), "%.1f m", hd.avgWaveM);
            else snprintf(waveTxt, sizeof(waveTxt), "--");

            drawCenteredTextFR(c, TX + 428, mid, &InterRegular13px, G_BLACK, windTxt);
            drawCenteredTextFR(c, TX + 506, mid, &InterRegular13px, G_BLACK, waveTxt);

            int16_t txStart = TX + 550;
            if (weatherFresh) {
                ui::drawWeatherIcon(c, TX + 560, ry + ROW_H / 2, 20, hd.maxWmo);
                txStart = TX + 580;
            }
            const char* avis = "Créneau possible";
            if (hd.isBestDay)                                avis = "Meilleure sortie";
            else if (hd.drawbackCode == DRAWBACK_HIGH_WAVE)  avis = "Houle > 1.4m";
            else if (hd.drawbackCode == DRAWBACK_HIGH_WIND)  avis = "Vent > 35 km/h";
            else if (hd.drawbackCode == DRAWBACK_HEAVY_RAIN) avis = "Pluie forte";
            else if (hd.drawbackCode == DRAWBACK_LUNCH)      avis = "À l'heure du déjeuner";
            else if (hd.drawbackCode == DRAWBACK_LIGHT_RAIN) avis = "Un peu de bruine";
            else if (hd.drawbackCode == DRAWBACK_LOW_WIND)   avis = "Vent faible";
            else if (weatherFresh && hd.avgWindKmh >= HOBIE_MIN_IDEAL_WIND_KMH &&
                     hd.avgWindKmh <= HOBIE_MAX_IDEAL_WIND_KMH) avis = "Bonne brise idéale";

            drawTextFR(c, txStart, mid - 7, hd.eligible ? &InterBold12px : &InterRegular13px,
                       hd.eligible ? G_BLACK : G_DARK_GRAY, avis);
            drawTextFR(c, txStart, mid + 11, &InterRegular11px, G_DARK_GRAY,
                       weatherFresh ? wmoToFrenchLabel(hd.maxWmo) : "Météo hors-ligne");
        } else {
            drawCenteredTextFR(c, TX + 216, mid, &InterRegular13px, G_DARK_GRAY, "—");
            drawCenteredTextFR(c, TX + 314, mid, &InterRegular13px, G_DARK_GRAY, "—");
            drawCenteredTextFR(c, TX + 428, mid, &InterRegular13px, G_DARK_GRAY, "--");
            drawCenteredTextFR(c, TX + 506, mid, &InterRegular13px, G_DARK_GRAY, "--");
            drawTextFR(c, TX + 550, mid, &InterRegular13px, G_DARK_GRAY, "Aucune pleine mer de jour");
        }
    }

    drawPageDots(c, VIEW_HOBIE_5D, true, "Boutons blancs : changer de carte");
}

void renderViewSettings(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);
    drawHeaderBar(c, st);

    drawTextFR(c, 16, 68, &InterBold16px, G_BLACK, "RÉGLAGES");
    char verHdr[48];
    snprintf(verHdr, sizeof(verHdr), "%s · v%s", BRAND_NAME, FW_VERSION);
    drawRightTextFR(c, 784, 68, &InterRegular13px, G_DARK_GRAY, verHdr);

    // Left Card: Device & Sync Status
    constexpr int16_t LX = 16, LY = 82, LW = 312, LH = 356;
    drawThickRoundRect(c, LX, LY, LW, LH, 9, G_BLACK, 2);
    c.fillRoundRect(LX + 2, LY + 2, LW - 4, 24, 7, G_LIGHT_GRAY);
    drawTextFR(c, LX + 12, LY + 18, &InterBold12px, G_BLACK, "ÉTAT DU SYSTÈME");

    auto drawInfoRow = [&](int16_t rowY, const char* label, const char* val) {
        drawTextFR(c, LX + 14, rowY, &InterBold12px, G_DARK_GRAY, label);
        drawTextFR(c, LX + 14, rowY + 18, &InterRegular14px, G_BLACK, val);
        c.drawFastHLine(LX + 14, rowY + 28, LW - 28, G_LIGHT_GRAY);
    };

    char wifiTxt[44];
    if (st.savedWifiSsid[0] != '\0') {
        snprintf(wifiTxt, sizeof(wifiTxt), "%.28s%s", st.savedWifiSsid,
                 strlen(st.savedWifiSsid) > 28 ? "..." : "");
    } else {
        snprintf(wifiTxt, sizeof(wifiTxt), "Aucun réseau (hors-ligne)");
    }
    drawInfoRow(LY + 44, "Réseau Wi-Fi enregistré", wifiTxt);

    char syncTxt[36];
    if (!st.weather.valid || st.weather.fetchedAtUtc <= 0 || st.nowUtc < st.weather.fetchedAtUtc) {
        snprintf(syncTxt, sizeof(syncTxt), "Jamais synchronisé");
    } else {
        const long ageMin = static_cast<long>((st.nowUtc - st.weather.fetchedAtUtc) / 60);
        if (ageMin < 2) snprintf(syncTxt, sizeof(syncTxt), "À l'instant");
        else if (ageMin < 60) snprintf(syncTxt, sizeof(syncTxt), "Il y a %ld min", ageMin);
        else snprintf(syncTxt, sizeof(syncTxt), "Il y a %ldh%02ld", ageMin / 60, ageMin % 60);
    }
    drawInfoRow(LY + 94, "Dernière synchro météo / ARS", syncTxt);

    char batTxt[32];
    snprintf(batTxt, sizeof(batTxt), "%u%% · %.2f V", st.sensors.batteryPct, st.sensors.batteryV);
    drawTextFR(c, LX + 14, LY + 144, &InterBold12px, G_DARK_GRAY, "Batterie LiPo");
    drawTextFR(c, LX + 14, LY + 162, &InterRegular14px, G_BLACK, batTxt);
    ui::drawBatteryIcon(c, LX + LW - 46, LY + 146, st.sensors.batteryPct,
                        st.sensors.batteryLow, G_BLACK, G_WHITE);
    c.drawFastHLine(LX + 14, LY + 172, LW - 28, G_LIGHT_GRAY);

    const time_t baseOta = (st.lastOtaCheckUtc > 0) ? st.lastOtaCheckUtc : st.nowUtc;
    const time_t nextOta = baseOta + static_cast<time_t>(OTA_CHECK_INTERVAL_SEC);
    struct tm tmNext = {};
    localtime_r(&nextOta, &tmNext);
    char otaTxt[40];
    snprintf(otaTxt, sizeof(otaTxt), "%s %d %s (auto. 7j)",
             kWeekdaysShort[tmNext.tm_wday % 7], tmNext.tm_mday,
             kMonthsShort[tmNext.tm_mon % 12]);
    drawInfoRow(LY + 194, "Prochaine vérif. mise à jour", otaTxt);

    char houseTxt[28];
    if (st.sensors.shtValid) {
        snprintf(houseTxt, sizeof(houseTxt), "%.1f°C · %.0f%% hum.",
                 st.sensors.tempC, st.sensors.humidityPct);
    } else {
        snprintf(houseTxt, sizeof(houseTxt), "Capteur indisponible");
    }
    drawInfoRow(LY + 244, "Climat intérieur (Maison)", houseTxt);

    if (st.settingsNotice[0] != '\0') {
        c.fillRoundRect(LX + 12, LY + LH - 46, LW - 24, 34, 6, G_BLACK);
        drawCenteredTextFR(c, LX + LW / 2, LY + LH - 24, &InterBold12px, G_WHITE,
                           st.settingsNotice);
    } else {
        drawTextFR(c, LX + 14, LY + LH - 24, &InterRegular11px, G_DARK_GRAY,
                   "Marées & soleil 100% hors-ligne par RTC");
    }

    // Right Card: Interactive Actions (6 rows)
    constexpr int16_t RX = 342, RY = 82, RW = 442, RH = 356;
    drawThickRoundRect(c, RX, RY, RW, RH, 9, G_BLACK, 2);
    c.fillRoundRect(RX + 2, RY + 2, RW - 4, 24, 7, G_LIGHT_GRAY);
    drawTextFR(c, RX + 12, RY + 18, &InterBold12px, G_BLACK, "ACTIONS");

    const char* modeBadge = st.settingsEntered ? "Blancs : choisir · Vert : valider"
                                               : "Bouton Vert : entrer";
    const int16_t bw = measureTextFR(&InterBold12px, modeBadge) + 16;
    c.fillRoundRect(RX + RW - bw - 8, RY + 5, bw, 18, 4, G_BLACK);
    drawCenteredTextFR(c, RX + RW - 8 - bw / 2, RY + 18, &InterBold12px, G_WHITE, modeBadge);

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
        "Mettre à jour météo, houle, ARS et micrologiciel",
        "Alerte sonore au meilleur départ (de jour uniquement)",
        "Jouer la mélodie de départ maintenant",
        "Ouvrir le portail \"LaBaule-Maree\" sur téléphone",
        hasWifi ? "Effacer le réseau enregistré (100% hors-ligne)"
                : "Aucun réseau enregistré actuellement",
        "Revenir au tableau des marées du jour"
    };

    for (uint8_t i = 0; i < 6; ++i) {
        const int16_t oy = RY + 32 + i * 53;
        constexpr int16_t OH = 48;
        const bool selected = st.settingsEntered && (st.settingsCursor == i);
        const uint8_t titleCol = selected ? G_WHITE : G_BLACK;
        const uint8_t subCol   = selected ? G_LIGHT_GRAY : G_DARK_GRAY;

        if (selected) {
            c.fillRoundRect(RX + 12, oy, RW - 24, OH, 6, G_BLACK);
            c.fillTriangle(RX + 22, oy + 17, RX + 22, oy + 31, RX + 32, oy + 24, G_WHITE);
        } else {
            c.fillRoundRect(RX + 12, oy, RW - 24, OH, 6, G_WHITE);
            c.drawRoundRect(RX + 12, oy, RW - 24, OH, 6, G_DARK_GRAY);
        }

        const int16_t tx = selected ? (RX + 40) : (RX + 24);
        drawTextFR(c, tx, oy + 21, &InterBold14px, titleCol, kOptTitle[i]);
        drawTextFR(c, tx, oy + 39, &InterRegular11px, subCol, kOptSub[i]);

        if (i == 1) {
            const char* pillTxt = st.chimeEnabled ? "ACTIVÉ" : "DÉSACTIVÉ";
            const uint8_t pillBg = st.chimeEnabled
                                       ? (selected ? G_WHITE : G_BLACK)
                                       : (selected ? G_DARK_GRAY : G_LIGHT_GRAY);
            const uint8_t pillFg = st.chimeEnabled
                                       ? (selected ? G_BLACK : G_WHITE)
                                       : (selected ? G_WHITE : G_BLACK);
            c.fillRoundRect(RX + RW - 94, oy + 5, 74, 19, 4, pillBg);
            drawCenteredTextFR(c, RX + RW - 57, oy + 19, &InterBold12px, pillFg, pillTxt);
        }
    }

    drawPageDots(c, VIEW_SETTINGS, true,
                 st.settingsEntered ? "Boutons blancs : choisir  ·  Bouton vert : valider"
                                    : "Boutons blancs : cartes  ·  Bouton vert : entrer");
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
