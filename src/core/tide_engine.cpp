#include "tide_engine.h"
#include "StationConfig.h"
#include "astronomy.h"
#include "config.h"
#include "net/weather_cache.h"

#include <Tides.h>
#include <esp_task_wdt.h>
#include <math.h>
#include <stdlib.h>

// Compact ~1.3 KB RTC Slow RAM cache across deep sleeps
struct RtcTideCache {
    uint32_t           magic;
    int16_t            year;
    uint8_t            month;
    uint8_t            day;
    CompactTideDayMeta days[TIDE_DAYS_WINDOW];
    float              todaySamples[TIDE_SAMPLES_PER_DAY];
    float              tomorrowSamples[TIDE_SAMPLES_PER_DAY];
};

static constexpr uint32_t TIDE_CACHE_MAGIC = 0x54494433; // "TID3"
RTC_DATA_ATTR static RtcTideCache s_rtcTideCache = {};

static float interpolateSample(const float* samples, float localHour) {
    float h = localHour;
    while (h < 0.0f)   h += 24.0f;
    while (h >= 24.0f) h -= 24.0f;

    const float pos = h * (TIDE_SAMPLES_PER_DAY / 24.0f);
    int idx0 = static_cast<int>(floorf(pos));
    if (idx0 < 0) idx0 = 0;
    if (idx0 >= TIDE_SAMPLES_PER_DAY) idx0 = TIDE_SAMPLES_PER_DAY - 1;
    const int idx1 = (idx0 + 1 < TIDE_SAMPLES_PER_DAY) ? (idx0 + 1) : idx0;
    const float frac = pos - static_cast<float>(idx0);
    return samples[idx0] * (1.0f - frac) + samples[idx1] * frac;
}

static void populateDay(int y, int m, int d, int wday, double utcOffH,
                        CompactTideDayMeta& meta, float* samplesOut) {
    meta.year    = static_cast<int16_t>(y);
    meta.month   = static_cast<uint8_t>(m);
    meta.day     = static_cast<uint8_t>(d);
    meta.weekday = static_cast<uint8_t>(wday);

    computeSunForDate(y, m, d, utcOffH, meta.sunriseLocalH, meta.sunsetLocalH);

    // Guard TZ around Tides.cpp's internal mktime()
    setenv("TZ", "UTC0", 1);
    tzset();
    const TideInfo ti = tides(y, m, d);
    setenv("TZ", POSIX_TZ, 1);
    tzset();

    meta.numEvents = static_cast<uint8_t>(min(ti.numEvents, 4));
    meta.amCoeff   = static_cast<uint8_t>(constrain(ti.morningCoefficient, 0, 120));
    meta.pmCoeff   = static_cast<uint8_t>(constrain(ti.afternoonCoefficient, 0, 120));

    for (int i = 0; i < meta.numEvents; ++i) {
        meta.events[i].localHour = ti.events[i].time;
        meta.events[i].heightM   = static_cast<float>(ti.events[i].amplitude) + TIDE_Z0_SHOM_OFFSET_M;
        meta.events[i].isHigh    = ti.events[i].isPeak;
    }

    if (samplesOut) {
        for (int i = 0; i < TIDE_SAMPLES_PER_DAY; ++i) {
            samplesOut[i] = static_cast<float>(ti.amplitudePoints[i]) + TIDE_Z0_SHOM_OFFSET_M;
        }
    }
}

static uint8_t outingMaxWmo(int dayIdx, float depH, float bmH,
                            const WeatherCache* weather, bool weatherFresh) {
    if (!weatherFresh || !weather || !weather->hourly7dValid) return 0;
    if (dayIdx < 0 || dayIdx >= 7) return 0;

    const int hStart = constrain(static_cast<int>(floorf(depH)), 0, 23);
    const int hEnd   = constrain(static_cast<int>(ceilf(bmH + 0.5f)), hStart, 23);
    uint8_t maxWmo   = 0;
    for (int h = hStart; h <= hEnd; ++h) {
        const uint8_t code = weather->hourlyWmo7d[dayIdx][h];
        if (code > maxWmo) maxWmo = code;
    }
    return maxWmo;
}

static bool isLightDrizzleWmo(uint8_t code) {
    return (code == 51 || code == 53 || code == 55 || code == 61 || code == 80);
}

