#include "dashboard.h"
#include "config.h"
#include "ui/icons.h"

#include <Fonts/FreeSans12pt7b.h>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <math.h>
#include <stdio.h>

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

void formatWeatherAge(time_t nowUtc, time_t fetchedAtUtc, char* buf, size_t len) {
    if (fetchedAtUtc <= 0 || nowUtc < fetchedAtUtc) {
        snprintf(buf, len, "Météo");
        return;
    }
    const long ageSec = static_cast<long>(nowUtc - fetchedAtUtc);
    if (ageSec < 3600) {
        struct tm tmF = {};
        localtime_r(&fetchedAtUtc, &tmF);
        snprintf(buf, len, "Météo : %02dh%02d", tmF.tm_hour, tmF.tm_min);
    } else {
        const long hours = ageSec / 3600;
        snprintf(buf, len, "Météo : il y a %ldh", hours);
    }
}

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

void drawDashedVLine(Gray4Canvas& c, int16_t x, int16_t y0, int16_t y1,
                    uint8_t color, int16_t dash = 4, int16_t gap = 4) {
    for (int16_t y = y0; y <= y1; y += (dash + gap)) {
        const int16_t endY = min<int16_t>(y1, y + dash - 1);
        c.drawFastVLine(x, y, endY - y + 1, color);
    }
}

void drawDashedHLine(Gray4Canvas& c, int16_t x0, int16_t x1, int16_t y,
                    uint8_t color, int16_t dash = 3, int16_t gap = 5) {
    for (int16_t x = x0; x <= x1; x += (dash + gap)) {
        const int16_t endX = min<int16_t>(x1, x + dash - 1);
        c.drawFastHLine(x, y, endX - x + 1, color);
    }
}

void drawHeaderBar(Gray4Canvas& c, const DashboardState& st) {
    constexpr int16_t H = 44;
    c.fillRect(0, 0, EPD_WIDTH, H, G_BLACK);

    // Left: Station & Location
    drawTextFR(c, 16, 29, &FreeSansBold12pt7b, G_WHITE, "LA BAULE");
    drawTextFR(c, 152, 28, &FreeSans9pt7b, G_LIGHT_GRAY, "Le Pouliguen");

    // Center: French date & current clock
    struct tm tmLoc = {};
    localtime_r(&st.nowUtc, &tmLoc);
    char dateTimeBuf[48];
    snprintf(dateTimeBuf, sizeof(dateTimeBuf), "%s %d %s  ·  %02dh%02d",
             kWeekdaysShort[tmLoc.tm_wday % 7],
             tmLoc.tm_mday,
             kMonthsShort[tmLoc.tm_mon % 12],
             tmLoc.tm_hour,
             tmLoc.tm_min);
    drawCenteredTextFR(c, 435, 29, &FreeSansBold12pt7b, G_WHITE, dateTimeBuf);

    // Right: Indoor SHT40 + Battery + Wi-Fi
    char indoorBuf[28];
    if (st.sensors.shtValid) {
        snprintf(indoorBuf, sizeof(indoorBuf), "Int. %.1f° · %d%%",
                 st.sensors.tempC, static_cast<int>(st.sensors.humidityPct + 0.5f));
    } else {
        snprintf(indoorBuf, sizeof(indoorBuf), "Int. --°");
    }
    drawRightTextFR(c, 706, 28, &FreeSans9pt7b, G_WHITE, indoorBuf);

    // Battery icon & low-battery alert badge
    ui::drawBatteryIcon(c, 718, 16, st.sensors.batteryPct, st.sensors.batteryLow,
                        G_WHITE, G_BLACK);
    if (st.sensors.batteryLow) {
        // Prominent recharge indicator under/beside battery
        c.fillRoundRect(710, 31, 64, 12, 3, G_WHITE);
        drawCenteredTextFR(c, 742, 40, nullptr, G_BLACK, "RECHARGER");
    } else {
        char batBuf[8];
        snprintf(batBuf, sizeof(batBuf), "%u%%", st.sensors.batteryPct);
        drawTextFR(c, 748, 27, nullptr, G_LIGHT_GRAY, batBuf);
    }

    // Wi-Fi status icon
    ui::drawWifiIcon(c, 782, 28, st.lastWifiOk, G_WHITE, G_DARK_GRAY);
}

