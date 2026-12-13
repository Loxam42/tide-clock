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
    constexpr int16_t H = 42;
    c.fillRect(0, 0, EPD_WIDTH, H, G_BLACK);

    // Left: Location + French Date (NO digital clock)
    struct tm tmLoc = {};
    localtime_r(&st.nowUtc, &tmLoc);
    const bool isNight = (tmLoc.tm_hour >= QUIET_HOURS_START || tmLoc.tm_hour < QUIET_HOURS_END);

    char locDateBuf[40];
    snprintf(locDateBuf, sizeof(locDateBuf), "LA BAULE · %s %d %s",
             kWeekdaysShort[tmLoc.tm_wday % 7],
             tmLoc.tm_mday,
             kMonthsShort[tmLoc.tm_mon % 12]);
    drawTextFR(c, 12, 27, &InterBold16px, G_WHITE, locDateBuf);

    const int16_t dateEndX = 12 + measureTextFR(&InterBold16px, locDateBuf);
    int16_t nextX = max<int16_t>(238, dateEndX + 12);

    // Center-Left: Sunrise - Sunset (NO moon, NO day length)
    if (st.astro.sunValid) {
        char sr[8], ss[8], sunBuf[24];
        formatFrenchHour(st.astro.sunriseLocalH, sr, sizeof(sr));
        formatFrenchHour(st.astro.sunsetLocalH, ss, sizeof(ss));
        snprintf(sunBuf, sizeof(sunBuf), "%s - %s", sr, ss);
        c.drawFastHLine(nextX, 24, 14, G_WHITE);
        c.fillCircle(nextX + 7, 22, 4, G_LIGHT_GRAY);
        drawTextFR(c, nextX + 18, 27, &InterRegular13px, G_WHITE, sunBuf);
        nextX = nextX + 18 + measureTextFR(&InterRegular13px, sunBuf) + 14;
    }

    // Center-Right: Indoor Temperature labeled "Maison" with °C (NO humidity)
    char houseBuf[24];
    if (st.sensors.shtValid) {
        snprintf(houseBuf, sizeof(houseBuf), "Maison %.1f°C", st.sensors.tempC);
    } else {
        snprintf(houseBuf, sizeof(houseBuf), "Maison --°C");
    }
    const int16_t houseX = max<int16_t>(394, nextX);
    drawTextFR(c, houseX, 27, &InterBold14px, G_WHITE, houseBuf);

    const int16_t brandLeft = 788 - measureTextFR(&InterRegular13px, BRAND_NAME);

    // Battery icon shown ONLY when it is time to recharge (< 3.55V)
    if (st.sensors.batteryLow) {
        const int16_t batBadgeLeft = brandLeft - 78;
        ui::drawBatteryIcon(c, batBadgeLeft + 16, 10, st.sensors.batteryPct, true, G_WHITE, G_BLACK);
        c.fillRoundRect(batBadgeLeft, 25, 68, 14, 3, G_WHITE);
        drawCenteredTextFR(c, batBadgeLeft + 34, 36, &InterRegular11px, G_BLACK, "CHARGER");
    }

    // Slashed Wi-Fi icon shown ONLY when disconnected during daytime (never at night)
    if (!st.lastWifiOk && !isNight) {
        const int16_t wifiX = st.sensors.batteryLow ? (brandLeft - 98) : (brandLeft - 22);
        ui::drawWifiIcon(c, wifiX, 27, false, G_WHITE, G_LIGHT_GRAY);
    }

    drawRightTextFR(c, 788, 26, &InterRegular13px, G_LIGHT_GRAY, BRAND_NAME);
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
        return constrain(py, static_cast<int16_t>(plotTop + 12), static_cast<int16_t>(plotBot - 6));
    };

    auto hourToX = [&](float hr) -> int16_t {
        return GX + static_cast<int16_t>((hr / 24.0f) * GW + 0.5f);
    };

    // Soft editorial open plot (no heavy outer box): night shading + meter gridlines
    if (st.astro.sunValid) {
        const int16_t srX = hourToX(st.astro.sunriseLocalH);
        const int16_t ssX = hourToX(st.astro.sunsetLocalH);
        for (int16_t y = plotTop; y < plotBot; y += 3) {
            for (int16_t x = GX + 1; x < srX; x += 3) c.drawPixel(x, y, G_LIGHT_GRAY);
            for (int16_t x = ssX; x < GX + GW; x += 3) c.drawPixel(x, y, G_LIGHT_GRAY);
        }
    }

    for (int m = static_cast<int>(ceilf(minM)); m <= static_cast<int>(floorf(maxM)); m += 2) {
        const int16_t y = heightToY(static_cast<float>(m));
        drawDashedHLine(c, GX, GX + GW, y, G_LIGHT_GRAY, 4, 5);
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

    // Single-line bold extrema annotations cleanly above peaks / below troughs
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
        const int16_t cx = constrain(ex, static_cast<int16_t>(GX + lw / 2 + 2),
                                     static_cast<int16_t>(GX + GW - lw / 2 - 2));

        if (ev.isHigh) {
            const int16_t ty = max<int16_t>(plotTop - 2, ey - 8);
            drawCenteredTextFR(c, cx, ty, &InterBold12px, G_BLACK, lbl);
        } else {
            const int16_t ty = min<int16_t>(plotBot - 5, ey + 15);
            drawCenteredTextFR(c, cx, ty, &InterBold12px, G_BLACK, lbl);
        }
    }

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

    // Live 2px vertical progression line (no digital clock needed)
    const int16_t nowX = hourToX(ts.nowLocalHour);
    const int16_t nowY = heightToY(ts.currentHeightM);
    c.drawFastVLine(nowX, plotTop, plotH, G_BLACK);
    if (nowX + 1 <= GX + GW) {
        c.drawFastVLine(nowX + 1, plotTop, plotH, G_BLACK);
    }
    c.fillCircle(nowX, nowY, 7, G_BLACK);
    c.fillCircle(nowX, nowY, 4, G_WHITE);
    c.fillCircle(nowX, nowY, 2, G_BLACK);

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
            drawCenteredTextFR(c, cx, wy + 39, &InterBold12px, G_BLACK, tStr);
        }
    }
}