static void evaluateCoquesWeek(TideSnapshot& snap, const WeatherCache* weather,
                               bool weatherFresh) {
    CoquesPlan& plan = snap.coques;
    plan = {};
    plan.bestIndex = -1;

    struct Candidate {
        CoquesSlot slot;
        float      score;
    };

    Candidate goodPool[TIDE_DAYS_WINDOW];
    int goodCount = 0;
    Candidate fallbackPool[TIDE_DAYS_WINDOW];
    int fallbackCount = 0;
    Candidate drizzlePool[TIDE_DAYS_WINDOW];
    int drizzleCount = 0;

    for (int dIdx = 0; dIdx < TIDE_DAYS_WINDOW; ++dIdx) {
        const CompactTideDayMeta& d = snap.days[dIdx];
        bool  foundDayDry     = false;
        float bestDryScore    = -9999.0f;
        CoquesSlot bestDry    = {};

        bool  foundDayDrizzle  = false;
        float bestDrizzleScore = -9999.0f;
        CoquesSlot bestDrizzle = {};

        for (int e = 0; e < d.numEvents; ++e) {
            const CompactTideEvent& ev = d.events[e];
            if (ev.isHigh) continue;

            const float bmH  = ev.localHour;
            const float depH = bmH - COQUES_DEPARTURE_LEAD_H;

            // Skip if Today's tide is already past
            if (dIdx == 0 && bmH < (snap.nowLocalHour - 0.1f)) {
                continue;
            }
            // Exclude whenever either Dep or BM (or interval [depH, bmH]) touches 12h..14h
            if (depH < COQUES_LUNCH_END_H && bmH > COQUES_LUNCH_START_H) {
                continue;
            }
            // Require sufficient daylight to walk out and return safely
            if (depH < (d.sunriseLocalH - 0.15f) ||
                (bmH + COQUES_RETURN_MARGIN_H) > d.sunsetLocalH) {
                continue;
            }

            const uint8_t maxWmo  = outingMaxWmo(dIdx, depH, bmH, weather, weatherFresh);
            const bool    isRain  = isRainyWmo(maxWmo);
            const bool    isLight = isLightDrizzleWmo(maxWmo);
            if (isRain && !isLight) {
                continue; // Heavy rain, storm, snow, etc. are always excluded
            }

            const uint8_t coeff = (bmH < 12.0f)
                                      ? (d.amCoeff > 0 ? d.amCoeff : d.pmCoeff)
                                      : (d.pmCoeff > 0 ? d.pmCoeff : d.amCoeff);

            const float daylightMargin = min(depH - d.sunriseLocalH,
                                             d.sunsetLocalH - (bmH + COQUES_RETURN_MARGIN_H));
            const float sc = static_cast<float>(coeff) + min(daylightMargin, 2.0f) * 1.5f;

            CoquesSlot cand      = {};
            cand.dayIdx          = static_cast<uint8_t>(dIdx);
            cand.year            = d.year;
            cand.month           = d.month;
            cand.day             = d.day;
            cand.weekday         = d.weekday;
            cand.coeff           = coeff;
            cand.depHour         = depH;
            cand.bmHour          = bmH;
            cand.bmHeightM       = ev.heightM;
            cand.isBest            = false;
            cand.lightRainFallback   = isRain;
            cand.weatherWmo          = maxWmo;
            cand.stars               = (!isRain && (coeff >= 75 || (coeff >= 65 && (!weatherFresh || maxWmo <= 2))))
                                           ? 3
                                           : (((!isRain && coeff >= 55) || (isRain && coeff >= 65)) ? 2 : 1);

            if (!isRain) {
                if (!foundDayDry || sc > bestDryScore) {
                    foundDayDry  = true;
                    bestDryScore = sc;
                    bestDry      = cand;
                }
            } else {
                if (!foundDayDrizzle || sc > bestDrizzleScore) {
                    foundDayDrizzle  = true;
                    bestDrizzleScore = sc;
                    bestDrizzle      = cand;
                }
            }
        }

        if (foundDayDry) {
            if (bestDry.coeff >= COQUES_MIN_GOOD_COEFF) {
                goodPool[goodCount++] = { bestDry, bestDryScore };
            } else {
                fallbackPool[fallbackCount++] = { bestDry, bestDryScore };
            }
        } else if (foundDayDrizzle) {
            drizzlePool[drizzleCount++] = { bestDrizzle, bestDrizzleScore - 100.0f };
        }
    }

    // Build final list targeting AT LEAST 2 slots (capped at COQUES_MAX_SLOTS = 3).
    // Priority: dry goodPool (>=65) -> dry fallbackPool (<65) -> drizzlePool (light rain backup).
    Candidate picked[COQUES_MAX_SLOTS];
    int pickedCount = 0;

    auto pickTopIndices = [&](Candidate* pool, int poolLen, int maxToAdd) {
        bool used[TIDE_DAYS_WINDOW] = {};
        for (int n = 0; n < maxToAdd && pickedCount < COQUES_MAX_SLOTS; ++n) {
            int bestI = -1;
            float bestS = -99999.0f;
            for (int i = 0; i < poolLen; ++i) {
                if (!used[i] && pool[i].score > bestS) {
                    bestS = pool[i].score;
                    bestI = i;
                }
            }
            if (bestI < 0) break;
            used[bestI] = true;
            picked[pickedCount++] = pool[bestI];
        }
    };

    plan.hasHighCoeff = (goodCount > 0);
    if (goodCount > 0) {
        pickTopIndices(goodPool, goodCount, min(goodCount, COQUES_MAX_SLOTS));
    }
    if (pickedCount < 2 && fallbackCount > 0) {
        const int need = (goodCount == 0) ? min(fallbackCount, COQUES_MAX_SLOTS) : (2 - pickedCount);
        pickTopIndices(fallbackPool, fallbackCount, need);
    }
    if (pickedCount < 2 && drizzleCount > 0) {
        const int need = 2 - pickedCount;
        pickTopIndices(drizzlePool, drizzleCount, need);
    }

    // Sort chosen slots chronologically by dayIdx ascending
    for (int i = 0; i < pickedCount; ++i) {
        for (int j = i + 1; j < pickedCount; ++j) {
            if (picked[j].slot.dayIdx < picked[i].slot.dayIdx) {
                const Candidate tmp = picked[i];
                picked[i] = picked[j];
                picked[j] = tmp;
            }
        }
    }

    float topScore = -99999.0f;
    int8_t topIdx  = -1;
    for (int i = 0; i < pickedCount; ++i) {
        plan.slots[i] = picked[i].slot;
        if (picked[i].score > topScore) {
            topScore = picked[i].score;
            topIdx   = static_cast<int8_t>(i);
        }
    }

    plan.count     = static_cast<uint8_t>(pickedCount);
    plan.bestIndex = topIdx;
    if (topIdx >= 0) {
        plan.slots[topIdx].isBest = true;
        if (plan.slots[topIdx].dayIdx == 0 && !plan.slots[topIdx].lightRainFallback) {
            plan.todayIsBest      = true;
            plan.todayBestDepHour = plan.slots[topIdx].depHour;
        }
    }
}