void drawHeroTideStrip(Gray4Canvas& c, const DashboardState& st) {
    constexpr int16_t Y0 = 50;
    constexpr int16_t H  = 88;
    const TideSnapshot& ts = st.tides;

    // 1. Left Card: Current Tide State & Height (x=14..286, w=272)
    c.drawRoundRect(14, Y0, 272, H, 8, G_BLACK);
    if (ts.valid) {
        ui::drawTideArrow(c, 36, Y0 + 27, 22, ts.isRising);
        drawTextFR(c, 54, Y0 + 30, &FreeSansBold12pt7b, G_BLACK,
                   ts.isRising ? "MARÉE MONTANTE" : "MARÉE DESCEND.");

        char hBuf[24];
        snprintf(hBuf, sizeof(hBuf), "%.2f m", ts.currentHeightM);
        drawTextFR(c, 26, Y0 + 68, &FreeSansBold18pt7b, G_BLACK, hBuf);

        // Progress bar between previous & next extremum
        const int16_t barX = 148;
        const int16_t barY = Y0 + 54;
        const int16_t barW = 122;
        const int16_t barH = 12;
        c.drawRoundRect(barX, barY, barW, barH, 4, G_BLACK);
        const int16_t fillW = static_cast<int16_t>((barW - 4) * (ts.progressPct / 100.0f));
        if (fillW > 0) {
            c.fillRoundRect(barX + 2, barY + 2, fillW, barH - 4, 2, G_DARK_GRAY);
        }
        char pctBuf[16];
        snprintf(pctBuf, sizeof(pctBuf), "%d%% du flot", static_cast<int>(ts.progressPct + 0.5f));
        drawCenteredTextFR(c, barX + barW / 2, Y0 + 79, nullptr, G_DARK_GRAY, pctBuf);
    }

    // 2. Center Card: French Tidal Coefficients (x=296..456, w=160)
    const uint8_t coeffMain = ts.valid ? ts.currentCoeff : 0;
    const bool grandeMaree = (coeffMain >= 90);
    if (grandeMaree) {
        c.fillRoundRect(296, Y0, 160, H, 8, G_BLACK);
    } else {
        c.fillRoundRect(296, Y0, 160, H, 8, G_LIGHT_GRAY);
        c.drawRoundRect(296, Y0, 160, H, 8, G_BLACK);
    }
    const uint8_t cFg = grandeMaree ? G_WHITE : G_BLACK;
    const uint8_t cSub = grandeMaree ? G_LIGHT_GRAY : G_DARK_GRAY;

    drawCenteredTextFR(c, 376, Y0 + 21, &FreeSansBold9pt7b, cFg,
                       grandeMaree ? "GRANDE MARÉE" : "COEFFICIENT");
    char cBuf[8];
    snprintf(cBuf, sizeof(cBuf), "%u", coeffMain);
    drawCenteredTextFR(c, 376, Y0 + 57, &FreeSansBold18pt7b, cFg, cBuf);

    char amPmBuf[24];
    snprintf(amPmBuf, sizeof(amPmBuf), "Mat. %u · Soir %u",
             ts.days[1].amCoeff, ts.days[1].pmCoeff);
    drawCenteredTextFR(c, 376, Y0 + 79, nullptr, cSub, amPmBuf);

    // 3. Right Card: Next High & Low Water (x=466..786, w=320)
    c.drawRoundRect(466, Y0, 320, H, 8, G_BLACK);
    if (ts.valid) {
        char tBuf[12];
        char lineBuf[48];

        // Next Pleine Mer
        c.fillRoundRect(476, Y0 + 10, 44, 28, 5, G_BLACK);
        drawCenteredTextFR(c, 498, Y0 + 30, &FreeSansBold9pt7b, G_WHITE, "PM");
        if (ts.hasNextHigh) {
            formatFrenchHour(ts.nextHigh.localHour, tBuf, sizeof(tBuf));
            snprintf(lineBuf, sizeof(lineBuf), "%s  ·  %.2f m%s",
                     tBuf, ts.nextHigh.heightM,
                     ts.nextHighIsTomorrow ? " (dem.)" : "");
            drawTextFR(c, 530, Y0 + 31, &FreeSansBold12pt7b, G_BLACK, lineBuf);
        }

        c.drawFastHLine(476, Y0 + 44, 300, G_LIGHT_GRAY);

        // Next Basse Mer
        c.drawRoundRect(476, Y0 + 50, 44, 28, 5, G_BLACK);
        drawCenteredTextFR(c, 498, Y0 + 70, &FreeSansBold9pt7b, G_BLACK, "BM");
        if (ts.hasNextLow) {
            formatFrenchHour(ts.nextLow.localHour, tBuf, sizeof(tBuf));
            snprintf(lineBuf, sizeof(lineBuf), "%s  ·  %.2f m%s",
                     tBuf, ts.nextLow.heightM,
                     ts.nextLowIsTomorrow ? " (dem.)" : "");
            drawTextFR(c, 530, Y0 + 71, &FreeSansBold12pt7b, G_BLACK, lineBuf);
        }
    }
}

