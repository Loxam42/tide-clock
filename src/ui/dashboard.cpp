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

void drawDashedHLine(Gray4Canvas& c, int16_t x0, int16_t x1, int16_t y,
                     uint8_t color, int16_t dash = 3, int16_t gap = 5) {
    for (int16_t x = x0; x <= x1; x += (dash + gap)) {
        const int16_t endX = min<int16_t>(x1, x + dash - 1);
        c.drawFastHLine(x, y, endX - x + 1, color);
    }
}

void drawCenteredWrappedSmall(Gray4Canvas& c, int16_t cx, int16_t y1, int16_t lineStep,
                              int16_t maxWidthPx, uint8_t color, const char* text) {
    if (!text || text[0] == '\0') return;
    if (measureTextFR(nullptr, text) <= maxWidthPx) {
        drawCenteredTextFR(c, cx, y1 + lineStep / 2, nullptr, color, text);
        return;
    }

    char line1[128] = {};
    char line2[128] = {};
    size_t splitPos = 0;
    size_t i = 0;
    const size_t len = strlen(text);
    while (i < len && i + 1 < sizeof(line1)) {
        line1[i] = text[i];
        line1[i + 1] = '\0';
        // Only test width at complete UTF-8 codepoint boundaries
        const bool nextIsCont = (i + 1 < len) && ((static_cast<uint8_t>(text[i + 1]) & 0xC0) == 0x80);
        if (!nextIsCont) {
            if (measureTextFR(nullptr, line1) > maxWidthPx) {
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
        // Hard split at previous codepoint boundary if a single token exceeds maxWidthPx
        while (i > 0 && ((static_cast<uint8_t>(text[i]) & 0xC0) == 0x80)) {
            --i;
        }
        splitPos = i;
    }

    const size_t l1Len = min<size_t>(splitPos, sizeof(line1) - 1);
    memcpy(line1, text, l1Len);
    line1[l1Len] = '\0';
    while (l1Len > 0 && line1[strlen(line1) - 1] == ' ') {
        line1[strlen(line1) - 1] = '\0';
    }

    const char* rest = text + splitPos;
    while (*rest == ' ') ++rest;
    strncpy(line2, rest, sizeof(line2) - 1);
    line2[sizeof(line2) - 1] = '\0';

    // Trim trailing characters with "..." only if line2 still exceeds maxWidthPx
    if (measureTextFR(nullptr, line2) > maxWidthPx) {
        size_t l2Len = strlen(line2);
        while (l2Len > 4) {
            --l2Len;
            while (l2Len > 4 && ((static_cast<uint8_t>(line2[l2Len]) & 0xC0) == 0x80)) {
                --l2Len;
            }
            char tmp[128];
            memcpy(tmp, line2, l2Len);
            strcpy(tmp + l2Len, "...");
            if (measureTextFR(nullptr, tmp) <= maxWidthPx) {
                strcpy(line2, tmp);
                break;
            }
        }
    }

    drawCenteredTextFR(c, cx, y1, nullptr, color, line1);
    if (line2[0] != '\0') {
        drawCenteredTextFR(c, cx, y1 + lineStep, nullptr, color, line2);
    }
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

    // Left: Location + French Date (NO digital clock!)
    struct tm tmLoc = {};
    localtime_r(&st.nowUtc, &tmLoc);
    char locDateBuf[40];
    snprintf(locDateBuf, sizeof(locDateBuf), "LA BAULE · %s %d %s",
             kWeekdaysShort[tmLoc.tm_wday % 7],
             tmLoc.tm_mday,
             kMonthsShort[tmLoc.tm_mon % 12]);
    drawTextFR(c, 14, 27, &FreeSansBold12pt7b, G_WHITE, locDateBuf);

    const int16_t dateEndX = 14 + measureTextFR(&FreeSansBold12pt7b, locDateBuf);
    int16_t nextX = max<int16_t>(300, dateEndX + 10);

    // Center-Left: Sunrise - Sunset (dynamically placed to guarantee zero overlap)
    if (st.astro.sunValid) {
        char sr[8], ss[8], sunBuf[24];
        formatFrenchHour(st.astro.sunriseLocalH, sr, sizeof(sr));
        formatFrenchHour(st.astro.sunsetLocalH, ss, sizeof(ss));
        snprintf(sunBuf, sizeof(sunBuf), "%s-%s", sr, ss);
        c.drawFastHLine(nextX, 24, 14, G_WHITE);
        c.fillCircle(nextX + 7, 22, 4, G_LIGHT_GRAY);
        drawTextFR(c, nextX + 18, 27, &FreeSans9pt7b, G_WHITE, sunBuf);
        nextX = nextX + 18 + measureTextFR(&FreeSans9pt7b, sunBuf) + 14;
    }

    // Center-Right: Indoor Temperature labeled "Maison" with °C (NO humidity)
    char houseBuf[24];
    if (st.sensors.shtValid) {
        snprintf(houseBuf, sizeof(houseBuf), "Maison %.1f°C", st.sensors.tempC);
    } else {
        snprintf(houseBuf, sizeof(houseBuf), "Maison --°C");
    }
    const int16_t houseX = max<int16_t>(448, nextX);
    drawTextFR(c, houseX, 27, &FreeSansBold9pt7b, G_WHITE, houseBuf);

    // Wi-Fi icon shown ONLY when disconnected
    if (!st.lastWifiOk) {
        const int16_t wifiX = st.sensors.batteryLow ? 568 : 596;
        ui::drawWifiIcon(c, wifiX, 27, false, G_WHITE, G_LIGHT_GRAY);
    }

    // Battery icon shown ONLY when it is time to recharge (< 3.55V)
    if (st.sensors.batteryLow) {
        ui::drawBatteryIcon(c, 580, 15, st.sensors.batteryPct, true, G_WHITE, G_BLACK);
        c.fillRoundRect(574, 29, 64, 12, 3, G_WHITE);
        drawCenteredTextFR(c, 606, 38, nullptr, G_BLACK, "RECHARGER");
    }

    drawRightTextFR(c, 786, 26, &FreeSans9pt7b, G_LIGHT_GRAY, BRAND_NAME);
}

void drawTodayCurveAndHourlyBar(Gray4Canvas& c, const DashboardState& st, bool weatherFresh) {
    const TideSnapshot& ts = st.tides;
    if (!ts.valid) return;

    const bool hasHourlyBar = weatherFresh && st.weather.hourlyValid;

    // Left column bounds: x=14..446 (w=432)
    constexpr int16_t GX = 36;
    constexpr int16_t GY = 52;
    constexpr int16_t GW = 408;
    const int16_t plotBot = hasHourlyBar ? 250 : 298;
    const int16_t plotTop = GY + 22;
    const int16_t plotH   = plotBot - plotTop;

    const float minM  = floorf(ts.minHeightM * 2.0f) / 2.0f;
    const float maxM  = ceilf(ts.maxHeightM * 2.0f) / 2.0f;
    const float spanM = fmaxf(1.0f, maxM - minM);

    auto heightToY = [&](float hM) -> int16_t {
        const float norm = (hM - minM) / spanM;
        const int16_t py = plotBot - 12 - static_cast<int16_t>(norm * (plotH - 28));
        return constrain(py, static_cast<int16_t>(plotTop + 4), static_cast<int16_t>(plotBot - 4));
    };

    auto hourToX = [&](float hr) -> int16_t {
        return GX + static_cast<int16_t>((hr / 24.0f) * GW + 0.5f);
    };

    // Frame
    c.drawRect(GX, plotTop, GW, plotH, G_DARK_GRAY);

    // Night shading before sunrise & after sunset
    if (st.astro.sunValid) {
        const int16_t srX = hourToX(st.astro.sunriseLocalH);
        const int16_t ssX = hourToX(st.astro.sunsetLocalH);
        for (int16_t y = plotTop + 2; y < plotBot - 1; y += 3) {
            for (int16_t x = GX + 2; x < srX; x += 3) c.drawPixel(x, y, G_LIGHT_GRAY);
            for (int16_t x = ssX; x < GX + GW - 1; x += 3) c.drawPixel(x, y, G_LIGHT_GRAY);
        }
    }

    // Meter gridlines (every 2m)
    for (int m = static_cast<int>(ceilf(minM)); m <= static_cast<int>(floorf(maxM)); m += 2) {
        const int16_t y = heightToY(static_cast<float>(m));
        drawDashedHLine(c, GX + 1, GX + GW - 2, y, G_LIGHT_GRAY, 3, 5);
        char mBuf[8];
        snprintf(mBuf, sizeof(mBuf), "%dm", m);
        drawRightTextFR(c, GX - 3, y + 3, nullptr, G_DARK_GRAY, mBuf);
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

    // Extrema annotations directly on curve
    const CompactTideDayMeta& today = ts.days[0];
    for (int e = 0; e < today.numEvents; ++e) {
        const CompactTideEvent& ev = today.events[e];
        const int16_t ex = hourToX(ev.localHour);
        const int16_t ey = heightToY(ev.heightM);
        const int16_t cx = constrain(ex, static_cast<int16_t>(GX + 26),
                                     static_cast<int16_t>(GX + GW - 26));
        c.fillCircle(ex, ey, 3, G_BLACK);

        char tBuf[8], hBuf[10];
        formatFrenchHour(ev.localHour, tBuf, sizeof(tBuf));
        snprintf(hBuf, sizeof(hBuf), "%.1fm", ev.heightM);

        if (ev.isHigh) {
            const int16_t ty = max<int16_t>(plotTop + 3, ey - 22);
            drawCenteredTextFR(c, cx, ty, nullptr, G_BLACK, tBuf);
            drawCenteredTextFR(c, cx, ty + 9, nullptr, G_DARK_GRAY, hBuf);
        } else {
            const int16_t ty = min<int16_t>(plotBot - 19, ey + 6);
            drawCenteredTextFR(c, cx, ty, nullptr, G_BLACK, tBuf);
            drawCenteredTextFR(c, cx, ty + 9, nullptr, G_DARK_GRAY, hBuf);
        }
    }

    // Top status strip above plotTop (y=52..70): State + Height + Highlighted Day Coefficient
    ui::drawTideArrow(c, GX + 8, GY + 8, 12, ts.isRising);
    char hdrStat[48];
    snprintf(hdrStat, sizeof(hdrStat), "%s · %.1fm",
             ts.isRising ? "Montante" : "Descendante", ts.currentHeightM);
    drawTextFR(c, GX + 20, GY + 13, &FreeSansBold9pt7b, G_BLACK, hdrStat);

    c.fillRoundRect(GX + GW - 88, GY - 1, 88, 19, 4, G_BLACK);
    char coeffBadge[16];
    snprintf(coeffBadge, sizeof(coeffBadge), "COEFF %u", ts.currentCoeff);
    drawCenteredTextFR(c, GX + GW - 44, GY + 13, &FreeSansBold9pt7b, G_WHITE, coeffBadge);

    // Live vertical progression line (no digital clock needed)
    const int16_t nowX = hourToX(ts.nowLocalHour);
    const int16_t nowY = heightToY(ts.currentHeightM);
    c.drawFastVLine(nowX, plotTop + 1, plotH - 2, G_BLACK);
    c.fillCircle(nowX, nowY, 6, G_BLACK);
    c.fillCircle(nowX, nowY, 3, G_WHITE);
    c.fillCircle(nowX, nowY, 1, G_BLACK);

    // Hour ticks along bottom of sinusoid (00h..24h every 3h)
    for (int hr = 0; hr <= 24; hr += 3) {
        const int16_t tx = hourToX(static_cast<float>(hr));
        c.drawFastVLine(tx, plotBot, 3, G_BLACK);
        char hLbl[6];
        snprintf(hLbl, sizeof(hLbl), "%02dh", hr % 24);
        if (hr == 0) {
            drawTextFR(c, tx, plotBot + 5, nullptr, G_DARK_GRAY, hLbl);
        } else if (hr == 24) {
            drawRightTextFR(c, tx, plotBot + 5, nullptr, G_DARK_GRAY, "00h");
        } else {
            drawCenteredTextFR(c, tx, plotBot + 5, nullptr, G_DARK_GRAY, hLbl);
        }
    }

    // Hourly weather bar BELOW the sinusoid (icon + temperature with just °, no C)
    if (hasHourlyBar) {
        const int16_t wy = plotBot + 16; // y=266..314
        c.fillRoundRect(GX, wy, GW, 48, 5, G_LIGHT_GRAY);
        for (int hr = 3; hr <= 21; hr += 3) {
            const int16_t cx = hourToX(static_cast<float>(hr));
            ui::drawWeatherIcon(c, cx, wy + 15, 18, st.weather.hourlyWmo[hr]);
            char tStr[8];
            snprintf(tStr, sizeof(tStr), "%d°", static_cast<int>(st.weather.hourlyTempC[hr]));
            drawCenteredTextFR(c, cx, wy + 39, &FreeSansBold9pt7b, G_BLACK, tStr);
        }
    }
}

void drawWeatherAndSeaCard(Gray4Canvas& c, const DashboardState& st, bool weatherFresh) {
    constexpr int16_t X = 14;
    constexpr int16_t Y = 324;
    constexpr int16_t W = 432;
    constexpr int16_t H = 144;

    c.drawRoundRect(X, Y, W, H, 8, G_BLACK);
    c.fillRoundRect(X + 2, Y + 2, W - 4, 24, 6, G_LIGHT_GRAY);

    if (weatherFresh) {
        drawTextFR(c, X + 12, Y + 19, &FreeSansBold9pt7b, G_BLACK, "MÉTÉO & MER");

        // Age indicator only if older than 2 hours (kept subtle)
        const long ageH = static_cast<long>((st.nowUtc - st.weather.fetchedAtUtc) / 3600);
        if (ageH >= 2) {
            char ageBuf[24];
            snprintf(ageBuf, sizeof(ageBuf), "il y a %ldh", ageH);
            drawRightTextFR(c, X + W - 12, Y + 18, nullptr, G_DARK_GRAY, ageBuf);
        }

        // Left half: Current Air (°C), WMO label, Wind icon + speed (no direction), Mer + Houle
        ui::drawWeatherIcon(c, X + 32, Y + 56, 36, st.weather.wmoCode);
        char airBuf[16];
        snprintf(airBuf, sizeof(airBuf), "%.0f°C", st.weather.tempC);
        drawTextFR(c, X + 58, Y + 64, &FreeSansBold18pt7b, G_BLACK, airBuf);

        drawTextFR(c, X + 14, Y + 83, &FreeSans9pt7b, G_BLACK,
                   wmoToFrenchLabel(st.weather.wmoCode));

        // Wind icon + speed (no compass direction)
        ui::drawWindIcon(c, X + 14, Y + 92, 14, G_BLACK);
        char windBuf[28];
        snprintf(windBuf, sizeof(windBuf), "%.0f km/h (raf. %.0f)",
                 st.weather.windKmh, st.weather.windGustKmh);
        drawTextFR(c, X + 34, Y + 96, nullptr, G_DARK_GRAY, windBuf);

        // Sea Water Temp (°C) + Swell (Houle) pill
        c.fillRoundRect(X + 12, Y + 114, 198, 22, 5, G_BLACK);
        char marineBuf[36];
        if (st.weather.marineValid) {
            snprintf(marineBuf, sizeof(marineBuf), "Mer %.0f°C · Houle %.1fm",
                     st.weather.seaTempC, st.weather.waveHeightM);
        } else {
            snprintf(marineBuf, sizeof(marineBuf), "Mer --°C · Houle --m");
        }
        drawCenteredTextFR(c, X + 111, Y + 129, &FreeSansBold9pt7b, G_WHITE, marineBuf);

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
            drawCenteredTextFR(c, cx, Y + 46, &FreeSansBold9pt7b, G_BLACK, dayLbl);

            ui::drawWeatherIcon(c, cx, Y + 72, 24, st.weather.days[d].wmoCode);

            char maxStr[12], minStr[12];
            snprintf(maxStr, sizeof(maxStr), "%.0f°C", st.weather.days[d].tempMaxC);
            snprintf(minStr, sizeof(minStr), "%.0f°C", st.weather.days[d].tempMinC);
            drawCenteredTextFR(c, cx, Y + 106, &FreeSansBold9pt7b, G_BLACK, maxStr);
            drawCenteredTextFR(c, cx, Y + 124, &FreeSans9pt7b, G_DARK_GRAY, minStr);
        }
    } else {
        // Graceful offline alternative: 4-day Coefficient numbers WITHOUT bar chart
        drawTextFR(c, X + 12, Y + 19, &FreeSansBold9pt7b, G_BLACK,
                   "COEFFICIENTS À VENIR (HORS-LIGNE)");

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
            drawCenteredTextFR(c, cx, Y + 46, &FreeSansBold9pt7b, G_DARK_GRAY, dLbl);

            const bool highCoeff = (cMax >= COQUES_MIN_GOOD_COEFF);
            c.fillRoundRect(cx - 30, Y + 58, 60, 38, 6, highCoeff ? G_BLACK : G_LIGHT_GRAY);
            char cStr[8];
            snprintf(cStr, sizeof(cStr), "%u", cMax);
            drawCenteredTextFR(c, cx, Y + 86, &FreeSansBold18pt7b,
                               highCoeff ? G_WHITE : G_BLACK, cStr);

            // Show main low tide hour beneath coefficient for offline planning
            float bestBmH = -1.0f;
            float minBmM  = 99.0f;
            for (int e = 0; e < d.numEvents; ++e) {
                if (!d.events[e].isHigh && d.events[e].heightM < minBmM) {
                    minBmM  = d.events[e].heightM;
                    bestBmH = d.events[e].localHour;
                }
            }
            if (bestBmH >= 0.0f) {
                char bmStr[8], bmLbl[16];
                formatFrenchHour(bestBmH, bmStr, sizeof(bmStr));
                snprintf(bmLbl, sizeof(bmLbl), "BM %s", bmStr);
                drawCenteredTextFR(c, cx, Y + 122, &FreeSans9pt7b, G_DARK_GRAY, bmLbl);
            }
        }
    }
}

void drawCoquesColumn(Gray4Canvas& c, const DashboardState& st, bool weatherFresh) {
    constexpr int16_t X = 458;
    constexpr int16_t Y = 50;
    constexpr int16_t W = 328;
    constexpr int16_t H = 418;

    c.drawRoundRect(X, Y, W, H, 10, G_BLACK);
    c.fillRoundRect(X + 2, Y + 2, W - 4, 30, 8, G_BLACK);
    drawCenteredTextFR(c, X + W / 2, Y + 23, &FreeSansBold12pt7b, G_WHITE,
                       "LA PÊCHE AUX COQUES");

    // Determine active safety/sanitary alerts (hide completely if OK — NO "RAS"!)
    const bool arsClosed = (st.weather.arsLevel == 2);
    const bool arsWarn   = (st.weather.arsLevel == 1);
    const bool rainAlert = weatherFresh && st.weather.rainAlert48h;
    const bool windAlert = weatherFresh && (st.weather.windGustKmh >= COQUES_WIND_GUST_ALERT_KMH);
    const bool waveAlert = weatherFresh && st.weather.marineValid &&
                           (st.weather.waveHeightM >= COQUES_WAVE_ALERT_M);
    const bool hasAlert  = arsClosed || arsWarn || rainAlert || windAlert || waveAlert;

    int16_t curY = Y + 40;
    if (hasAlert) {
        const uint8_t boxCol = arsClosed ? G_BLACK : G_DARK_GRAY;
        c.fillRoundRect(X + 10, curY, W - 20, 56, 6, boxCol);

        const char* title = "PRUDENCE PÊCHE";
        char detail[128] = {};
        if (arsClosed) {
            title = "PÊCHE INTERDITE";
            snprintf(detail, sizeof(detail), "%s",
                     (st.weather.arsDetail[0] != '\0')
                         ? st.weather.arsDetail
                         : "Arrêté préfectoral / sanitaire en cours");
        } else if (rainAlert && arsWarn) {
            title = "PÊCHE DÉCONSEILLÉE";
            snprintf(detail, sizeof(detail), "Pluie <48h (%.0fmm) · %s",
                     st.weather.rainPast48hMm,
                     (st.weather.arsDetail[0] != '\0') ? st.weather.arsDetail : "ARS déconseillé");
        } else if (rainAlert) {
            title = "PÊCHE DÉCONSEILLÉE";
            snprintf(detail, sizeof(detail),
                     "Fortes pluies <48h (%.0f mm) · risque bactério",
                     st.weather.rainPast48hMm);
        } else if (arsWarn) {
            title = "PÊCHE DÉCONSEILLÉE";
            snprintf(detail, sizeof(detail), "%s",
                     (st.weather.arsDetail[0] != '\0')
                         ? st.weather.arsDetail
                         : "Qualité sanitaire moyenne (ARS)");
        } else if (windAlert) {
            title = "PRUDENCE : VENT FORT";
            snprintf(detail, sizeof(detail), "Rafales à %.0f km/h sur la plage",
                     st.weather.windGustKmh);
        } else if (waveAlert) {
            title = "PRUDENCE : FORTE HOULE";
            snprintf(detail, sizeof(detail), "Houle de %.1f m au bord de l'eau",
                     st.weather.waveHeightM);
        }

        drawCenteredTextFR(c, X + W / 2, curY + 18, &FreeSansBold9pt7b, G_WHITE, title);
        drawCenteredWrappedSmall(c, X + W / 2, curY + 31, 11, W - 32, G_WHITE, detail);
        curY += 62;
    }

    const CoquesPlan& plan = st.tides.coques;
    if (plan.count == 0) {
        drawCenteredTextFR(c, X + W / 2, curY + 50, &FreeSansBold9pt7b, G_BLACK,
                           "Aucun créneau optimal");
        drawCenteredTextFR(c, X + W / 2, curY + 74, &FreeSans9pt7b, G_DARK_GRAY,
                           "Les coques font la grasse mat'");
    } else {
        const int maxVisible = hasAlert ? 4 : 5;
        const int showCount  = min<int>(plan.count, maxVisible);
        const int availH     = (Y + H - 12) - curY;
        const int rowH       = constrain(availH / max(1, showCount), 50, 72);

        for (int i = 0; i < showCount; ++i) {
            const CoquesSlot& sl = plan.slots[i];
            const int16_t ry     = curY + i * rowH;
            const int16_t cardH  = rowH - 6;

            char depStr[8], bmStr[8], leftTxt[32], rightTxt[24], subTxt[56];
            formatFrenchHour(sl.depHour, depStr, sizeof(depStr));
            formatFrenchHour(sl.bmHour, bmStr, sizeof(bmStr));

            if (sl.dayIdx == 0) {
                snprintf(leftTxt, sizeof(leftTxt), "Auj. · C.%u", sl.coeff);
            } else if (sl.dayIdx == 1) {
                snprintf(leftTxt, sizeof(leftTxt), "Dem. · C.%u", sl.coeff);
            } else {
                snprintf(leftTxt, sizeof(leftTxt), "%s %d · C.%u",
                         kWeekdaysShort[sl.weekday % 7], sl.day, sl.coeff);
            }
            snprintf(rightTxt, sizeof(rightTxt), "Dép. %s", depStr);

            if (sl.isBest) {
                const char* quip = (sl.coeff >= 90)
                                       ? "Sors le râteau, elles tremblent !"
                                       : (sl.coeff >= COQUES_MIN_GOOD_COEFF
                                              ? "Top semaine ! En avant"
                                              : "Morte-eau... petites coques");
                snprintf(subTxt, sizeof(subTxt), "BM %s (%.1fm) · %s", bmStr, sl.bmHeightM, quip);

                // White card + crisp 2px black border + black 5-pointed star (NOT black filled)
                c.fillRoundRect(X + 10, ry, W - 20, cardH, 6, G_WHITE);
                c.drawRoundRect(X + 10, ry, W - 20, cardH, 6, G_BLACK);
                c.drawRoundRect(X + 11, ry + 1, W - 22, cardH - 2, 5, G_BLACK);
                ui::drawStarIcon(c, X + 28, ry + 17, 7, G_BLACK);
                drawTextFR(c, X + 42, ry + 22, &FreeSansBold9pt7b, G_BLACK, leftTxt);
                drawRightTextFR(c, X + W - 20, ry + 22, &FreeSansBold9pt7b, G_BLACK, rightTxt);
                drawTextFR(c, X + 20, ry + cardH - 11, nullptr, G_DARK_GRAY, subTxt);
            } else {
                snprintf(subTxt, sizeof(subTxt), "BM %s (%.1fm)", bmStr, sl.bmHeightM);
                c.fillRoundRect(X + 10, ry, W - 20, cardH, 6, G_WHITE);
                c.drawRoundRect(X + 10, ry, W - 20, cardH, 6, G_DARK_GRAY);
                drawTextFR(c, X + 20, ry + 22, &FreeSansBold9pt7b, G_BLACK, leftTxt);
                drawRightTextFR(c, X + W - 20, ry + 22, &FreeSansBold9pt7b, G_BLACK, rightTxt);
                drawTextFR(c, X + 20, ry + cardH - 11, nullptr, G_DARK_GRAY, subTxt);
            }
        }
    }
}

void renderViewDashboardMain(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    const bool weatherFresh = isWeatherFresh(st);
    drawHeaderBar(c, st);
    drawTodayCurveAndHourlyBar(c, st, weatherFresh);
    drawWeatherAndSeaCard(c, st, weatherFresh);
    drawCoquesColumn(c, st, weatherFresh);
}

void renderViewMultidayTides(EpdGray4& epd, const DashboardState& st) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    drawHeaderBar(c, st);

    drawTextFR(c, 16, 70, &FreeSansBold12pt7b, G_BLACK,
               "MARÉES DES 5 PROCHAINS JOURS");
    drawRightTextFR(c, 784, 70, &FreeSans9pt7b, G_DARK_GRAY,
                    "Station : Le Pouliguen (Baie de La Baule)");

    constexpr int16_t TX    = 16;
    constexpr int16_t TY    = 84;
    constexpr int16_t TW    = 768;
    constexpr int16_t HDR_H = 30;
    constexpr int16_t ROW_H = 62;

    c.fillRoundRect(TX, TY, TW, HDR_H, 5, G_BLACK);
    drawTextFR(c, TX + 12,  TY + 20, &FreeSansBold9pt7b, G_WHITE, "Date");
    drawCenteredTextFR(c, TX + 190, TY + 20, &FreeSansBold9pt7b, G_WHITE, "Coeff.");
    drawCenteredTextFR(c, TX + 305, TY + 20, &FreeSansBold9pt7b, G_WHITE, "Marée 1");
    drawCenteredTextFR(c, TX + 435, TY + 20, &FreeSansBold9pt7b, G_WHITE, "Marée 2");
    drawCenteredTextFR(c, TX + 565, TY + 20, &FreeSansBold9pt7b, G_WHITE, "Marée 3");
    drawCenteredTextFR(c, TX + 695, TY + 20, &FreeSansBold9pt7b, G_WHITE, "Marée 4");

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
                   isToday ? &FreeSansBold9pt7b : &FreeSans9pt7b, G_BLACK, dateBuf);

        char coeffBuf[16];
        snprintf(coeffBuf, sizeof(coeffBuf), "%u / %u", d.amCoeff, d.pmCoeff);
        drawCenteredTextFR(c, TX + 190, ry + 36, &FreeSansBold12pt7b, G_BLACK, coeffBuf);

        static const int16_t colCx[4] = { 305, 435, 565, 695 };
        for (int e = 0; e < 4; ++e) {
            if (e < d.numEvents) {
                char tb[8], line1[20], line2[12];
                formatFrenchHour(d.events[e].localHour, tb, sizeof(tb));
                snprintf(line1, sizeof(line1), "%s %s",
                         d.events[e].isHigh ? "PM" : "BM", tb);
                snprintf(line2, sizeof(line2), "%.2f m", d.events[e].heightM);
                drawCenteredTextFR(c, TX + colCx[e], ry + 26, &FreeSansBold9pt7b, G_BLACK, line1);
                drawCenteredTextFR(c, TX + colCx[e], ry + 46, &FreeSans9pt7b, G_DARK_GRAY, line2);
            } else {
                drawCenteredTextFR(c, TX + colCx[e], ry + 36, &FreeSans9pt7b, G_DARK_GRAY, "—");
            }
        }
    }

    drawCenteredTextFR(c, EPD_WIDTH / 2, 456, &FreeSans9pt7b, G_DARK_GRAY,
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