static void evaluatePortPouliguen(TideSnapshot& snap) {
    PortAccessInfo& port = snap.portPouliguen;
    port = {};

    constexpr float thr = PORT_POULIGUEN_MIN_HEIGHT_M;
    float todayExt[TIDE_SAMPLES_PER_DAY + 1];
    for (int i = 0; i < TIDE_SAMPLES_PER_DAY; ++i) {
        todayExt[i] = snap.todaySamples[i];
    }
    todayExt[TIDE_SAMPLES_PER_DAY] = snap.tomorrowSamples[0];

    bool inWin = (todayExt[0] >= thr);
    PortAccessWindow cur = {};
    if (inWin) {
        cur.openHour             = 0.0f;
        cur.startsBeforeMidnight = true;
    }

    for (int i = 0; i < TIDE_SAMPLES_PER_DAY; ++i) {
        const float h0 = todayExt[i];
        const float h1 = todayExt[i + 1];
        if (!inWin && h0 < thr && h1 >= thr) {
            const float frac = (thr - h0) / fmaxf(0.0001f, h1 - h0);
            cur = {};
            cur.openHour = (static_cast<float>(i) + frac) * (24.0f / TIDE_SAMPLES_PER_DAY);
            inWin = true;
        } else if (inWin && h0 >= thr && h1 < thr) {
            const float frac = (h0 - thr) / fmaxf(0.0001f, h0 - h1);
            cur.closeHour = (static_cast<float>(i) + frac) * (24.0f / TIDE_SAMPLES_PER_DAY);
            if (port.count < 3) {
                port.windows[port.count++] = cur;
            }
            inWin = false;
        }
    }
    if (inWin && port.count < 3) {
        cur.closeHour         = 24.0f;
        cur.endsAfterMidnight = true;
        port.windows[port.count++] = cur;
    }

    port.openNow         = (snap.currentHeightM >= thr);
    port.waterAboveSillM = fmaxf(0.0f, snap.currentHeightM - PORT_POULIGUEN_SILL_M);

    // Find next state transition (closeHour if currently open, else next openHour)
    bool foundNext = false;
    if (port.openNow) {
        for (int i = 0; i < port.count; ++i) {
            const PortAccessWindow& w = port.windows[i];
            if (snap.nowLocalHour >= w.openHour - 0.02f && snap.nowLocalHour <= w.closeHour + 0.02f) {
                if (!w.endsAfterMidnight) {
                    port.nextEventHour     = w.closeHour;
                    port.nextEventTomorrow = false;
                    foundNext = true;
                }
                break;
            }
        }
        if (!foundNext) {
            // Continues past midnight -> scan tomorrowSamples for closing crossing
            for (int i = 0; i < TIDE_SAMPLES_PER_DAY - 1; ++i) {
                const float h0 = snap.tomorrowSamples[i];
                const float h1 = snap.tomorrowSamples[i + 1];
                if (h0 >= thr && h1 < thr) {
                    const float frac = (h0 - thr) / fmaxf(0.0001f, h0 - h1);
                    port.nextEventHour     = (static_cast<float>(i) + frac) * (24.0f / TIDE_SAMPLES_PER_DAY);
                    port.nextEventTomorrow = true;
                    foundNext = true;
                    break;
                }
            }
        }
    } else {
        for (int i = 0; i < port.count; ++i) {
            if (port.windows[i].openHour > snap.nowLocalHour) {
                port.nextEventHour     = port.windows[i].openHour;
                port.nextEventTomorrow = false;
                foundNext = true;
                break;
            }
        }
        if (!foundNext) {
            for (int i = 0; i < TIDE_SAMPLES_PER_DAY - 1; ++i) {
                const float h0 = snap.tomorrowSamples[i];
                const float h1 = snap.tomorrowSamples[i + 1];
                if (h0 < thr && h1 >= thr) {
                    const float frac = (thr - h0) / fmaxf(0.0001f, h1 - h0);
                    port.nextEventHour     = (static_cast<float>(i) + frac) * (24.0f / TIDE_SAMPLES_PER_DAY);
                    port.nextEventTomorrow = true;
                    foundNext = true;
                    break;
                }
            }
        }
    }

    port.valid = true;
}