void drawTideCurve72h(Gray4Canvas& c, const DashboardState& st) {
    // 72h curve: -24h (Yesterday) -> 0h (Today 00h) -> +48h (End of Tomorrow)
    constexpr int16_t GX = 42;
    constexpr int16_t GY = 160;
    constexpr int16_t GW = 742;
    constexpr int16_t GH = 152;
    constexpr int16_t GB = GY + GH;

    const TideSnapshot& ts = st.tides;
    if (!ts.valid) return;

    // Frame & day headers above graph
    c.drawRect(GX, GY, GW, GH, G_DARK_GRAY);

    const float minM = floorf(ts.minHeightM * 2.0f) / 2.0f;
    const float maxM = ceilf(ts.maxHeightM * 2.0f) / 2.0f;
    const float spanM = fmaxf(1.0f, maxM - minM);

    auto heightToY = [&](float hM) -> int16_t {
        const float norm = (hM - minM) / spanM;
        const int16_t py = GB - 14 - static_cast<int16_t>(norm * (GH - 30));
        return constrain(py, static_cast<int16_t>(GY + 4), static_cast<int16_t>(GB - 4));
    };

    auto hourToX = [&](float relHourFromYesterday00) -> int16_t {
        // relHourFromYesterday00 in [0 .. 72]
        const float norm = relHourFromYesterday00 / 72.0f;
        return GX + static_cast<int16_t>(norm * GW + 0.5f);
    };

    // Horizontal meter gridlines
    for (int m = static_cast<int>(ceilf(minM)); m <= static_cast<int>(floorf(maxM)); m += 2) {
        const int16_t y = heightToY(static_cast<float>(m));
        drawDashedHLine(c, GX + 1, GX + GW - 2, y, G_LIGHT_GRAY, 3, 5);
        char mBuf[8];
        snprintf(mBuf, sizeof(mBuf), "%dm", m);
        drawRightTextFR(c, GX - 4, y + 3, nullptr, G_DARK_GRAY, mBuf);
    }

    // Now coordinate (relHour = 24 + nowLocalHour)
    const float nowRelH = 24.0f + ts.nowLocalHour;
    const int16_t nowX  = hourToX(nowRelH);

    // Shade water column under curve: light gray stipple for past, solid light gray for future
    const int totalSamples = 3 * TIDE_SAMPLES_PER_DAY; // 288 samples across 72h
    int16_t prevPx = -1;
    int16_t prevPy = -1;

    for (int s = 0; s < totalSamples; ++s) {
        const int dIdx = s / TIDE_SAMPLES_PER_DAY;
        const int sIdx = s % TIDE_SAMPLES_PER_DAY;
        const float relH = static_cast<float>(s) * (72.0f / totalSamples);
        const int16_t px = hourToX(relH);
        const int16_t py = heightToY(ts.days[dIdx].samples[sIdx]);

        if (prevPx >= 0 && px > prevPx) {
            for (int16_t ix = prevPx; ix < px; ++ix) {
                const float t = static_cast<float>(ix - prevPx) / static_cast<float>(px - prevPx);
                const int16_t iy = prevPy + static_cast<int16_t>((py - prevPy) * t);
                if (ix < nowX) {
                    // Past 24h: subtle stippled light gray fill
                    for (int16_t fy = iy + 2; fy < GB; fy += 2) {
                        if (((ix + fy) & 1) == 0) c.drawPixel(ix, fy, G_LIGHT_GRAY);
                    }
                } else {
                    // Future 48h: clean light gray water fill
                    if (iy + 2 < GB) {
                        c.drawFastVLine(ix, iy + 2, GB - (iy + 2), G_LIGHT_GRAY);
                    }
                }
            }
        }
        prevPx = px;
        prevPy = py;
    }

    // Vertical midnight separators & French day labels
    const int16_t midTodayX = hourToX(24.0f);
    const int16_t midTomX   = hourToX(48.0f);
    drawDashedVLine(c, midTodayX, GY, GB, G_DARK_GRAY, 4, 4);
    drawDashedVLine(c, midTomX,   GY, GB, G_DARK_GRAY, 4, 4);

    char lblYest[20], lblToday[24], lblTom[24];
    snprintf(lblYest, sizeof(lblYest), "Hier (%d)", ts.days[0].day);
    snprintf(lblToday, sizeof(lblToday), "Aujourd'hui (%d)", ts.days[1].day);
    snprintf(lblTom, sizeof(lblTom), "Demain (%s %d)",
             kWeekdaysShort[ts.days[2].weekday % 7], ts.days[2].day);

    drawCenteredTextFR(c, (GX + midTodayX) / 2, GY - 5, &FreeSans9pt7b, G_DARK_GRAY, lblYest);
    drawCenteredTextFR(c, (midTodayX + midTomX) / 2, GY - 5, &FreeSansBold9pt7b, G_BLACK, lblToday);
    drawCenteredTextFR(c, (midTomX + GX + GW) / 2, GY - 5, &FreeSans9pt7b, G_BLACK, lblTom);

    // Draw curve stroke (Dark Gray 2px for past, solid Black 3px for future)
    prevPx = -1;
    prevPy = -1;
    for (int s = 0; s < totalSamples; ++s) {
        const int dIdx = s / TIDE_SAMPLES_PER_DAY;
        const int sIdx = s % TIDE_SAMPLES_PER_DAY;
        const float relH = static_cast<float>(s) * (72.0f / totalSamples);
        const int16_t px = hourToX(relH);
        const int16_t py = heightToY(ts.days[dIdx].samples[sIdx]);

        if (prevPx >= 0) {
            const bool isPast = (px <= nowX);
            drawThickLine(c, prevPx, prevPy, px, py,
                          isPast ? G_DARK_GRAY : G_BLACK,
                          isPast ? 2 : 3);
        }
        prevPx = px;
        prevPy = py;
    }

    // Event annotations (PM & BM times + heights) across Today & Tomorrow (+ Yesterday peaks)
    for (int dIdx = 0; dIdx <= 2; ++dIdx) {
        const CompactTideDay& d = ts.days[dIdx];
        for (int e = 0; e < d.numEvents; ++e) {
            const float relH = static_cast<float>(dIdx) * 24.0f + d.events[e].localHour;
            const int16_t ex = hourToX(relH);
            const int16_t ey = heightToY(d.events[e].heightM);
            const bool isPast = (relH < nowRelH);

            c.fillCircle(ex, ey, 3, isPast ? G_DARK_GRAY : G_BLACK);

            // Show text labels cleanly for Today & Tomorrow (and latest Yesterday peak if space)
            if (dIdx == 0 && e < d.numEvents - 1) continue;

            char tBuf[8];
            formatFrenchHour(d.events[e].localHour, tBuf, sizeof(tBuf));
            char labelBuf[20];
            snprintf(labelBuf, sizeof(labelBuf), "%s", tBuf);
            char hLbl[12];
            snprintf(hLbl, sizeof(hLbl), "%.1fm", d.events[e].heightM);

            const int16_t clampedX = constrain(ex, static_cast<int16_t>(GX + 22),
                                               static_cast<int16_t>(GX + GW - 22));
            const uint8_t txtCol = isPast ? G_DARK_GRAY : G_BLACK;

            if (d.events[e].isHigh) {
                const int16_t ty = max<int16_t>(GY + 11, ey - 14);
                drawCenteredTextFR(c, clampedX, ty, nullptr, txtCol, labelBuf);
                drawCenteredTextFR(c, clampedX, ty + 9, nullptr, txtCol, hLbl);
            } else {
                const int16_t ty = min<int16_t>(GB - 13, ey + 9);
                drawCenteredTextFR(c, clampedX, ty, nullptr, txtCol, labelBuf);
                drawCenteredTextFR(c, clampedX, ty + 9, nullptr, txtCol, hLbl);
            }
        }
    }

    // "Now" vertical marker + concentric current level dot
    c.drawFastVLine(nowX, GY + 1, GH - 2, G_BLACK);
    const int16_t nowY = heightToY(ts.currentHeightM);
    c.fillCircle(nowX, nowY, 7, G_BLACK);
    c.fillCircle(nowX, nowY, 4, G_WHITE);
    c.fillCircle(nowX, nowY, 2, G_BLACK);
    c.fillRoundRect(nowX - 24, GY + 2, 48, 12, 3, G_BLACK);
    drawCenteredTextFR(c, nowX, GY + 11, nullptr, G_WHITE, "MAINT.");
}