void drawWeatherAndSeaCard(Gray4Canvas& c, const DashboardState& st, bool weatherFresh) {
    constexpr int16_t X = 14;
    constexpr int16_t Y = 324;
    constexpr int16_t W = 432;
    constexpr int16_t H = 144;

    drawThickRoundRect(c, X, Y, W, H, 8, G_BLACK, 2);
    c.fillRoundRect(X + 2, Y + 2, W - 4, 24, 6, G_LIGHT_GRAY);

    if (weatherFresh) {
        drawTextFR(c, X + 12, Y + 18, &InterBold12px, G_BLACK, "MÉTÉO & MER");

        // Age indicator only if older than 2 hours
        const long ageH = static_cast<long>((st.nowUtc - st.weather.fetchedAtUtc) / 3600);
        if (ageH >= 2) {
            char ageBuf[24];
            snprintf(ageBuf, sizeof(ageBuf), "il y a %ldh", ageH);
            drawRightTextFR(c, X + W - 12, Y + 18, &InterRegular11px, G_DARK_GRAY, ageBuf);
        }

        // Left half: Current Air (°C), WMO label, Wind icon + speed, Mer + Houle pill
        ui::drawWeatherIcon(c, X + 34, Y + 58, 34, st.weather.wmoCode);
        char airBuf[16];
        snprintf(airBuf, sizeof(airBuf), "%.0f°C", st.weather.tempC);
        drawTextFR(c, X + 62, Y + 67, &InterBold24px, G_BLACK, airBuf);

        drawTextFR(c, X + 16, Y + 86, &InterRegular13px, G_BLACK,
                   wmoToFrenchLabel(st.weather.wmoCode));

        ui::drawWindIcon(c, X + 16, Y + 94, 14, G_BLACK);
        char windBuf[28];
        snprintf(windBuf, sizeof(windBuf), "%.0f km/h (raf. %.0f)",
                 st.weather.windKmh, st.weather.windGustKmh);
        drawTextFR(c, X + 36, Y + 104, &InterRegular11px, G_DARK_GRAY, windBuf);

        c.fillRoundRect(X + 14, Y + 112, 198, 24, 5, G_BLACK);
        char marineBuf[36];
        if (st.weather.marineValid) {
            snprintf(marineBuf, sizeof(marineBuf), "Mer %.0f°C · Houle %.1fm",
                     st.weather.seaTempC, st.weather.waveHeightM);
        } else {
            snprintf(marineBuf, sizeof(marineBuf), "Mer --°C · Houle --m");
        }
        drawCenteredTextFR(c, X + 113, Y + 128, &InterBold12px, G_WHITE, marineBuf);

        // Right half: 3-day forecast (Dem., J+2, J+3)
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
            drawCenteredTextFR(c, cx, Y + 106, &InterBold14px, G_BLACK, maxStr);
            drawCenteredTextFR(c, cx, Y + 125, &InterRegular13px, G_DARK_GRAY, minStr);
        }
    } else {
        // Graceful offline alternative: 4-day Coefficient numbers WITHOUT bar chart (uniform style, no "Hors-ligne", no "BM")
        drawTextFR(c, X + 12, Y + 18, &InterBold12px, G_BLACK, "COEFFICIENTS À VENIR");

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
            else if (i == 1) snprintf(dLbl, sizeof(dLbl), "Dem.");
            else snprintf(dLbl, sizeof(dLbl), "%s %d", kWeekdaysShort[d.weekday % 7], d.day);
            drawCenteredTextFR(c, cx, Y + 46, &InterBold12px, G_DARK_GRAY, dLbl);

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
                char bmStr[8], bmLbl[22];
                formatFrenchHour(bestBmH, bmStr, sizeof(bmStr));
                snprintf(bmLbl, sizeof(bmLbl), "Basse mer %s", bmStr);
                drawCenteredTextFR(c, cx, Y + 120, &InterRegular11px, G_DARK_GRAY, bmLbl);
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

void drawPortPouliguenCard(Gray4Canvas& c, int16_t x, int16_t y, int16_t w, int16_t h,
                           const PortAccessInfo& port) {
    if (h < 56 || !port.valid) return;

    drawThickRoundRect(c, x, y, w, h, 9, G_BLACK, 2);
    c.fillRoundRect(x + 2, y + 2, w - 4, 24, 7, G_LIGHT_GRAY);
    drawTextFR(c, x + 10, y + 18, &InterBold12px, G_BLACK, "PORT DU POULIGUEN");

    const char* badgeTxt = port.openNow ? "OUVERT" : "FERMÉ";
    if (port.openNow) {
        c.fillRoundRect(x + w - 68, y + 5, 60, 18, 4, G_BLACK);
        drawCenteredTextFR(c, x + w - 38, y + 18, &InterBold12px, G_WHITE, badgeTxt);
    } else {
        c.fillRoundRect(x + w - 68, y + 5, 60, 18, 4, G_WHITE);
        c.drawRoundRect(x + w - 68, y + 5, 60, 18, 4, G_BLACK);
        drawCenteredTextFR(c, x + w - 38, y + 18, &InterBold12px, G_BLACK, badgeTxt);
    }

    char nextStr[8], winSummary[56];
    formatFrenchHour(port.nextEventHour, nextStr, sizeof(nextStr));
    if (port.count == 0) {
        snprintf(winSummary, sizeof(winSummary), "Aucun passage aujourd'hui");
    } else if (port.count == 1) {
        formatPortWin(port.windows[0], winSummary, sizeof(winSummary), (h < 112));
    } else {
        char w0[20], w1[20];
        formatPortWin(port.windows[0], w0, sizeof(w0), (h < 112));
        formatPortWin(port.windows[1], w1, sizeof(w1), (h < 112));
        snprintf(winSummary, sizeof(winSummary), "%s  ·  %s", w0, w1);
    }

    const int16_t bodyTop = y + 28;
    const int16_t bodyH   = h - 30;

    if (h >= 112) {
        char statusBuf[56];
        if (port.openNow) {
            snprintf(statusBuf, sizeof(statusBuf),
                     port.nextEventTomorrow ? "Entrée / sortie libre (dem. %s)"
                                            : "Entrée / sortie jusqu'à %s",
                     nextStr);
        } else {
            snprintf(statusBuf, sizeof(statusBuf),
                     port.nextEventTomorrow ? "Ouvre demain à %s"
                                            : "Prochaine ouverture %s",
                     nextStr);
        }
        drawTextFR(c, x + 12, bodyTop + 18, &InterBold14px, G_BLACK, statusBuf);

        char passBuf[72];
        snprintf(passBuf, sizeof(passBuf), "Passages : %s", winSummary);
        drawTextFR(c, x + 12, bodyTop + 37, &InterRegular11px, G_DARK_GRAY, passBuf);

        if (port.bestTour3h.valid) {
            const BoatTourSlot& bt = port.bestTour3h;
            const int16_t ty = bodyTop + 44;
            const int16_t th = (y + h - 8) - ty;
            if (th >= 38) {
                c.fillRoundRect(x + 10, ty, w - 20, th, 7, G_WHITE);
                c.drawRoundRect(x + 10, ty, w - 20, th, 7, G_BLACK);
                ui::drawStarIcon(c, x + 22, ty + 14, 4, G_DARK_GRAY);
                drawTextFR(c, x + 31, ty + 18, &InterBold12px, G_DARK_GRAY, "Meilleure sortie");

                char sStr[8], eStr[8], tourBuf[48];
                formatFrenchHour(bt.startHour, sStr, sizeof(sStr));
                formatFrenchHour(bt.endHour, eStr, sizeof(eStr));
                snprintf(tourBuf, sizeof(tourBuf), "%s %d · %s - %s",
                         kWeekdaysShort[bt.weekday % 7], bt.day, sStr, eStr);
                drawTextFR(c, x + 20, ty + min<int16_t>(39, th - 7),
                           &InterBold14px, G_BLACK, tourBuf);
            }
        }
    } else if (h >= 82) {
        char statusBuf[48];
        if (port.openNow) {
            snprintf(statusBuf, sizeof(statusBuf),
                     port.nextEventTomorrow ? "Ouvert (ferme dem. %s)"
                                            : "Ouvert jusqu'à %s",
                     nextStr);
        } else {
            snprintf(statusBuf, sizeof(statusBuf),
                     port.nextEventTomorrow ? "Ouvre demain à %s"
                                            : "Ouvre à %s",
                     nextStr);
        }
        drawTextFR(c, x + 12, bodyTop + 19, &InterBold14px, G_BLACK, statusBuf);

        char passBuf[64];
        snprintf(passBuf, sizeof(passBuf), "Passages : %s", winSummary);
        drawTextFR(c, x + 12, bodyTop + min<int16_t>(42, bodyH - 8),
                   &InterRegular13px, G_DARK_GRAY, passBuf);
    } else {
        char compBuf[68];
        if (port.openNow) {
            snprintf(compBuf, sizeof(compBuf), "Jusqu'à %s · %s", nextStr, winSummary);
        } else {
            snprintf(compBuf, sizeof(compBuf), "Ouvre %s · %s", nextStr, winSummary);
        }
        drawTextFR(c, x + 10, bodyTop + bodyH / 2 + 5, &InterBold12px, G_BLACK, compBuf);
    }
}

void drawCoquesAndPortColumn(Gray4Canvas& c, const DashboardState& st, bool weatherFresh) {
    constexpr int16_t X     = 458;
    constexpr int16_t Y     = 50;
    constexpr int16_t W     = 328;
    constexpr int16_t Y_END = 468;
    constexpr int16_t PORT_MIN_H = 72;

    // 1. Determine active alert (rain / ARS / wind / swell)
    const bool arsClosed  = (st.weather.arsLevel == 3);
    const bool arsWarn    = (st.weather.arsLevel == 2);
    const bool arsToleree = (st.weather.arsLevel == 1);
    const bool rainAlert  = weatherFresh && st.weather.rainAlert48h;
    const bool windAlert  = weatherFresh && (st.weather.windGustKmh >= COQUES_WIND_GUST_ALERT_KMH);
    const bool waveAlert  = weatherFresh && st.weather.marineValid &&
                            (st.weather.waveHeightM >= COQUES_WAVE_ALERT_M);
    const bool hasAlert   = arsClosed || arsWarn || arsToleree || rainAlert || windAlert || waveAlert;

    int16_t boxH = 0;
    const char* alertTitle = "";
    char advice[56]  = {};
    char detail[140] = {};
    char line1[96]   = {};
    char line2[96]   = {};
    int detailLines  = 0;
    bool isLightCard = false;
    uint8_t boxCol   = G_DARK_GRAY;

    if (hasAlert) {
        if (arsClosed) {
            boxCol     = G_BLACK;
            alertTitle = "PÊCHE INTERDITE";
            snprintf(detail, sizeof(detail), "%s",
                     (st.weather.arsDetail[0] != '\0')
                         ? st.weather.arsDetail
                         : "Arrêté préfectoral / sanitaire (ARS)");
        } else if (rainAlert) {
            alertTitle = "PÊCHE DÉCONSEILLÉE";
            snprintf(advice, sizeof(advice), "Attendre 48h après les fortes pluies");
            detail[0] = '\0';
        } else if (arsWarn) {
            alertTitle = "PÊCHE DÉCONSEILLÉE";
            snprintf(advice, sizeof(advice), "%s",
                     (st.weather.arsAdvice[0] != '\0')
                         ? st.weather.arsAdvice
                         : "Cuisson indispensable");
            snprintf(detail, sizeof(detail), "%s",
                     (st.weather.arsDetail[0] != '\0')
                         ? st.weather.arsDetail
                         : "Qualité sanitaire médiocre (ARS)");
        } else if (arsToleree) {
            isLightCard = true;
            boxCol      = G_LIGHT_GRAY;
            alertTitle  = "PÊCHE TOLÉRÉE";
            snprintf(advice, sizeof(advice), "%s",
                     (st.weather.arsAdvice[0] != '\0')
                         ? st.weather.arsAdvice
                         : "Cuisson recommandée");
            snprintf(detail, sizeof(detail), "%s",
                     (st.weather.arsDetail[0] != '\0')
                         ? st.weather.arsDetail
                         : "Qualité sanitaire moyenne (ARS)");
        } else if (windAlert) {
            alertTitle = "PRUDENCE : VENT FORT";
            snprintf(detail, sizeof(detail), "Rafales à %.0f km/h sur l'estran",
                     st.weather.windGustKmh);
        } else if (waveAlert) {
            alertTitle = "PRUDENCE : FORTE HOULE";
            snprintf(detail, sizeof(detail), "Houle de %.1f m au bord de l'eau",
                     st.weather.waveHeightM);
        }

        detailLines = (detail[0] != '\0')
                          ? wrapTwoLines(&InterRegular11px, W - 32, detail,
                                         line1, sizeof(line1), line2, sizeof(line2))
                          : 0;
        const bool hasAdvice = (advice[0] != '\0');
        boxH = (hasAdvice ? 42 : 26) + detailLines * 14 + (detailLines > 0 ? 4 : 2);
    }

    // 2. Plan Coques height dynamically so Port du Pouliguen fits comfortably below
    const CoquesPlan& plan = st.tides.coques;
    const int16_t bodyStartY = Y + 36 + (hasAlert ? (boxH + 7) : 0);
    const int16_t maxCoquesEnd = Y_END - (st.tides.portPouliguen.valid ? (PORT_MIN_H + 8) : 0);
    const int16_t availSlotsH = max<int16_t>(60, maxCoquesEnd - bodyStartY - 8);

    int slotCountToDraw = 0;
    int16_t bestH = 74;
    int16_t otherH = 66;
    int16_t slotGap = 6;
    int16_t slotsTotalH = 0;

    if (plan.count == 0) {
        slotsTotalH = 76;
    } else {
        // Prefer roomier cards when <=2 slots; tighten if 3 slots so Port section still breathes
        const bool roomy = (plan.count <= 2 && availSlotsH >= 152);
        bestH  = roomy ? 74 : 64;
        otherH = roomy ? 66 : 58;
        slotGap = roomy ? 7 : 5;

        int16_t usedH = 0;
        for (int i = 0; i < plan.count; ++i) {
            const int16_t ch = plan.slots[i].isBest ? bestH : otherH;
            const int16_t need = (i > 0 ? slotGap : 0) + ch;
            if ((usedH + need) <= availSlotsH) {
                usedH += need;
                ++slotCountToDraw;
            } else {
                break;
            }
        }
        slotsTotalH = usedH;
    }

    const int16_t coquesH = (bodyStartY - Y) + slotsTotalH + 8;

    // 3. Draw Top Coques Card
    drawThickRoundRect(c, X, Y, W, coquesH, 10, G_BLACK, 2);
    c.fillRoundRect(X + 2, Y + 2, W - 4, 28, 8, G_BLACK);
    const char* coquesHdr = "Meilleur départ pour la pêche aux coques";
    const Gray2Font* hdrFont = (measureTextFR(&InterBold12px, coquesHdr) <= (W - 12))
                                   ? &InterBold12px
                                   : &InterRegular11px;
    drawCenteredTextFR(c, X + W / 2, Y + 20, hdrFont, G_WHITE, coquesHdr);

    int16_t curY = Y + 36;
    if (hasAlert) {
        c.fillRoundRect(X + 10, curY, W - 20, boxH, 7, boxCol);
        if (isLightCard) {
            c.drawRoundRect(X + 10, curY, W - 20, boxH, 7, G_BLACK);
        }
        const uint8_t titleCol  = isLightCard ? G_BLACK : G_WHITE;
        const uint8_t adviceCol = isLightCard ? G_BLACK : G_WHITE;
        const uint8_t detCol    = isLightCard ? G_DARK_GRAY : G_LIGHT_GRAY;

        drawCenteredTextFR(c, X + W / 2, curY + 17, &InterBold14px, titleCol, alertTitle);
        int16_t detY = curY + 34;
        if (advice[0] != '\0') {
            drawCenteredTextFR(c, X + W / 2, curY + 33, &InterBold12px, adviceCol, advice);
            detY = curY + 48;
        }
        if (detailLines >= 1) {
            drawCenteredTextFR(c, X + W / 2, detY, &InterRegular11px, detCol, line1);
        }
        if (detailLines >= 2) {
            drawCenteredTextFR(c, X + W / 2, detY + 14, &InterRegular11px, detCol, line2);
        }
        curY += boxH + 7;
    }

    if (plan.count == 0) {
        drawCenteredTextFR(c, X + W / 2, curY + 28, &InterBold14px, G_BLACK,
                           "Aucun créneau optimal");
        drawCenteredTextFR(c, X + W / 2, curY + 49, &InterRegular13px, G_DARK_GRAY,
                           "Les coques font la grasse mat'");
    } else {
        uint32_t usedQuipMask = 0;
        for (int i = 0; i < slotCountToDraw; ++i) {
            const CoquesSlot& sl = plan.slots[i];
            const int16_t cardH  = sl.isBest ? bestH : otherH;
            const bool isCompactCard = (cardH <= 64);

            char depStr[8], bmStr[8], leftTxt[36], rightTxt[24], bmTxt[44];
            formatFrenchHour(sl.depHour, depStr, sizeof(depStr));
            formatFrenchHour(sl.bmHour, bmStr, sizeof(bmStr));

            if (sl.dayIdx == 0) {
                snprintf(leftTxt, sizeof(leftTxt), "Auj. · Coeff. %u", sl.coeff);
            } else if (sl.dayIdx == 1) {
                snprintf(leftTxt, sizeof(leftTxt), "Dem. · Coeff. %u", sl.coeff);
            } else {
                snprintf(leftTxt, sizeof(leftTxt), "%s %d · Coeff. %u",
                         kWeekdaysShort[sl.weekday % 7], sl.day, sl.coeff);
            }
            snprintf(rightTxt, sizeof(rightTxt), "Dép. %s", depStr);
            snprintf(bmTxt, sizeof(bmTxt), "Basse mer %s (%.1fm)", bmStr, sl.bmHeightM);
            const char* quip = pickCoquesQuip(sl, usedQuipMask, weatherFresh);

            c.fillRoundRect(X + 10, curY, W - 20, cardH, 7, G_WHITE);
            if (sl.isBest) {
                drawThickRoundRect(c, X + 10, curY, W - 20, cardH, 7, G_BLACK, 2);
                ui::drawStarIcon(c, X + 26, curY + (isCompactCard ? 16 : 18), 6, G_BLACK);
                drawTextFR(c, X + 38, curY + (isCompactCard ? 21 : 23), &InterRegular14px, G_BLACK, leftTxt);
                drawRightTextFR(c, X + W - 18, curY + (isCompactCard ? 21 : 23), &InterRegular14px, G_BLACK, rightTxt);
                drawTextFR(c, X + 20, curY + (isCompactCard ? 39 : 43), &InterRegular11px, G_DARK_GRAY, bmTxt);
                drawTextFR(c, X + 20, curY + (isCompactCard ? 56 : 62), &InterRegular11px, G_BLACK, quip);
            } else {
                c.drawRoundRect(X + 10, curY, W - 20, cardH, 7, G_DARK_GRAY);
                drawTextFR(c, X + 20, curY + (isCompactCard ? 19 : 21), &InterBold14px, G_BLACK, leftTxt);
                drawRightTextFR(c, X + W - 18, curY + (isCompactCard ? 19 : 21), &InterBold14px, G_BLACK, rightTxt);
                drawTextFR(c, X + 20, curY + (isCompactCard ? 36 : 40), &InterRegular11px, G_DARK_GRAY, bmTxt);
                drawTextFR(c, X + 20, curY + (isCompactCard ? 51 : 57), &InterRegular11px, G_BLACK, quip);
            }

            curY += cardH + slotGap;
        }
    }

    // 4. Adaptive Bottom-Right Section: Port du Pouliguen Boat Entry / Exit
    const int16_t portY = Y + coquesH + 8;
    const int16_t portH = Y_END - portY;
    drawPortPouliguenCard(c, X, portY, W, portH, st.tides.portPouliguen);
}

void renderViewDashboardMain(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    const bool weatherFresh = isWeatherFresh(st);
    drawHeaderBar(c, st);
    drawTodayCurveAndHourlyBar(c, st, weatherFresh);
    drawWeatherAndSeaCard(c, st, weatherFresh);
    drawCoquesAndPortColumn(c, st, weatherFresh);
}

void renderViewMultidayTides(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    drawHeaderBar(c, st);

    drawTextFR(c, 16, 70, &InterBold16px, G_BLACK,
               "MARÉES DES 5 PROCHAINS JOURS");
    drawRightTextFR(c, 784, 70, &InterRegular13px, G_DARK_GRAY,
                    "Station : Le Pouliguen (Baie de La Baule)");

    constexpr int16_t TX    = 16;
    constexpr int16_t TY    = 84;
    constexpr int16_t TW    = 768;
    constexpr int16_t HDR_H = 30;
    constexpr int16_t ROW_H = 62;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 12,  TY + 20, &InterBold12px, G_WHITE, "Date");
    drawCenteredTextFR(c, TX + 190, TY + 20, &InterBold12px, G_WHITE, "Coeff.");
    drawCenteredTextFR(c, TX + 305, TY + 20, &InterBold12px, G_WHITE, "Marée 1");
    drawCenteredTextFR(c, TX + 435, TY + 20, &InterBold12px, G_WHITE, "Marée 2");
    drawCenteredTextFR(c, TX + 565, TY + 20, &InterBold12px, G_WHITE, "Marée 3");
    drawCenteredTextFR(c, TX + 695, TY + 20, &InterBold12px, G_WHITE, "Marée 4");

    for (int dIdx = 0; dIdx < 5; ++dIdx) {
        const CompactTideDayMeta& d = st.tides.days[dIdx];
        const int16_t ry = TY + HDR_H + dIdx * ROW_H;
        const bool isToday = (dIdx == 0);

        if (isToday) {
            c.fillRect(TX, ry + 1, TW, ROW_H - 2, G_LIGHT_GRAY);
            c.fillRect(TX, ry + 1, 5, ROW_H - 2, G_BLACK);
        }
        c.drawFastHLine(TX, ry + ROW_H, TW, G_DARK_GRAY);

        char dateBuf[24];
        if (isToday) {
            snprintf(dateBuf, sizeof(dateBuf), "Aujourd'hui %d", d.day);
        } else {
            snprintf(dateBuf, sizeof(dateBuf), "%s %d %s",
                     kWeekdaysFull[d.weekday % 7], d.day,
                     kMonthsShort[(d.month - 1) % 12]);
        }
        drawTextFR(c, TX + 14, ry + 36,
                   isToday ? &InterBold14px : &InterRegular13px, G_BLACK, dateBuf);

        char coeffBuf[16];
        snprintf(coeffBuf, sizeof(coeffBuf), "%u / %u", d.amCoeff, d.pmCoeff);
        drawCenteredTextFR(c, TX + 190, ry + 36, &InterBold16px, G_BLACK, coeffBuf);

        static const int16_t colCx[4] = { 305, 435, 565, 695 };
        for (int e = 0; e < 4; ++e) {
            if (e < d.numEvents) {
                char tb[8], line1[20], line2[12];
                formatFrenchHour(d.events[e].localHour, tb, sizeof(tb));
                snprintf(line1, sizeof(line1), "%s %s",
                         d.events[e].isHigh ? "Pleine mer" : "Basse mer", tb);
                snprintf(line2, sizeof(line2), "%.2f m", d.events[e].heightM);
                drawCenteredTextFR(c, TX + colCx[e], ry + 26, &InterBold12px, G_BLACK, line1);
                drawCenteredTextFR(c, TX + colCx[e], ry + 46, &InterRegular11px, G_DARK_GRAY, line2);
            } else {
                drawCenteredTextFR(c, TX + colCx[e], ry + 36, &InterRegular13px, G_DARK_GRAY, "-");
            }
        }
    }

    drawCenteredTextFR(c, EPD_WIDTH / 2, 456, &InterRegular11px, G_DARK_GRAY,
                       "[1] Synchro Météo/Mer   ·   [2] Vue Principale   ·   [3] Configurer Wi-Fi");
}

} // namespace

void renderDashboard(EpdGray4& epd, const DashboardState& state) {
    if (state.activeView == VIEW_MULTIDAY_TIDES) {
        renderViewMultidayTides(epd, state);
    } else {
        renderViewDashboardMain(epd, state);
    }
}