static float approxDayHeight(const TideSnapshot& snap, int dIdx, float localHour) {
    if (dIdx == 0) return interpolateSample(snap.todaySamples, localHour);
    if (dIdx == 1) return interpolateSample(snap.tomorrowSamples, localHour);

    struct Pt { float h; float m; };
    Pt pts[8];
    int n = 0;

    if (dIdx > 0 && snap.days[dIdx - 1].numEvents > 0) {
        const CompactTideEvent& prev = snap.days[dIdx - 1].events[snap.days[dIdx - 1].numEvents - 1];
        pts[n++] = { prev.localHour - 24.0f, prev.heightM };
    }
    const CompactTideDayMeta& d = snap.days[dIdx];
    for (int i = 0; i < d.numEvents && n < 7; ++i) {
        pts[n++] = { d.events[i].localHour, d.events[i].heightM };
    }
    if ((dIdx + 1) < TIDE_DAYS_WINDOW && snap.days[dIdx + 1].numEvents > 0) {
        const CompactTideEvent& nxt = snap.days[dIdx + 1].events[0];
        pts[n++] = { nxt.localHour + 24.0f, nxt.heightM };
    }
    if (n == 0) return PORT_POULIGUEN_SILL_M;
    if (localHour <= pts[0].h) return pts[0].m;
    for (int i = 0; i < n - 1; ++i) {
        if (localHour >= pts[i].h && localHour <= pts[i + 1].h) {
            const float span = fmaxf(0.01f, pts[i + 1].h - pts[i].h);
            const float t = (localHour - pts[i].h) / span;
            const float mu = 0.5f * (1.0f - cosf(static_cast<float>(M_PI) * t));
            return pts[i].m + (pts[i + 1].m - pts[i].m) * mu;
        }
    }
    return pts[n - 1].m;
}