void drawAstronomyCard(Gray4Canvas& c, int16_t x, int16_t y, int16_t w, int16_t h,
                       const AstronomyData& astro) {
    c.drawRoundRect(x, y, w, h, 8, G_BLACK);
    c.fillRoundRect(x + 2, y + 2, w - 4, 24, 6, G_LIGHT_GRAY);
    drawTextFR(c, x + 12, y + 19, &FreeSansBold9pt7b, G_BLACK, "SOLEIL & LUNE");

    // Sunrise / Sunset
    char srBuf[10] = "--h--";
    char ssBuf[10] = "--h--";
    if (astro.sunValid) {
        formatFrenchHour(astro.sunriseLocalH, srBuf, sizeof(srBuf));
        formatFrenchHour(astro.sunsetLocalH, ssBuf, sizeof(ssBuf));
    }

    ui::drawSunHorizonIcon(c, x + 24, y + 48, 18, true);
    drawTextFR(c, x + 40, y + 52, &FreeSansBold9pt7b, G_BLACK, srBuf);

    ui::drawSunHorizonIcon(c, x + 24, y + 78, 18, false);
    drawTextFR(c, x + 40, y + 82, &FreeSansBold9pt7b, G_BLACK, ssBuf);

    if (astro.sunValid) {
        int durH = static_cast<int>(astro.daylightH);
        int durM = static_cast<int>((astro.daylightH - durH) * 60.0f + 0.5f);
        if (durM >= 60) { durH++; durM = 0; }
        char durBuf[24];
        snprintf(durBuf, sizeof(durBuf), "Jour : %dh%02d", durH, durM);
        drawTextFR(c, x + 14, y + 114, &FreeSans9pt7b, G_DARK_GRAY, durBuf);
    }

    // Moon disc & French phase
    const int16_t moonCx = x + w - 46;
    const int16_t moonCy = y + 60;
    ui::drawMoonPhaseIcon(c, moonCx, moonCy, 22, astro.moonPhaseFrac);

    char illumBuf[16];
    snprintf(illumBuf, sizeof(illumBuf), "Lune %u%%", astro.moonIllumPct);
    drawCenteredTextFR(c, moonCx, y + 98, nullptr, G_DARK_GRAY, illumBuf);
    drawCenteredTextFR(c, moonCx, y + 116, nullptr, G_BLACK, astro.moonPhaseNameFR);
}

