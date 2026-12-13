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

        // Also track best rejected low tide for the 5-day Coques detail card
        bool    hasRejected     = false;
        uint8_t bestRejPrio     = 0;
        uint8_t bestRejStatus   = 1;
        CoquesSlot bestRejSlot  = {};

        for (int e = 0; e < d.numEvents; ++e) {
            const CompactTideEvent& ev = d.events[e];
            if (ev.isHigh) continue;

            const float bmH  = ev.localHour;
            const float depH = roundTo5Min(bmH - COQUES_DEPARTURE_LEAD_H);
            const uint8_t coeff = (bmH < 12.0f)
                                      ? (d.amCoeff > 0 ? d.amCoeff : d.pmCoeff)
                                      : (d.pmCoeff > 0 ? d.pmCoeff : d.amCoeff);
            const uint8_t maxWmo  = outingMaxWmo(dIdx, depH, bmH, weather, weatherFresh);

            uint8_t rejStatus = 0;
            uint8_t rejPrio   = 0;
            if (dIdx == 0 && bmH < (snap.nowLocalHour - 0.1f)) {
                rejStatus = 1; // Passee
                rejPrio   = 1;
            } else if (depH < COQUES_LUNCH_END_H && bmH > COQUES_LUNCH_START_H) {
                rejStatus = 2; // Repas 12h-14h
                rejPrio   = 3;
            } else if (depH < (d.sunriseLocalH - 0.15f) ||
                       (bmH + COQUES_RETURN_MARGIN_H) > d.sunsetLocalH) {
                rejStatus = 3; // Hors jour
                rejPrio   = 2;
            } else {
                const bool isRain  = isRainyWmo(maxWmo);
                const bool isLight = isLightDrizzleWmo(maxWmo);
                if (isRain && !isLight) {
                    rejStatus = 4; // Pluie
                    rejPrio   = 4;
                }
            }

            if (rejStatus != 0) {
                if (!hasRejected || rejPrio > bestRejPrio ||
                    (rejPrio == bestRejPrio && coeff > bestRejSlot.coeff)) {
                    hasRejected           = true;
                    bestRejPrio           = rejPrio;
                    bestRejStatus         = rejStatus;
                    bestRejSlot           = {};
                    bestRejSlot.dayIdx    = static_cast<uint8_t>(dIdx);
                    bestRejSlot.year      = d.year;
                    bestRejSlot.month     = d.month;
                    bestRejSlot.day       = d.day;
                    bestRejSlot.weekday   = d.weekday;
                    bestRejSlot.coeff     = coeff;
                    bestRejSlot.depHour   = depH;
                    bestRejSlot.bmHour    = bmH;
                    bestRejSlot.bmHeightM = ev.heightM;
                    bestRejSlot.weatherWmo = maxWmo;
                }
                continue;
            }

            const bool isRain  = isRainyWmo(maxWmo);
            const float daylightMargin = min(depH - d.sunriseLocalH,
                                             d.sunsetLocalH - (bmH + COQUES_RETURN_MARGIN_H));
            const float sc = static_cast<float>(coeff) + min(daylightMargin, 2.0f) * 1.5f;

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

        // Fill per-day summary for Screen 3 (Coques 5 jours)
        CoquesDayDetail& dd = snap.coquesDays[dIdx];
        dd.dayIdx  = static_cast<uint8_t>(dIdx);
        dd.month   = d.month;
        dd.day     = d.day;
        dd.weekday = d.weekday;
        if (foundDayDry || foundDayDrizzle) {
            const CoquesSlot& pick = foundDayDry ? bestDry : bestDrizzle;
            dd.coeff      = pick.coeff;
            dd.stars      = pick.stars;
            dd.weatherWmo = pick.weatherWmo;
            dd.avgWindKmh = outingAvgWindKmh(dIdx, pick.depHour, pick.bmHour + 0.5f, weather, weatherFresh);
            dd.status     = pick.lightRainFallback ? 5 : 0;
            dd.depHour    = pick.depHour;
            dd.bmHour     = pick.bmHour;
            dd.bmHeightM  = pick.bmHeightM;
            dd.eligible   = true;
        } else if (hasRejected) {
            dd.coeff      = bestRejSlot.coeff;
            dd.stars      = 0;
            dd.weatherWmo = bestRejSlot.weatherWmo;
            dd.avgWindKmh = outingAvgWindKmh(dIdx, bestRejSlot.depHour, bestRejSlot.bmHour + 0.5f,
                                             weather, weatherFresh);
            dd.status     = bestRejStatus;
            dd.depHour    = bestRejSlot.depHour;
            dd.bmHour     = bestRejSlot.bmHour;
            dd.bmHeightM  = bestRejSlot.bmHeightM;
            dd.eligible   = false;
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

    // Build final list targeting AT LEAST 2 slots within 5 days (capped at COQUES_MAX_SLOTS = 3).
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

static void evaluateBestBoatTour(TideSnapshot& snap, const WeatherCache* weather,
                                 bool weatherFresh) {
    BoatTourSlot& best = snap.portPouliguen.bestTour3h;
    best = {};
    for (int i = 0; i < DETAIL_PLAN_DAYS; ++i) {
        snap.boatDays[i] = {};
    }

    constexpr float thr = PORT_POULIGUEN_MIN_HEIGHT_M;
    float bestScore = -99999.0f;
    bool hadAnyTideWindow = false;

    for (int dIdx = 0; dIdx < ACTIVITY_PLAN_DAYS; ++dIdx) {
        const CompactTideDayMeta& d = snap.days[dIdx];
        BoatDayDetail& bd = snap.boatDays[dIdx];
        bd.dayIdx  = static_cast<uint8_t>(dIdx);
        bd.month   = d.month;
        bd.day     = d.day;
        bd.weekday = d.weekday;
        bd.avgWaveM = -1.0f;
        bd.status   = 1; // Default: Pas de 3h

        const float minDayStart = (dIdx == 0)
                                      ? fmaxf(d.sunriseLocalH, snap.nowLocalHour + 0.5f)
                                      : d.sunriseLocalH;

        bool  foundDaySafe = false;
        float bestDayScore = -99999.0f;
        bool  hasDayRej    = false;
        BoatDayDetail dayRej = bd;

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

                // First check if a >=3h daylight window exists at all (today past check too)
                const float rawDayStart = fmaxf(openH, d.sunriseLocalH);
                const float rawDayEnd   = fminf(closeH, d.sunsetLocalH);
                if (dIdx == 0 && (rawDayEnd - rawDayStart) >= 3.0f &&
                    (rawDayEnd - minDayStart) < 3.0f && !hasDayRej) {
                    hasDayRej    = true;
                    dayRej.status = 5; // Passee
                }

                const float effStart = fmaxf(openH, minDayStart);
                const float rawEnd   = rawDayEnd;
                if ((rawEnd - effStart) < 3.0f) continue;

                // At least 3h; if tide allows more, extend up to closeH - 30min buffer (capped at sunset)
                const float bufferedClose = closeH - 0.5f;
                float endH = fminf(d.sunsetLocalH, fmaxf(effStart + 3.0f, bufferedClose));
                endH = fminf(endH, rawEnd);

                // Round to clean 5-minute marks without dropping below 3h if avoidable
                float rStart = ceilTo5Min(effStart);
                float rEnd   = floorTo5Min(endH);
                if ((rEnd - rStart) < 3.0f - 0.01f) {
                    rStart = constrain(roundTo5Min(effStart), openH, rawEnd);
                    rEnd   = constrain(roundTo5Min(endH), rStart, rawEnd);
                }
                const float durH = rEnd - rStart;
                if (durH < 2.95f) continue;

                hadAnyTideWindow = true;

                const uint8_t maxWmo  = outingMaxWmo(dIdx, rStart, rEnd, weather, weatherFresh);
                const uint8_t avgWind = outingAvgWindKmh(dIdx, rStart, rEnd, weather, weatherFresh);
                const float   avgWave = outingAvgWaveM(dIdx, rStart, rEnd, weather, weatherFresh);
                const bool    isDry   = !isRainyWmo(maxWmo);

                // Safety gates for calm recreational small-boat outing
                uint8_t rejStatus = 0;
                if (weatherFresh) {
                    if (avgWave >= 0.0f && avgWave > BOAT_MAX_SAFE_WAVE_M) {
                        rejStatus = 4; // Houle > 1.2m
                    } else if (avgWind > BOAT_MAX_SAFE_WIND_KMH) {
                        rejStatus = 3; // Vent > 30 km/h
                    } else if (maxWmo >= 63) {
                        rejStatus = 2; // Pluie modérée / forte
                    }
                }

                if (rejStatus != 0) {
                    if (!hasDayRej || !foundDaySafe) {
                        hasDayRej         = true;
                        dayRej.startHour  = rStart;
                        dayRej.endHour    = rEnd;
                        dayRej.avgWindKmh = avgWind;
                        dayRej.avgWaveM   = avgWave;
                        dayRej.maxWmo     = maxWmo;
                        dayRej.status     = rejStatus;
                    }
                    continue;
                }

                // Motorboat strongly prefers calm wind (<16-18 km/h) and low swell (<0.9 m)
                float score = (isDry ? 60.0f : 0.0f)
                            + ((weatherFresh && maxWmo <= 2) ? 18.0f : 0.0f)
                            + fminf(durH - 3.0f, 3.0f) * 3.0f
                            - static_cast<float>(dIdx) * 1.2f;
                if (weatherFresh && avgWind > 0) {
                    if (avgWind <= 15)                      score += 28.0f;
                    else if (avgWind <= 18)                 score += 20.0f;
                    else if (avgWind <= 24)                 score += 6.0f;
                    else                                    score -= static_cast<float>(avgWind - 24) * 3.0f;
                }
                if (weatherFresh && avgWave >= 0.0f) {
                    if (avgWave <= 0.6f)      score += 22.0f;
                    else if (avgWave <= 0.9f) score += 12.0f;
                    else                      score += 2.0f;
                }

                if (!foundDaySafe || score > bestDayScore) {
                    foundDaySafe  = true;
                    bestDayScore  = score;
                    bd.startHour  = rStart;
                    bd.endHour    = rEnd;
                    bd.avgWindKmh = avgWind;
                    bd.avgWaveM   = avgWave;
                    bd.maxWmo     = maxWmo;
                    bd.status     = isDry ? 0 : 2;
                    bd.eligible   = true;
                }

                if (!best.valid || score > bestScore) {
                    bestScore       = score;
                    best.dayIdx     = static_cast<uint8_t>(dIdx);
                    best.month      = d.month;
                    best.day        = d.day;
                    best.weekday    = d.weekday;
                    best.startHour  = rStart;
                    best.endHour    = rEnd;
                    best.avgWindKmh = avgWind;
                    best.avgWaveM   = avgWave;
                    best.maxWmo     = maxWmo;
                    best.dryWeather = isDry;
                    best.valid      = true;
                }
            }
        }

        if (!foundDaySafe) {
            if (hasDayRej) {
                dayRej.portWinCount = bd.portWinCount;
                for (int p = 0; p < 3; ++p) dayRej.portWins[p] = bd.portWins[p];
                bd = dayRej;
            }
            if (bd.avgWindKmh == 0 && weatherFresh) {
                bd.avgWindKmh = outingAvgWindKmh(dIdx, 10.0f, 16.0f, weather, weatherFresh);
                bd.maxWmo     = outingMaxWmo(dIdx, 10.0f, 16.0f, weather, weatherFresh);
            }
            if (bd.avgWaveM < 0.0f && weatherFresh) {
                bd.avgWaveM = outingAvgWaveM(dIdx, 10.0f, 16.0f, weather, weatherFresh);
            }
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

    float bestScore = -99999.0f;
    bool hadAnyTideWindow = false;

    for (int dIdx = 0; dIdx < ACTIVITY_PLAN_DAYS; ++dIdx) {
        const CompactTideDayMeta& d = snap.days[dIdx];
        HobieDayDetail& hd = snap.hobieDays[dIdx];
        hd.dayIdx   = static_cast<uint8_t>(dIdx);
        hd.month    = d.month;
        hd.day      = d.day;
        hd.weekday  = d.weekday;
        hd.avgWaveM = -1.0f;
        hd.status   = 2; // Default: Hors jour

        const float minDayStart = (dIdx == 0)
                                      ? fmaxf(d.sunriseLocalH, snap.nowLocalHour + 0.5f)
                                      : d.sunriseLocalH;

        bool  foundDaySafe = false;
        float bestDayScore = -99999.0f;
        bool  hasDayRej    = false;
        uint8_t bestRejPrio = 0;
        HobieDayDetail dayRej = hd;

        for (int e = 0; e < d.numEvents; ++e) {
            const CompactTideEvent& ev = d.events[e];
            if (!ev.isHigh) continue;

            // Scan 2h windows centered around Pleine Mer [pm - 1.5h .. pm - 0.5h]
            for (float offset = -1.5f; offset <= -0.49f; offset += 0.25f) {
                const float tStart = roundTo5Min(ev.localHour + offset);
                const float tEnd   = tStart + 2.0f;

                const float hStart = approxDayHeight(snap, dIdx, tStart);
                const float hEnd   = approxDayHeight(snap, dIdx, tEnd);
                const float minH   = fminf(hStart, hEnd);

                // Water must remain almost high at both departure and return to avoid rolling on beach
                if (minH < (ev.heightM - 0.70f)) continue;

                const uint8_t maxWmo  = outingMaxWmo(dIdx, tStart, tEnd, weather, weatherFresh);
                const uint8_t avgWind = outingAvgWindKmh(dIdx, tStart, tEnd, weather, weatherFresh);
                const float   avgWave = outingAvgWaveM(dIdx, tStart, tEnd, weather, weatherFresh);
                const bool    isDry   = !isRainyWmo(maxWmo);

                uint8_t rejStatus = 0;
                uint8_t rejPrio   = 0;
                if (tStart < d.sunriseLocalH || tEnd > d.sunsetLocalH) {
                    rejStatus = 2; // Hors jour
                    rejPrio   = 1;
                } else if (dIdx == 0 && tStart < minDayStart) {
                    rejStatus = 6; // Passee
                    rejPrio   = 1;
                } else if (tStart < COQUES_LUNCH_END_H && tEnd > COQUES_LUNCH_START_H) {
                    rejStatus = 1; // Repas 12h-14h
                    rejPrio   = 2;
                } else {
                    hadAnyTideWindow = true;
                    if (weatherFresh) {
                        if (avgWave >= 0.0f && avgWave > HOBIE_MAX_SAFE_WAVE_M) {
                            rejStatus = 5; // Houle > 1.4m
                            rejPrio   = 4;
                        } else if (avgWind > HOBIE_MAX_SAFE_WIND_KMH) {
                            rejStatus = 4; // Vent > 35 km/h
                            rejPrio   = 4;
                        } else if (maxWmo >= 63) {
                            rejStatus = 3; // Pluie
                            rejPrio   = 3;
                        }
                    }
                }

                if (rejStatus != 0) {
                    if (!foundDaySafe && (!hasDayRej || rejPrio > bestRejPrio ||
                                          (rejPrio == bestRejPrio && minH > dayRej.minHeightM))) {
                        hasDayRej         = true;
                        bestRejPrio       = rejPrio;
                        dayRej.pmHour     = ev.localHour;
                        dayRej.startHour  = tStart;
                        dayRej.endHour    = tEnd;
                        dayRej.minHeightM = minH;
                        dayRej.avgWindKmh = avgWind;
                        dayRej.avgWaveM   = avgWave;
                        dayRej.maxWmo     = maxWmo;
                        dayRej.status     = rejStatus;
                    }
                    continue;
                }

                float score = (isDry ? 65.0f : 0.0f)
                            + ((weatherFresh && maxWmo <= 2) ? 18.0f : 0.0f)
                            + minH * 3.5f
                            - static_cast<float>(dIdx) * 1.2f;

                // Hobie Cat sweet spot: 12..26 km/h sailing breeze, skip > 35 km/h
                if (weatherFresh && avgWind > 0) {
                    if (avgWind >= HOBIE_MIN_IDEAL_WIND_KMH &&
                        avgWind <= HOBIE_MAX_IDEAL_WIND_KMH) {
                        score += 26.0f;
                    } else if (avgWind >= 8 && avgWind < HOBIE_MIN_IDEAL_WIND_KMH) {
                        score += 12.0f;
                    } else if (avgWind > HOBIE_MAX_IDEAL_WIND_KMH && avgWind <= 32) {
                        score += 8.0f;
                    } else if (avgWind < 8) {
                        score -= 6.0f;
                    } else {
                        score -= 10.0f;
                    }
                }
                if (weatherFresh && avgWave >= 0.0f) {
                    if (avgWave <= 0.9f)      score += 12.0f;
                    else if (avgWave <= 1.2f) score += 4.0f;
                    else                      score -= 8.0f;
                }

                if (!foundDaySafe || score > bestDayScore) {
                    foundDaySafe  = true;
                    bestDayScore  = score;
                    hd.pmHour     = ev.localHour;
                    hd.startHour  = tStart;
                    hd.endHour    = tEnd;
                    hd.minHeightM = minH;
                    hd.avgWindKmh = avgWind;
                    hd.avgWaveM   = avgWave;
                    hd.maxWmo     = maxWmo;
                    hd.status     = isDry ? 0 : 3;
                    hd.eligible   = true;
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
                    best.avgWaveM   = avgWave;
                    best.maxWmo     = maxWmo;
                    best.dryWeather = isDry;
                    best.valid      = true;
                }
            }
        }

        if (!foundDaySafe && hasDayRej) {
            hd = dayRej;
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