static uint8_t outingAvgWindKmh(int dayIdx, float startH, float endH,
                                const WeatherCache* weather, bool weatherFresh) {
    if (!weatherFresh || !weather || !weather->hourly7dValid) return 0;
    if (dayIdx < 0 || dayIdx >= 7) return 0;

    const int hStart = constrain(static_cast<int>(floorf(startH)), 0, 23);
    const int hEnd   = constrain(static_cast<int>(ceilf(endH)), hStart, 23);
    int sum = 0, cnt = 0;
    for (int h = hStart; h <= hEnd; ++h) {
        sum += weather->hourlyWind7d[dayIdx][h];
        ++cnt;
    }
    return (cnt > 0) ? static_cast<uint8_t>(sum / cnt) : 0;
}

static void evaluateBestBoatTour(TideSnapshot& snap, const WeatherCache* weather,
                                 bool weatherFresh) {
    BoatTourSlot& best = snap.portPouliguen.bestTour3h;
    best = {};

    constexpr float thr = PORT_POULIGUEN_MIN_HEIGHT_M;
    float bestScore = -99999.0f;

    for (int dIdx = 0; dIdx < 7; ++dIdx) {
        const CompactTideDayMeta& d = snap.days[dIdx];
        const float minDayStart = (dIdx == 0)
                                      ? fmaxf(d.sunriseLocalH, snap.nowLocalHour + 0.5f)
                                      : d.sunriseLocalH;

        // Scan 15-min interpolated port-open intervals [openH, closeH] for day dIdx
        constexpr float dt = 0.25f;
        bool inOpen = (approxDayHeight(snap, dIdx, 0.0f) >= thr);
        float openH = inOpen ? 0.0f : 0.0f;

        for (int step = 0; step < 96; ++step) {
            const float t0 = static_cast<float>(step) * dt;
            const float t1 = t0 + dt;
            const float h0 = approxDayHeight(snap, dIdx, t0);
            const float h1 = approxDayHeight(snap, dIdx, t1);

            if (!inOpen && h0 < thr && h1 >= thr) {
                const float frac = (thr - h0) / fmaxf(0.0001f, h1 - h0);
                openH  = t0 + frac * dt;
                inOpen = true;
            } else if (inOpen && ((h0 >= thr && h1 < thr) || step == 95)) {
                float closeH = 24.0f;
                if (h0 >= thr && h1 < thr) {
                    const float frac = (h0 - thr) / fmaxf(0.0001f, h0 - h1);
                    closeH = t0 + frac * dt;
                }
                inOpen = false;

                const float effStart = fmaxf(openH, minDayStart);
                const float rawEnd   = fminf(closeH, d.sunsetLocalH);
                if ((rawEnd - effStart) < 3.0f) continue;

                // At least 3h; if tide allows more, extend up to closeH - 30min buffer (capped at sunset)
                const float bufferedClose = closeH - 0.5f;
                float endH = fminf(d.sunsetLocalH, fmaxf(effStart + 3.0f, bufferedClose));
                endH = fminf(endH, rawEnd);
                const float durH = endH - effStart;

                const uint8_t maxWmo  = outingMaxWmo(dIdx, effStart, endH, weather, weatherFresh);
                const uint8_t avgWind = outingAvgWindKmh(dIdx, effStart, endH, weather, weatherFresh);
                const bool isDry      = !isRainyWmo(maxWmo);

                float score = (isDry ? 60.0f : 0.0f)
                            + ((weatherFresh && maxWmo <= 2) ? 18.0f : 0.0f)
                            + fminf(durH - 3.0f, 3.0f) * 3.5f
                            - static_cast<float>(dIdx) * 1.8f;
                if (weatherFresh && avgWind > 0) {
                    if (avgWind <= 18)      score += 15.0f;
                    else if (avgWind <= 28) score += 6.0f;
                    else                    score -= static_cast<float>(avgWind - 28) * 1.5f;
                }

                if (!best.valid || score > bestScore) {
                    bestScore       = score;
                    best.dayIdx     = static_cast<uint8_t>(dIdx);
                    best.month      = d.month;
                    best.day        = d.day;
                    best.weekday    = d.weekday;
                    best.startHour  = effStart;
                    best.endHour    = endH;
                    best.avgWindKmh = avgWind;
                    best.maxWmo     = maxWmo;
                    best.dryWeather = isDry;
                    best.valid      = true;
                }
            }
        }
    }
}