void drawWeatherCard(Gray4Canvas& c, int16_t x, int16_t y, int16_t w, int16_t h,
                     const DashboardState& st) {
    const WeatherCache& wc = st.weather;
    c.drawRoundRect(x, y, w, h, 8, G_BLACK);
    c.fillRoundRect(x + 2, y + 2, w - 4, 24, 6, G_LIGHT_GRAY);
    drawTextFR(c, x + 12, y + 19, &FreeSansBold9pt7b, G_BLACK, "MÉTÉO LA BAULE");

    char ageBuf[32];
    formatWeatherAge(st.nowUtc, wc.fetchedAtUtc, ageBuf, sizeof(ageBuf));
    drawRightTextFR(c, x + w - 12, y + 18, nullptr, G_DARK_GRAY, ageBuf);

    // Current Conditions (left half of weather card)
    ui::drawWeatherIcon(c, x + 44, y + 64, 54, wc.wmoCode);

    char tempBuf[16];
    snprintf(tempBuf, sizeof(tempBuf), "%.0f°", wc.tempC);
    drawTextFR(c, x + 84, y + 72, &FreeSansBold18pt7b, G_BLACK, tempBuf);

    char feelBuf[24];
    snprintf(feelBuf, sizeof(feelBuf), "Ress. %.0f°", wc.apparentTempC);
    drawTextFR(c, x + 86, y + 92, nullptr, G_DARK_GRAY, feelBuf);

    drawTextFR(c, x + 14, y + 109, &FreeSans9pt7b, G_BLACK, wmoToFrenchLabel(wc.wmoCode));

    char windBuf[40];
    snprintf(windBuf, sizeof(windBuf), "Vent %s %.0f km/h (raf. %.0f)",
             degToFrenchCompass(wc.windDirDeg), wc.windKmh, wc.windGustKmh);
    drawTextFR(c, x + 14, y + 127, nullptr, G_DARK_GRAY, windBuf);

    // Vertical divider before 3-day forecast
    const int16_t fcX = x + 224;
    c.drawFastVLine(fcX, y + 32, h - 40, G_LIGHT_GRAY);

    // 3 forecast columns: Tomorrow, J+2, J+3
    const int16_t colW = (w - 232) / 3;
    for (int d = 1; d <= 3; ++d) {
        const int16_t cx = fcX + 4 + (d - 1) * colW + colW / 2;
        if (d > 1) {
            c.drawFastVLine(fcX + 4 + (d - 1) * colW, y + 34, h - 44, G_LIGHT_GRAY);
        }

        // Day label from TideSnapshot weekday or fallback J+d
        char dayLbl[16];
        if (st.tides.valid && d + 1 < TIDE_DAYS_WINDOW) {
            snprintf(dayLbl, sizeof(dayLbl), "%s %d",
                     kWeekdaysShort[st.tides.days[d + 1].weekday % 7],
                     st.tides.days[d + 1].day);
        } else {
            snprintf(dayLbl, sizeof(dayLbl), "J+%d", d);
        }
        drawCenteredTextFR(c, cx, y + 43, &FreeSansBold9pt7b, G_BLACK, dayLbl);

        ui::drawWeatherIcon(c, cx, y + 68, 34, wc.days[d].wmoCode);

        char mmBuf[20];
        snprintf(mmBuf, sizeof(mmBuf), "%.0f° / %.0f°",
                 wc.days[d].tempMinC, wc.days[d].tempMaxC);
        drawCenteredTextFR(c, cx, y + 102, &FreeSans9pt7b, G_BLACK, mmBuf);

        char rainBuf[20];
        snprintf(rainBuf, sizeof(rainBuf), "Pluie %u%%", wc.days[d].precipProbPct);
        drawCenteredTextFR(c, cx, y + 120, nullptr, G_DARK_GRAY, rainBuf);
    }
}

