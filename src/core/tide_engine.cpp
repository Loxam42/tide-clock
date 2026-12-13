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

static float roundTo5Min(float h) {
    return roundf(h * 12.0f) / 12.0f;
}

static float ceilTo5Min(float h) {
    return ceilf(h * 12.0f - 1e-4f) / 12.0f;
}

static float floorTo5Min(float h) {
    return floorf(h * 12.0f + 1e-4f) / 12.0f;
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

static float outingAvgWaveM(int dayIdx, float startH, float endH,
                            const WeatherCache* weather, bool weatherFresh) {
    if (!weatherFresh || !weather || !weather->marine7dValid) return -1.0f;
    if (dayIdx < 0 || dayIdx >= 7) return -1.0f;

    const int hStart = constrain(static_cast<int>(floorf(startH)), 0, 23);
    const int hEnd   = constrain(static_cast<int>(ceilf(endH)), hStart, 23);
    int sumDm = 0, cnt = 0;
    for (int h = hStart; h <= hEnd; ++h) {
        sumDm += weather->hourlyWaveDm7d[dayIdx][h];
        ++cnt;
    }
    return (cnt > 0) ? (static_cast<float>(sumDm) / (10.0f * static_cast<float>(cnt))) : -1.0f;
}

static uint8_t outingDominantWindDir(int dayIdx, float startH, float endH,
                                     const WeatherCache* weather, bool weatherFresh) {
    if (!weatherFresh || !weather || !weather->hourly7dValid) return 255;
    if (dayIdx < 0 || dayIdx >= 7) return 255;

    const int hStart = constrain(static_cast<int>(floorf(startH)), 0, 23);
    const int hEnd   = constrain(static_cast<int>(ceilf(endH)), hStart, 23);
    float sumSin = 0.0f, sumCos = 0.0f;
    int cnt = 0;
    for (int h = hStart; h <= hEnd; ++h) {
        const uint8_t oct = weather->hourlyWindDir8_7d[dayIdx][h];
        if (oct < 8) {
            const float rad = static_cast<float>(oct) * (static_cast<float>(M_PI) / 4.0f);
            sumSin += sinf(rad);
            sumCos += cosf(rad);
            ++cnt;
        }
    }
    if (cnt == 0) return 255;
    float deg = atan2f(sumSin, sumCos) * (180.0f / static_cast<float>(M_PI));
    if (deg < 0.0f) deg += 360.0f;
    return static_cast<uint8_t>((static_cast<int>(roundf(deg)) + 22) / 45 % 8);
}

static bool isLightDrizzleWmo(uint8_t code) {
    return (code == 51 || code == 53 || code == 55 || code == 61 || code == 80);
}

static void evaluateCoquesWeek(TideSnapshot& snap, const WeatherCache* weather,
                               bool weatherFresh) {
    CoquesPlan& plan = snap.coques;
    plan = {};
    plan.bestIndex = -1;
    for (int i = 0; i < DETAIL_PLAN_DAYS; ++i) {
        snap.coquesDays[i] = {};
    }

    struct Candidate {
        CoquesSlot slot;
        float      score;
    };

    Candidate goodPool[ACTIVITY_PLAN_DAYS];
    int goodCount = 0;
    Candidate fallbackPool[ACTIVITY_PLAN_DAYS];
    int fallbackCount = 0;
    Candidate drizzlePool[ACTIVITY_PLAN_DAYS];
    int drizzleCount = 0;

    for (int dIdx = 0; dIdx < ACTIVITY_PLAN_DAYS; ++dIdx) {
        const CompactTideDayMeta& d = snap.days[dIdx];
        bool  foundDayDry     = false;
        float bestDryScore    = -9999.0f;
        CoquesSlot bestDry    = {};

        bool  foundDayDrizzle  = false;
        float bestDrizzleScore = -9999.0f;
        CoquesSlot bestDrizzle = {};

        // Detailed 5-day card evaluates FULL day (sunrise..sunset), including lunch/bad weather/earlier today
        bool  hasDetailBest    = false;
        float bestDetailScore  = -99999.0f;
        CoquesDayDetail& dd    = snap.coquesDays[dIdx];
        dd.dayIdx       = static_cast<uint8_t>(dIdx);
        dd.month        = d.month;
        dd.day          = d.day;
        dd.weekday      = d.weekday;
        dd.windDirOct   = 255;
        dd.drawbackCode = DRAWBACK_NO_DAYLIGHT;

        for (int e = 0; e < d.numEvents; ++e) {
            const CompactTideEvent& ev = d.events[e];
            if (ev.isHigh) continue;

            const float bmH  = ev.localHour;
            const float depH = roundTo5Min(bmH - COQUES_DEPARTURE_LEAD_H);

            // Strict condition across BOTH Main & Detail: must fit safely in daylight
            if (depH < (d.sunriseLocalH - 0.15f) ||
                (bmH + COQUES_RETURN_MARGIN_H) > d.sunsetLocalH) {
                continue;
            }

            const uint8_t coeff = (bmH < 12.0f)
                                      ? (d.amCoeff > 0 ? d.amCoeff : d.pmCoeff)
                                      : (d.pmCoeff > 0 ? d.pmCoeff : d.amCoeff);
            const uint8_t maxWmo   = outingMaxWmo(dIdx, depH, bmH, weather, weatherFresh);
            const uint8_t avgWind  = outingAvgWindKmh(dIdx, depH, bmH + 0.5f, weather, weatherFresh);
            const uint8_t wDirOct  = outingDominantWindDir(dIdx, depH, bmH + 0.5f, weather, weatherFresh);
            const bool isRain      = isRainyWmo(maxWmo);
            const bool isLight     = isLightDrizzleWmo(maxWmo);
            const bool isHeavyRain = isRain && !isLight;
            const bool hitsLunch   = (depH < COQUES_LUNCH_END_H && bmH > COQUES_LUNCH_START_H);
            const bool passedToday = (dIdx == 0 && bmH < (snap.nowLocalHour - 0.1f));

            const float daylightMargin = min(depH - d.sunriseLocalH,
                                             d.sunsetLocalH - (bmH + COQUES_RETURN_MARGIN_H));
            const float baseSc = static_cast<float>(coeff) + min(daylightMargin, 2.0f) * 1.5f;

            // Detailed card candidate score (allows lunch & weather, just penalizes appropriately)
            float detSc = baseSc - (hitsLunch ? 25.0f : 0.0f)
                                 - (isHeavyRain ? 120.0f : (isLight ? 20.0f : 0.0f));
            if (!hasDetailBest || detSc > bestDetailScore) {
                hasDetailBest   = true;
                bestDetailScore = detSc;
                dd.coeff        = coeff;
                dd.weatherWmo   = maxWmo;
                dd.avgWindKmh   = avgWind;
                dd.windDirOct   = wDirOct;
                dd.depHour      = depH;
                dd.bmHour       = bmH;
                dd.bmHeightM    = ev.heightM;
                dd.lunchOverlap = hitsLunch;
                dd.alreadyPassed = passedToday;

                if (isHeavyRain) {
                    dd.stars        = 0;
                    dd.drawbackCode = DRAWBACK_HEAVY_RAIN;
                    dd.eligible     = false;
                } else {
                    int s = (coeff >= 75 || (coeff >= 65 && (!weatherFresh || maxWmo <= 2)))
                                ? 3
                                : ((coeff >= 55) ? 2 : 1);
                    if (hitsLunch && s > 1) --s;
                    if (isLight && s > 1)   --s;
                    dd.stars        = static_cast<uint8_t>(s);
                    dd.drawbackCode = isLight ? DRAWBACK_LIGHT_RAIN
                                              : (hitsLunch ? DRAWBACK_LUNCH : DRAWBACK_NONE);
                    dd.eligible     = true;
                }
            }

            // Main screen candidate remains strict (future, outside 12h-14h, not heavy rain)
            if (passedToday || hitsLunch || isHeavyRain) {
                continue;
            }

            CoquesSlot cand        = {};
            cand.dayIdx            = static_cast<uint8_t>(dIdx);
            cand.year              = d.year;
            cand.month             = d.month;
            cand.day               = d.day;
            cand.weekday           = d.weekday;
            cand.coeff             = coeff;
            cand.depHour           = depH;
            cand.bmHour            = bmH;
            cand.bmHeightM         = ev.heightM;
            cand.isBest            = false;
            cand.lightRainFallback = isRain;
            cand.weatherWmo        = maxWmo;
            cand.stars             = (!isRain && (coeff >= 75 || (coeff >= 65 && (!weatherFresh || maxWmo <= 2))))
                                         ? 3
                                         : (((!isRain && coeff >= 55) || (isRain && coeff >= 65)) ? 2 : 1);

            if (!isRain) {
                if (!foundDayDry || baseSc > bestDryScore) {
                    foundDayDry  = true;
                    bestDryScore = baseSc;
                    bestDry      = cand;
                }
            } else {
                if (!foundDayDrizzle || baseSc > bestDrizzleScore) {
                    foundDayDrizzle  = true;
                    bestDrizzleScore = baseSc;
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

    // Build final Main-screen list targeting AT LEAST 2 slots within 5 days (capped at COQUES_MAX_SLOTS = 3).
    Candidate picked[COQUES_MAX_SLOTS];
    int pickedCount = 0;

    auto pickTopIndices = [&](Candidate* pool, int poolLen, int maxToAdd) {
        bool used[ACTIVITY_PLAN_DAYS] = {};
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
        if (plan.slots[topIdx].dayIdx < DETAIL_PLAN_DAYS) {
            snap.coquesDays[plan.slots[topIdx].dayIdx].isBestDay = true;
        }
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

static uint8_t computeBoatStars(float durH, bool weatherFresh, bool isDry,
                                uint8_t avgWind, float avgWave) {
    int s = (durH >= 3.5f) ? 3 : ((durH > 2.52f) ? 2 : 1);
    if (weatherFresh) {
        if (!isDry) {
            --s;
        } else if (avgWind <= BOAT_CALM_WIND_KMH && (avgWave < 0.0f || avgWave <= 1.0f)) {
            ++s;
        }
    }
    return static_cast<uint8_t>(constrain(s, 1, 3));
}

static bool findLongestSafeBoatSubrange(int dayIdx, float winStart, float winEnd,
                                        const WeatherCache* weather, bool weatherFresh,
                                        float& outStart, float& outEnd, uint8_t& outFailReason) {
    outFailReason = DRAWBACK_NONE;
    if (!weatherFresh || !weather) {
        outStart = ceilTo5Min(winStart);
        outEnd   = floorTo5Min(winEnd);
        if ((outEnd - outStart) < (BOAT_MIN_TOUR_HOURS - 0.05f)) {
            outStart = (winStart - roundTo5Min(winStart) <= 0.045f) ? roundTo5Min(winStart) : ceilTo5Min(winStart);
            outEnd   = (roundTo5Min(winEnd) - winEnd <= 0.045f) ? roundTo5Min(winEnd) : floorTo5Min(winEnd);
        }
        return (outEnd - outStart) >= (BOAT_MIN_TOUR_HOURS - 0.05f);
    }

    constexpr float kStep = 0.25f;
    const int nSteps = static_cast<int>(floorf((winEnd - winStart) / kStep + 0.01f));
    if (nSteps <= 0) return false;

    int curRun = 0, bestRun = 0, bestRunStartIdx = -1;
    int waveBad = 0, windBad = 0, rainBad = 0;

    for (int s = 0; s < nSteps; ++s) {
        const float midH = winStart + (static_cast<float>(s) + 0.5f) * kStep;
        const int h = constrain(static_cast<int>(floorf(midH)), 0, 23);
        const uint8_t wmo  = weather->hourly7dValid ? weather->hourlyWmo7d[dayIdx][h] : weather->wmoCode;
        const uint8_t wind = weather->hourly7dValid ? weather->hourlyWind7d[dayIdx][h] : static_cast<uint8_t>(roundf(weather->windKmh));
        const float   wave = weather->marine7dValid ? (static_cast<float>(weather->hourlyWaveDm7d[dayIdx][h]) / 10.0f) : -1.0f;

        bool stepSafe = true;
        if (wave >= 0.0f && wave > BOAT_MAX_SAFE_WAVE_M) { ++waveBad; stepSafe = false; }
        if (wind > BOAT_MAX_SAFE_WIND_KMH)               { ++windBad; stepSafe = false; }
        if (wmo >= 63)                                   { ++rainBad; stepSafe = false; }

        if (stepSafe) {
            ++curRun;
            if (curRun > bestRun) {
                bestRun         = curRun;
                bestRunStartIdx = s - curRun + 1;
            }
        } else {
            curRun = 0;
        }
    }

    if (bestRunStartIdx >= 0 && (static_cast<float>(bestRun) * kStep) >= BOAT_MIN_TOUR_HOURS) {
        const float rawS = winStart + static_cast<float>(bestRunStartIdx) * kStep;
        const float rawE = rawS + static_cast<float>(bestRun) * kStep;
        outStart = ceilTo5Min(rawS);
        outEnd   = floorTo5Min(rawE);
        if ((outEnd - outStart) < (BOAT_MIN_TOUR_HOURS - 0.05f)) {
            outStart = (winStart - roundTo5Min(winStart) <= 0.045f) ? roundTo5Min(winStart) : ceilTo5Min(winStart);
            outEnd   = (roundTo5Min(winEnd) - winEnd <= 0.045f) ? roundTo5Min(winEnd) : floorTo5Min(winEnd);
        }
        return (outEnd - outStart) >= (BOAT_MIN_TOUR_HOURS - 0.05f);
    }

    if (waveBad >= windBad && waveBad >= rainBad && waveBad > 0)      outFailReason = DRAWBACK_HIGH_WAVE;
    else if (windBad >= rainBad && windBad > 0)                       outFailReason = DRAWBACK_HIGH_WIND;
    else                                                              outFailReason = DRAWBACK_HEAVY_RAIN;
    return false;
}

static void evaluateBestBoatTour(TideSnapshot& snap, const WeatherCache* weather,
                                 bool weatherFresh) {
    BoatTourSlot& best = snap.portPouliguen.bestTour3h;
    best = {};
    for (int i = 0; i < DETAIL_PLAN_DAYS; ++i) {
        snap.boatDays[i] = {};
    }

    constexpr float thr = PORT_POULIGUEN_MIN_HEIGHT_M;
    float bestMainScore = -99999.0f;
    bool hadAnyTideWindow = false;

    for (int dIdx = 0; dIdx < ACTIVITY_PLAN_DAYS; ++dIdx) {
        const CompactTideDayMeta& d = snap.days[dIdx];
        BoatDayDetail& bd = snap.boatDays[dIdx];
        bd.dayIdx       = static_cast<uint8_t>(dIdx);
        bd.month        = d.month;
        bd.day          = d.day;
        bd.weekday      = d.weekday;
        bd.avgWaveM     = -1.0f;
        bd.windDirOct   = 255;
        bd.drawbackCode = DRAWBACK_PORT_TOO_SHORT;

        const float futureDayStart = (dIdx == 0)
                                         ? fmaxf(d.sunriseLocalH, snap.nowLocalHour + 0.5f)
                                         : d.sunriseLocalH;

        bool  hasDetailPick  = false;
        float bestDetailScore = -99999.0f;

        // Scan 15-min interpolated port-open intervals [openH, closeH] for day dIdx
        constexpr float dt = 0.25f;
        bool inOpen = (approxDayHeight(snap, dIdx, 0.0f) >= thr);
        float openH = 0.0f;
        bool startsAtMid = inOpen;

        for (int step = 0; step < 96; ++step) {
            const float t0 = static_cast<float>(step) * dt;
            const float t1 = t0 + dt;
            const float h0 = approxDayHeight(snap, dIdx, t0);
            const float h1 = approxDayHeight(snap, dIdx, t1);

            if (!inOpen && h0 < thr && h1 >= thr) {
                const float frac = (thr - h0) / fmaxf(0.0001f, h1 - h0);
                openH       = t0 + frac * dt;
                inOpen      = true;
                startsAtMid = false;
            } else if (inOpen && ((h0 >= thr && h1 < thr) || step == 95)) {
                float closeH = 24.0f;
                bool endsAtMid = true;
                if (h0 >= thr && h1 < thr) {
                    const float frac = (h0 - thr) / fmaxf(0.0001f, h0 - h1);
                    closeH    = t0 + frac * dt;
                    endsAtMid = false;
                }
                inOpen = false;

                if (bd.portWinCount < 3) {
                    PortAccessWindow& pw = bd.portWins[bd.portWinCount++];
                    pw.openHour             = openH;
                    pw.closeHour            = closeH;
                    pw.startsBeforeMidnight = startsAtMid;
                    pw.endsAfterMidnight    = endsAtMid;
                }

                // 1. Detail Card evaluation: full day from sunrise (strict: daylight + port open >= 2h with 30m buffer)
                const float fullStart     = fmaxf(openH, d.sunriseLocalH);
                const float bufferedClose = endsAtMid ? 24.0f : (closeH - BOAT_PORT_BUFFER_HOURS);
                const float tideMaxEnd    = fminf(d.sunsetLocalH, bufferedClose);
                if ((tideMaxEnd - fullStart) >= BOAT_MIN_TOUR_HOURS) {
                    float rStart = 0.0f, rEnd = 0.0f;
                    uint8_t failReason = DRAWBACK_NONE;
                    const bool safeFound = findLongestSafeBoatSubrange(
                        dIdx, fullStart, tideMaxEnd, weather, weatherFresh, rStart, rEnd, failReason);

                    if (!safeFound) {
                        rStart = ceilTo5Min(fullStart);
                        rEnd   = floorTo5Min(tideMaxEnd);
                        if ((rEnd - rStart) < (BOAT_MIN_TOUR_HOURS - 0.05f)) {
                            rStart = roundTo5Min(fullStart);
                            rEnd   = roundTo5Min(tideMaxEnd);
                        }
                    }

                    const float durH      = rEnd - rStart;
                    const uint8_t maxWmo  = outingMaxWmo(dIdx, rStart, rEnd, weather, weatherFresh);
                    const uint8_t avgWind = outingAvgWindKmh(dIdx, rStart, rEnd, weather, weatherFresh);
                    const uint8_t wDirOct = outingDominantWindDir(dIdx, rStart, rEnd, weather, weatherFresh);
                    const float   avgWave = outingAvgWaveM(dIdx, rStart, rEnd, weather, weatherFresh);
                    const bool    isDry   = !isRainyWmo(maxWmo);

                    uint8_t stars = 0;
                    uint8_t drawback = DRAWBACK_NONE;
                    if (safeFound) {
                        stars = computeBoatStars(durH, weatherFresh, isDry, avgWind, avgWave);
                        if (weatherFresh && !isDry) {
                            drawback = DRAWBACK_LIGHT_RAIN;
                        }
                    } else {
                        stars    = 0;
                        drawback = failReason;
                    }

                    float detSc = (safeFound ? 100.0f : 0.0f) + static_cast<float>(stars) * 15.0f +
                                  durH * 4.0f - (weatherFresh && avgWave >= 0.0f ? avgWave * 8.0f : 0.0f);
                    if (!hasDetailPick || detSc > bestDetailScore) {
                        hasDetailPick    = true;
                        bestDetailScore  = detSc;
                        bd.stars         = stars;
                        bd.startHour     = rStart;
                        bd.endHour       = rEnd;
                        bd.avgWindKmh    = avgWind;
                        bd.windDirOct    = wDirOct;
                        bd.avgWaveM      = avgWave;
                        bd.maxWmo        = maxWmo;
                        bd.drawbackCode  = drawback;
                        bd.alreadyPassed = (dIdx == 0 && rEnd < snap.nowLocalHour);
                        bd.eligible      = safeFound;
                    }
                }

                // 2. Main Screen evaluation: strictly future >= 2h maximum safe range (30m buffer always included)
                const float futStart = fmaxf(openH, futureDayStart);
                if ((tideMaxEnd - futStart) < BOAT_MIN_TOUR_HOURS) continue;

                hadAnyTideWindow = true;

                float rStart = 0.0f, rEnd = 0.0f;
                uint8_t failReason = DRAWBACK_NONE;
                if (!findLongestSafeBoatSubrange(dIdx, futStart, tideMaxEnd, weather, weatherFresh,
                                                 rStart, rEnd, failReason)) {
                    continue;
                }

                const float durH      = rEnd - rStart;
                const uint8_t maxWmo  = outingMaxWmo(dIdx, rStart, rEnd, weather, weatherFresh);
                const uint8_t avgWind = outingAvgWindKmh(dIdx, rStart, rEnd, weather, weatherFresh);
                const uint8_t wDirOct = outingDominantWindDir(dIdx, rStart, rEnd, weather, weatherFresh);
                const float   avgWave = outingAvgWaveM(dIdx, rStart, rEnd, weather, weatherFresh);
                const bool    isDry   = !isRainyWmo(maxWmo);
                const uint8_t stars   = computeBoatStars(durH, weatherFresh, isDry, avgWind, avgWave);

                // Strongly reward stars, longer safe range, calm wind, and low swell
                float score = static_cast<float>(stars) * 28.0f
                            + (isDry ? 50.0f : 0.0f)
                            + ((weatherFresh && maxWmo <= 2) ? 16.0f : 0.0f)
                            + fminf(durH - BOAT_MIN_TOUR_HOURS, 5.0f) * 8.0f
                            - static_cast<float>(dIdx) * 1.0f;
                if (weatherFresh && avgWind > 0) {
                    if (avgWind <= 15)      score += 24.0f;
                    else if (avgWind <= 18) score += 16.0f;
                    else if (avgWind <= 24) score += 6.0f;
                    else                    score -= static_cast<float>(avgWind - 24) * 3.0f;
                }
                if (weatherFresh && avgWave >= 0.0f) {
                    if (avgWave <= 0.6f)      score += 18.0f;
                    else if (avgWave <= 1.0f) score += 10.0f;
                    else                      score += 2.0f;
                }

                if (!best.valid || score > bestMainScore) {
                    bestMainScore   = score;
                    best.dayIdx     = static_cast<uint8_t>(dIdx);
                    best.month      = d.month;
                    best.day        = d.day;
                    best.weekday    = d.weekday;
                    best.startHour  = rStart;
                    best.endHour    = rEnd;
                    best.stars      = stars;
                    best.avgWindKmh = avgWind;
                    best.windDirOct = wDirOct;
                    best.avgWaveM   = avgWave;
                    best.maxWmo     = maxWmo;
                    best.dryWeather = isDry;
                    best.valid      = true;
                }
            }
        }

        if (!hasDetailPick && weatherFresh) {
            bd.avgWindKmh = outingAvgWindKmh(dIdx, 10.0f, 16.0f, weather, weatherFresh);
            bd.windDirOct = outingDominantWindDir(dIdx, 10.0f, 16.0f, weather, weatherFresh);
            bd.avgWaveM   = outingAvgWaveM(dIdx, 10.0f, 16.0f, weather, weatherFresh);
            bd.maxWmo     = outingMaxWmo(dIdx, 10.0f, 16.0f, weather, weatherFresh);
        }
    }

    if (best.valid && best.dayIdx < DETAIL_PLAN_DAYS) {
        snap.boatDays[best.dayIdx].isBestDay = true;
    } else if (!best.valid && hadAnyTideWindow && weatherFresh) {
        best.unsafeWeek = true;
    }
}

static void evaluateBestHobieCat(TideSnapshot& snap, const WeatherCache* weather,
                                 bool weatherFresh) {
    HobieCatSlot& best = snap.hobieCat;
    best = {};
    for (int i = 0; i < DETAIL_PLAN_DAYS; ++i) {
        snap.hobieDays[i] = {};
    }

    float bestMainScore = -99999.0f;
    bool hadAnyTideWindow = false;
    constexpr float thr = HOBIE_MIN_HEIGHT_M;

    for (int dIdx = 0; dIdx < ACTIVITY_PLAN_DAYS; ++dIdx) {
        const CompactTideDayMeta& d = snap.days[dIdx];
        HobieDayDetail& hd = snap.hobieDays[dIdx];
        hd.dayIdx       = static_cast<uint8_t>(dIdx);
        hd.month        = d.month;
        hd.day          = d.day;
        hd.weekday      = d.weekday;
        hd.avgWaveM     = -1.0f;
        hd.windDirOct   = 255;
        hd.drawbackCode = DRAWBACK_NO_DAYLIGHT;

        const float minFutureStart = (dIdx == 0)
                                         ? fmaxf(d.sunriseLocalH, snap.nowLocalHour + 0.25f)
                                         : d.sunriseLocalH;

        // Extract continuous intervals [openH, closeH] where tide height >= HOBIE_MIN_HEIGHT_M (3.10m)
        constexpr int STEPS = TIDE_SAMPLES_PER_DAY;
        PortAccessWindow wins[3] = {};
        uint8_t winCount = 0;
        bool inWin = (approxDayHeight(snap, dIdx, 0.0f) >= thr);
        PortAccessWindow cur = {};
        if (inWin) {
            cur.openHour             = 0.0f;
            cur.startsBeforeMidnight = true;
        }
        for (int i = 0; i < STEPS; ++i) {
            const float hr0 = static_cast<float>(i) * (24.0f / STEPS);
            const float hr1 = static_cast<float>(i + 1) * (24.0f / STEPS);
            const float h0  = approxDayHeight(snap, dIdx, hr0);
            const float h1  = approxDayHeight(snap, dIdx, hr1);
            if (!inWin && h0 < thr && h1 >= thr) {
                const float frac = (thr - h0) / fmaxf(0.0001f, h1 - h0);
                cur = {};
                cur.openHour = hr0 + frac * (24.0f / STEPS);
                inWin = true;
            } else if (inWin && h0 >= thr && h1 < thr) {
                const float frac = (h0 - thr) / fmaxf(0.0001f, h0 - h1);
                cur.closeHour = hr0 + frac * (24.0f / STEPS);
                if (winCount < 3) wins[winCount++] = cur;
                inWin = false;
            }
        }
        if (inWin && winCount < 3) {
            cur.closeHour         = 24.0f;
            cur.endsAfterMidnight = true;
            wins[winCount++] = cur;
        }

        bool  hasDetailPick   = false;
        float bestDetailScore = -99999.0f;

        for (uint8_t wIdx = 0; wIdx < winCount; ++wIdx) {
            const float openH  = wins[wIdx].openHour;
            const float closeH = wins[wIdx].closeHour;

            // Strict condition: NEVER outside daylight! Continuous height >= 3.10m for >= 2h
            const float fullStart = fmaxf(openH, d.sunriseLocalH);
            const float fullEnd   = fminf(closeH, d.sunsetLocalH);
            if ((fullEnd - fullStart) >= HOBIE_MIN_TOUR_HOURS) {
                float rStart = ceilTo5Min(fullStart);
                float rEnd   = floorTo5Min(fullEnd);
                if ((rEnd - rStart) < (HOBIE_MIN_TOUR_HOURS - 0.05f)) {
                    rStart = roundTo5Min(fullStart);
                    rEnd   = roundTo5Min(fullEnd);
                }
                const float durH      = rEnd - rStart;
                const float minH      = fminf(approxDayHeight(snap, dIdx, rStart),
                                              approxDayHeight(snap, dIdx, rEnd));
                const uint8_t maxWmo  = outingMaxWmo(dIdx, rStart, rEnd, weather, weatherFresh);
                const uint8_t avgWind = outingAvgWindKmh(dIdx, rStart, rEnd, weather, weatherFresh);
                const uint8_t wDirOct = outingDominantWindDir(dIdx, rStart, rEnd, weather, weatherFresh);
                const float   avgWave = outingAvgWaveM(dIdx, rStart, rEnd, weather, weatherFresh);
                const bool    isDry   = !isRainyWmo(maxWmo);
                const bool fitsMorning = ((fminf(rEnd, COQUES_LUNCH_START_H) - rStart) >= HOBIE_MIN_TOUR_HOURS);
                const bool fitsAfter   = ((rEnd - fmaxf(rStart, COQUES_LUNCH_END_H)) >= HOBIE_MIN_TOUR_HOURS);
                const bool hitsLunch   = !fitsMorning && !fitsAfter;
                const bool passedToday = (dIdx == 0 && rEnd < snap.nowLocalHour);

                bool unsafeCond = false;
                uint8_t drawback = DRAWBACK_NONE;
                if (weatherFresh) {
                    if (avgWave >= 0.0f && avgWave > HOBIE_MAX_SAFE_WAVE_M) {
                        unsafeCond = true;
                        drawback   = DRAWBACK_HIGH_WAVE;
                    } else if (avgWind > HOBIE_MAX_SAFE_WIND_KMH) {
                        unsafeCond = true;
                        drawback   = DRAWBACK_HIGH_WIND;
                    } else if (maxWmo >= 63) {
                        unsafeCond = true;
                        drawback   = DRAWBACK_HEAVY_RAIN;
                    }
                }

                uint8_t stars = 0;
                if (!unsafeCond) {
                    int s = 3;
                    if (hitsLunch) --s;
                    if (!isDry)    --s;
                    if (weatherFresh) {
                        if (avgWind < 8 || avgWind > 28) --s;
                        if (avgWave > 1.2f && s > 1)     --s;
                    } else if (durH < 3.0f) {
                        --s;
                    }
                    stars = static_cast<uint8_t>(constrain(s, 1, 3));

                    if (hitsLunch)                        drawback = DRAWBACK_LUNCH;
                    else if (!isDry)                      drawback = DRAWBACK_LIGHT_RAIN;
                    else if (weatherFresh && avgWind < 8) drawback = DRAWBACK_LOW_WIND;
                }

                float detSc = (!unsafeCond ? 120.0f : 0.0f) +
                              static_cast<float>(stars) * 18.0f +
                              (!hitsLunch ? 25.0f : 0.0f) +
                              durH * 4.0f;
                if (!hasDetailPick || detSc > bestDetailScore) {
                    hasDetailPick    = true;
                    bestDetailScore  = detSc;
                    hd.stars         = stars;
                    hd.pmHour        = 0.0f;
                    hd.startHour     = rStart;
                    hd.endHour       = rEnd;
                    hd.minHeightM    = minH;
                    hd.avgWindKmh    = avgWind;
                    hd.windDirOct    = wDirOct;
                    hd.avgWaveM      = avgWave;
                    hd.maxWmo        = maxWmo;
                    hd.drawbackCode  = drawback;
                    hd.lunchOverlap  = hitsLunch;
                    hd.alreadyPassed = passedToday;
                    hd.eligible      = !unsafeCond;
                }
            }

            // Future window for best Main-screen pick
            const float futStart = fmaxf(openH, minFutureStart);
            if ((fullEnd - futStart) >= HOBIE_MIN_TOUR_HOURS) {
                float rStart = ceilTo5Min(futStart);
                float rEnd   = floorTo5Min(fullEnd);
                if ((rEnd - rStart) < (HOBIE_MIN_TOUR_HOURS - 0.05f)) {
                    rStart = roundTo5Min(futStart);
                    rEnd   = roundTo5Min(fullEnd);
                }
                const float durH      = rEnd - rStart;
                const float minH      = fminf(approxDayHeight(snap, dIdx, rStart),
                                              approxDayHeight(snap, dIdx, rEnd));
                const uint8_t maxWmo  = outingMaxWmo(dIdx, rStart, rEnd, weather, weatherFresh);
                const uint8_t avgWind = outingAvgWindKmh(dIdx, rStart, rEnd, weather, weatherFresh);
                const uint8_t wDirOct = outingDominantWindDir(dIdx, rStart, rEnd, weather, weatherFresh);
                const float   avgWave = outingAvgWaveM(dIdx, rStart, rEnd, weather, weatherFresh);
                const bool    isDry   = !isRainyWmo(maxWmo);
                const bool fitsMorning = ((fminf(rEnd, COQUES_LUNCH_START_H) - rStart) >= HOBIE_MIN_TOUR_HOURS);
                const bool fitsAfter   = ((rEnd - fmaxf(rStart, COQUES_LUNCH_END_H)) >= HOBIE_MIN_TOUR_HOURS);
                const bool hitsLunch   = !fitsMorning && !fitsAfter;

                const bool unsafeCond = weatherFresh &&
                    ((avgWave >= 0.0f && avgWave > HOBIE_MAX_SAFE_WAVE_M) ||
                     avgWind > HOBIE_MAX_SAFE_WIND_KMH ||
                     maxWmo >= 63);

                if (!hitsLunch) {
                    hadAnyTideWindow = true;
                    if (!unsafeCond) {
                        float score = (isDry ? 65.0f : 0.0f)
                                    + ((weatherFresh && maxWmo <= 2) ? 18.0f : 0.0f)
                                    + fminf(durH - HOBIE_MIN_TOUR_HOURS, 4.0f) * 6.0f
                                    + minH * 2.0f
                                    - static_cast<float>(dIdx) * 1.2f;
                        if (weatherFresh && avgWind > 0) {
                            if (avgWind >= HOBIE_MIN_IDEAL_WIND_KMH &&
                                avgWind <= HOBIE_MAX_IDEAL_WIND_KMH) score += 26.0f;
                            else if (avgWind >= 8 && avgWind < HOBIE_MIN_IDEAL_WIND_KMH) score += 12.0f;
                            else if (avgWind > HOBIE_MAX_IDEAL_WIND_KMH && avgWind <= 32) score += 8.0f;
                            else if (avgWind < 8) score -= 6.0f;
                            else score -= 10.0f;
                        }
                        if (weatherFresh && avgWave >= 0.0f) {
                            if (avgWave <= 0.9f) score += 12.0f;
                            else if (avgWave <= 1.2f) score += 4.0f;
                            else score -= 8.0f;
                        }
                        if (!best.valid || score > bestMainScore) {
                            bestMainScore   = score;
                            best.dayIdx     = static_cast<uint8_t>(dIdx);
                            best.month      = d.month;
                            best.day        = d.day;
                            best.weekday    = d.weekday;
                            best.startHour  = rStart;
                            best.endHour    = rEnd;
                            best.pmHour     = 0.0f;
                            best.minHeightM = minH;
                            best.avgWindKmh = avgWind;
                            best.windDirOct = wDirOct;
                            best.avgWaveM   = avgWave;
                            best.maxWmo     = maxWmo;
                            best.dryWeather = isDry;
                            best.valid      = true;
                        }
                    }
                }
            }
        }

        if (!hasDetailPick && weatherFresh) {
            hd.avgWindKmh = outingAvgWindKmh(dIdx, 10.0f, 16.0f, weather, weatherFresh);
            hd.windDirOct = outingDominantWindDir(dIdx, 10.0f, 16.0f, weather, weatherFresh);
            hd.avgWaveM   = outingAvgWaveM(dIdx, 10.0f, 16.0f, weather, weatherFresh);
            hd.maxWmo     = outingMaxWmo(dIdx, 10.0f, 16.0f, weather, weatherFresh);
        }
    }

    if (best.valid && best.dayIdx < DETAIL_PLAN_DAYS) {
        snap.hobieDays[best.dayIdx].isBestDay = true;
    } else if (!best.valid && hadAnyTideWindow && weatherFresh) {
        best.unsafeWeek = true;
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
    for (int d = 0; d < DETAIL_PLAN_DAYS; ++d) {
        out.dayWind[d].avgWindKmh = outingAvgWindKmh(d, 8.0f, 20.0f, weather, weatherFresh);
        out.dayWind[d].dirOctant  = outingDominantWindDir(d, 8.0f, 20.0f, weather, weatherFresh);
    }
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