static void evaluateBestHobieCat(TideSnapshot& snap, const WeatherCache* weather,
                                 bool weatherFresh) {
    HobieCatSlot& best = snap.hobieCat;
    best = {};
    float bestScore = -99999.0f;

    for (int dIdx = 0; dIdx < 7; ++dIdx) {
        const CompactTideDayMeta& d = snap.days[dIdx];
        const float minDayStart = (dIdx == 0)
                                      ? fmaxf(d.sunriseLocalH, snap.nowLocalHour + 0.5f)
                                      : d.sunriseLocalH;

        for (int e = 0; e < d.numEvents; ++e) {
            const CompactTideEvent& ev = d.events[e];
            if (!ev.isHigh) continue;

            // Scan 2h windows centered around Pleine Mer [pm - 1.5h .. pm - 0.5h]
            for (float offset = -1.5f; offset <= -0.49f; offset += 0.25f) {
                const float tStart = ev.localHour + offset;
                const float tEnd   = tStart + 2.0f;

                if (tStart < minDayStart || tEnd > d.sunsetLocalH) continue;
                // Strictly out of lunch hours (12h00..14h00)
                if (tStart < COQUES_LUNCH_END_H && tEnd > COQUES_LUNCH_START_H) continue;

                const float hStart = approxDayHeight(snap, dIdx, tStart);
                const float hEnd   = approxDayHeight(snap, dIdx, tEnd);
                const float minH   = fminf(hStart, hEnd);

                // Water must remain almost high at both departure and return to avoid rolling on beach
                if (minH < (ev.heightM - 0.70f)) continue;

                const uint8_t maxWmo  = outingMaxWmo(dIdx, tStart, tEnd, weather, weatherFresh);
                const uint8_t avgWind = outingAvgWindKmh(dIdx, tStart, tEnd, weather, weatherFresh);
                const bool isDry      = !isRainyWmo(maxWmo);

                float score = (isDry ? 65.0f : 0.0f)
                            + ((weatherFresh && maxWmo <= 2) ? 20.0f : 0.0f)
                            + minH * 4.0f
                            - static_cast<float>(dIdx) * 1.5f;

                // Hobie Cat wants a nice sailing breeze (~10..28 km/h), not a storm or flat calm
                if (weatherFresh && avgWind > 0) {
                    if (avgWind >= 10 && avgWind <= 28) score += 18.0f;
                    else if (avgWind >= 6)              score += 7.0f;
                    else if (avgWind > 36)              score -= static_cast<float>(avgWind - 36) * 2.5f;
                }

                if (!best.valid || score > bestScore) {
                    bestScore       = score;
                    best.dayIdx     = static_cast<uint8_t>(dIdx);
                    best.month      = d.month;
                    best.day        = d.day;
                    best.weekday    = d.weekday;
                    best.startHour  = tStart;
                    best.endHour    = tEnd;
                    best.pmHour     = ev.localHour;
                    best.minHeightM = minH;
                    best.avgWindKmh = avgWind;
                    best.maxWmo     = maxWmo;
                    best.dryWeather = isDry;
                    best.valid      = true;
                }
            }
        }
    }
}