void drawOfflineTideSummaryCard(Gray4Canvas& c, int16_t x, int16_t y, int16_t w, int16_t h,
                                const TideSnapshot& ts) {
    // Graceful degradation when Wi-Fi/weather is absent or >24h old:
    // clean full-width table of Today + Tomorrow's tides (zero error messages!)
    c.drawRoundRect(x, y, w, h, 8, G_BLACK);
    c.fillRoundRect(x + 2, y + 2, w - 4, 24, 6, G_LIGHT_GRAY);
    drawTextFR(c, x + 12, y + 19, &FreeSansBold9pt7b, G_BLACK,
               "HORAIRES DES MARÉES (AUJOURD'HUI & DEMAIN)");

    for (int row = 0; row < 2; ++row) {
        const CompactTideDay& d = ts.days[row + 1];
        const int16_t ry = y + 44 + row * 46;
        if (row == 1) {
            c.drawFastHLine(x + 12, ry - 18, w - 24, G_LIGHT_GRAY);
        }

        char dayHdr[24];
        snprintf(dayHdr, sizeof(dayHdr), "%s %d  (C. %u/%u)",
                 (row == 0) ? "Auj." : "Dem.", d.day, d.amCoeff, d.pmCoeff);
        drawTextFR(c, x + 14, ry + 4, &FreeSansBold9pt7b, G_BLACK, dayHdr);

        char evLine[96] = "";
        size_t pos = 0;
        for (int e = 0; e < d.numEvents; ++e) {
            char tb[8];
            formatFrenchHour(d.events[e].localHour, tb, sizeof(tb));
            const int n = snprintf(evLine + pos, sizeof(evLine) - pos, "%s%s %s (%.1fm)",
                                   (e > 0) ? "  ·  " : "",
                                   d.events[e].isHigh ? "PM" : "BM",
                                   tb, d.events[e].heightM);
            if (n > 0) pos += static_cast<size_t>(n);
        }
        drawTextFR(c, x + 14, ry + 24, &FreeSans9pt7b, G_DARK_GRAY, evLine);
    }
}