bool computeOrLoadTides(time_t nowUtc, const WeatherCache* weather,
                        bool weatherFresh, TideSnapshot& out) {
    out = {};
    struct tm tmLocal = {};
    localtime_r(&nowUtc, &tmLocal);

    const int todayY = tmLocal.tm_year + 1900;
    const int todayM = tmLocal.tm_mon + 1;
    const int todayD = tmLocal.tm_mday;

    const bool cacheHit = (s_rtcTideCache.magic == TIDE_CACHE_MAGIC &&
                           s_rtcTideCache.year == todayY &&
                           s_rtcTideCache.month == todayM &&
                           s_rtcTideCache.day == todayD);

    if (!cacheHit) {
        if (!setStation(TIDE_STATION_ID, TIDE_MIN_AMPLITUDE)) {
            return false;
        }

        struct tm noonTm = tmLocal;
        noonTm.tm_hour   = 12;
        noonTm.tm_min    = 0;
        noonTm.tm_sec    = 0;
        noonTm.tm_isdst  = -1;
        const time_t noonToday = mktime(&noonTm);

        for (int offset = 0; offset < TIDE_DAYS_WINDOW; ++offset) {
            esp_task_wdt_reset();
            const time_t target = noonToday + static_cast<time_t>(offset) * 86400;
            struct tm targetTm  = {};
            localtime_r(&target, &targetTm);
            const double utcOff = getLocalUtcOffsetHours(target);

            float* sampleDst = nullptr;
            if (offset == 0) sampleDst = s_rtcTideCache.todaySamples;
            if (offset == 1) sampleDst = s_rtcTideCache.tomorrowSamples;

            populateDay(targetTm.tm_year + 1900,
                        targetTm.tm_mon + 1,
                        targetTm.tm_mday,
                        targetTm.tm_wday,
                        utcOff,
                        s_rtcTideCache.days[offset],
                        sampleDst);
        }

        s_rtcTideCache.magic = TIDE_CACHE_MAGIC;
        s_rtcTideCache.year  = static_cast<int16_t>(todayY);
        s_rtcTideCache.month = static_cast<uint8_t>(todayM);
        s_rtcTideCache.day   = static_cast<uint8_t>(todayD);
    }

    for (int i = 0; i < TIDE_DAYS_WINDOW; ++i) {
        out.days[i] = s_rtcTideCache.days[i];
    }
    for (int i = 0; i < TIDE_SAMPLES_PER_DAY; ++i) {
        out.todaySamples[i]    = s_rtcTideCache.todaySamples[i];
        out.tomorrowSamples[i] = s_rtcTideCache.tomorrowSamples[i];
    }

    out.nowLocalHour = static_cast<float>(tmLocal.tm_hour) +
                       static_cast<float>(tmLocal.tm_min) / 60.0f +
                       static_cast<float>(tmLocal.tm_sec) / 3600.0f;

    out.currentHeightM = interpolateSample(out.todaySamples, out.nowLocalHour);

    const float prevH = (out.nowLocalHour >= 0.25f)
                            ? interpolateSample(out.todaySamples, out.nowLocalHour - 0.25f)
                            : out.todaySamples[0];
    const float nextH = (out.nowLocalHour < 23.75f)
                            ? interpolateSample(out.todaySamples, out.nowLocalHour + 0.25f)
                            : interpolateSample(out.tomorrowSamples, out.nowLocalHour + 0.25f - 24.0f);
    out.isRising = (nextH >= prevH);

    const CompactTideDayMeta& today = out.days[0];
    if (out.nowLocalHour < 12.0f) {
        out.currentCoeff = (today.amCoeff > 0) ? today.amCoeff : today.pmCoeff;
    } else {
        out.currentCoeff = (today.pmCoeff > 0) ? today.pmCoeff : today.amCoeff;
    }

    float minH = 99.0f;
    float maxH = -99.0f;
    for (int s = 0; s < TIDE_SAMPLES_PER_DAY; ++s) {
        const float v = out.todaySamples[s];
        if (v < minH) minH = v;
        if (v > maxH) maxH = v;
    }
    out.minHeightM = (minH < 90.0f) ? minH : 0.0f;
    out.maxHeightM = (maxH > -90.0f) ? maxH : 6.0f;

    evaluateCoquesWeek(out, weather, weatherFresh);
    evaluatePortPouliguen(out);
    evaluateBestBoatTour(out, weather, weatherFresh);
    evaluateBestHobieCat(out, weather, weatherFresh);
    out.valid = true;
    return true;
}

void formatFrenchHour(float localHour, char* buf, size_t bufLen) {
    float h = localHour;
    while (h >= 24.0f) h -= 24.0f;
    while (h < 0.0f)   h += 24.0f;
    int hh = static_cast<int>(h);
    int mm = static_cast<int>((h - static_cast<float>(hh)) * 60.0f + 0.5f);
    if (mm >= 60) {
        hh = (hh + 1) % 24;
        mm = 0;
    }
    snprintf(buf, bufLen, "%02dh%02d", hh, mm);
}