void renderViewDashboard48h(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    drawHeaderBar(c, st);
    drawHeroTideStrip(c, st);
    drawTideCurve72h(c, st);

    // Bottom info row (y=334..472, h=138)
    const bool weatherFresh = st.weather.valid &&
                              st.weather.fetchedAtUtc > 0 &&
                              st.nowUtc >= st.weather.fetchedAtUtc &&
                              (st.nowUtc - st.weather.fetchedAtUtc) <= WEATHER_MAX_AGE_SEC;

    if (weatherFresh) {
        drawAstronomyCard(c, 14, 334, 248, 138, st.astro);
        drawWeatherCard(c, 272, 334, 514, 138, st);
    } else {
        drawAstronomyCard(c, 14, 334, 278, 138, st.astro);
        drawOfflineTideSummaryCard(c, 302, 334, 484, 138, st.tides);
    }
}

void renderViewMultidayTides(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    drawHeaderBar(c, st);

    // Title & table header
    drawTextFR(c, 16, 74, &FreeSansBold12pt7b, G_BLACK,
               "PRÉVISIONS DES MARÉES SUR 5 JOURS");
    drawRightTextFR(c, 784, 74, &FreeSans9pt7b, G_DARK_GRAY,
                    "Station : Le Pouliguen (Baie de La Baule)");

    constexpr int16_t TX = 16;
    constexpr int16_t TY = 88;
    constexpr int16_t TW = 768;
    constexpr int16_t HDR_H = 30;
    constexpr int16_t ROW_H = 54;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 12,  TY + 20, &FreeSansBold9pt7b, G_WHITE, "Date");
    drawCenteredTextFR(c, TX + 190, TY + 20, &FreeSansBold9pt7b, G_WHITE, "Coeff.");
    drawCenteredTextFR(c, TX + 305, TY + 20, &FreeSansBold9pt7b, G_WHITE, "Marée 1");
    drawCenteredTextFR(c, TX + 435, TY + 20, &FreeSansBold9pt7b, G_WHITE, "Marée 2");
    drawCenteredTextFR(c, TX + 565, TY + 20, &FreeSansBold9pt7b, G_WHITE, "Marée 3");
    drawCenteredTextFR(c, TX + 695, TY + 20, &FreeSansBold9pt7b, G_WHITE, "Marée 4");

    for (int dIdx = 0; dIdx < TIDE_DAYS_WINDOW; ++dIdx) {
        const CompactTideDay& d = st.tides.days[dIdx];
        const int16_t ry = TY + HDR_H + dIdx * ROW_H;
        const bool isToday = (dIdx == 1);
        const bool isPast  = (dIdx == 0);

        if (isToday) {
            c.fillRect(TX, ry + 1, TW, ROW_H - 2, G_LIGHT_GRAY);
            c.fillRect(TX, ry + 1, 5, ROW_H - 2, G_BLACK);
        }
        c.drawFastHLine(TX, ry + ROW_H, TW, G_DARK_GRAY);

        const uint8_t fg = isPast ? G_DARK_GRAY : G_BLACK;
        char dateBuf[24];
        if (isToday) {
            snprintf(dateBuf, sizeof(dateBuf), "Aujourd'hui %d", d.day);
        } else if (isPast) {
            snprintf(dateBuf, sizeof(dateBuf), "Hier (%d %s)", d.day,
                     kMonthsShort[(d.month - 1) % 12]);
        } else {
            snprintf(dateBuf, sizeof(dateBuf), "%s %d %s",
                     kWeekdaysFull[d.weekday % 7], d.day,
                     kMonthsShort[(d.month - 1) % 12]);
        }
        drawTextFR(c, TX + 14, ry + 32,
                   isToday ? &FreeSansBold9pt7b : &FreeSans9pt7b, fg, dateBuf);

        char coeffBuf[16];
        snprintf(coeffBuf, sizeof(coeffBuf), "%u / %u", d.amCoeff, d.pmCoeff);
        drawCenteredTextFR(c, TX + 190, ry + 32, &FreeSansBold12pt7b, fg, coeffBuf);

        static const int16_t colCx[4] = { 305, 435, 565, 695 };
        for (int e = 0; e < 4; ++e) {
            if (e < d.numEvents) {
                char tb[8], line1[20], line2[12];
                formatFrenchHour(d.events[e].localHour, tb, sizeof(tb));
                snprintf(line1, sizeof(line1), "%s %s",
                         d.events[e].isHigh ? "PM" : "BM", tb);
                snprintf(line2, sizeof(line2), "%.2f m", d.events[e].heightM);
                drawCenteredTextFR(c, TX + colCx[e], ry + 23, &FreeSansBold9pt7b, fg, line1);
                drawCenteredTextFR(c, TX + colCx[e], ry + 42, &FreeSans9pt7b,
                                   isPast ? G_DARK_GRAY : G_DARK_GRAY, line2);
            } else {
                drawCenteredTextFR(c, TX + colCx[e], ry + 32, &FreeSans9pt7b, G_DARK_GRAY, "—");
            }
        }
    }

    // Bottom astronomy & button legend strip
    const int16_t footY = 404;
    c.drawRoundRect(16, footY, 768, 36, 6, G_BLACK);
    char astroBuf[96] = "Soleil & Lune";
    if (st.astro.sunValid) {
        char sr[10], ss[10];
        formatFrenchHour(st.astro.sunriseLocalH, sr, sizeof(sr));
        formatFrenchHour(st.astro.sunsetLocalH, ss, sizeof(ss));
        snprintf(astroBuf, sizeof(astroBuf),
                 "Soleil : %s -> %s   ·   %s (%u%%)",
                 sr, ss, st.astro.moonPhaseNameFR, st.astro.moonIllumPct);
    }
    drawTextFR(c, 32, footY + 24, &FreeSans9pt7b, G_BLACK, astroBuf);
    ui::drawMoonPhaseIcon(c, 756, footY + 18, 12, st.astro.moonPhaseFrac);

    drawCenteredTextFR(c, EPD_WIDTH / 2, 464, &FreeSans9pt7b, G_DARK_GRAY,
                       "[1] Actualiser Météo/Heure   ·   [2] Vue Graphique 72h   ·   [3] Configurer Wi-Fi");
}

} // namespace

void renderDashboard(EpdGray4& epd, const DashboardState& state) {
    if (state.activeView == VIEW_MULTIDAY_TIDES) {
        renderViewMultidayTides(epd, state);
    } else {
        renderViewDashboard48h(epd, state);
    }
}
