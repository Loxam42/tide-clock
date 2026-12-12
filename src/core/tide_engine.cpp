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

static constexpr uint32_t TIDE_CACHE_MAGIC = 0x54494432; // "TID2"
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

static bool hasRainDuringOuting(int dayIdx, float depH, float bmH,
                                const WeatherCache* weather, bool weatherFresh) {
    if (!weatherFresh || !weather || !weather->hourly7dValid) return false;
    if (dayIdx < 0 || dayIdx >= 7) return false;

    const int hStart = constrain(static_cast<int>(floorf(depH)), 0, 23);
    const int hEnd   = constrain(static_cast<int>(ceilf(bmH + 0.5f)), hStart, 23);
    for (int h = hStart; h <= hEnd; ++h) {
        if (isRainyWmo(weather->hourlyWmo7d[dayIdx][h])) {
            return true;
        }
    }
    return false;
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

    for (int dIdx = 0; dIdx < TIDE_DAYS_WINDOW; ++dIdx) {
        const CompactTideDayMeta& d = snap.days[dIdx];
        bool  foundDayBest = false;
        float bestDayScore = -9999.0f;
        CoquesSlot bestDaySlot = {};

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
            // Exclude if rain is forecasted during the fishing outing
            if (hasRainDuringOuting(dIdx, depH, bmH, weather, weatherFresh)) {
                continue;
            }
            // Require sufficient daylight to walk out and return safely
            if (depH < (d.sunriseLocalH - 0.15f) ||
                (bmH + COQUES_RETURN_MARGIN_H) > d.sunsetLocalH) {
                continue;
            }

            const uint8_t coeff = (bmH < 12.0f)
                                      ? (d.amCoeff > 0 ? d.amCoeff : d.pmCoeff)
                                      : (d.pmCoeff > 0 ? d.pmCoeff : d.amCoeff);

            // Score by coefficient + small daylight comfort bonus
            const float daylightMargin = min(depH - d.sunriseLocalH,
                                             d.sunsetLocalH - (bmH + COQUES_RETURN_MARGIN_H));
            const float sc = static_cast<float>(coeff) + min(daylightMargin, 2.0f) * 1.5f;

            if (!foundDayBest || sc > bestDayScore) {
                foundDayBest          = true;
                bestDayScore          = sc;
                bestDaySlot.dayIdx    = static_cast<uint8_t>(dIdx);
                bestDaySlot.year      = d.year;
                bestDaySlot.month     = d.month;
                bestDaySlot.day       = d.day;
                bestDaySlot.weekday   = d.weekday;
                bestDaySlot.coeff     = coeff;
                bestDaySlot.depHour   = depH;
                bestDaySlot.bmHour    = bmH;
                bestDaySlot.bmHeightM = ev.heightM;
                bestDaySlot.isBest    = false;
            }
        }

        if (foundDayBest) {
            if (bestDaySlot.coeff >= COQUES_MIN_GOOD_COEFF) {
                goodPool[goodCount++] = { bestDaySlot, bestDayScore };
            } else {
                fallbackPool[fallbackCount++] = { bestDaySlot, bestDayScore };
            }
        }
    }

    const Candidate* chosenPool = (goodCount > 0) ? goodPool : fallbackPool;
    const int chosenCount = (goodCount > 0) ? goodCount : fallbackCount;
    plan.hasHighCoeff = (goodCount > 0);

    // Keep chronological order (already iterating dIdx = 0..6), cap at COQUES_MAX_SLOTS
    const int outCount = min(chosenCount, COQUES_MAX_SLOTS);
    float topScore = -9999.0f;
    int8_t topIdx = -1;

    for (int i = 0; i < outCount; ++i) {
        plan.slots[i] = chosenPool[i].slot;
        if (chosenPool[i].score > topScore) {
            topScore = chosenPool[i].score;
            topIdx   = static_cast<int8_t>(i);
        }
    }

    // If a higher-coeff slot was on day 5 or 6 beyond COQUES_MAX_SLOTS, include it too?
    // Check remaining days (if chosenCount > COQUES_MAX_SLOTS) so best of week is never missed.
    for (int i = outCount; i < chosenCount; ++i) {
        if (chosenPool[i].score > topScore && outCount > 0) {
            topScore = chosenPool[i].score;
            plan.slots[outCount - 1] = chosenPool[i].slot;
            topIdx = static_cast<int8_t>(outCount - 1);
        }
    }

    plan.count     = static_cast<uint8_t>(outCount);
    plan.bestIndex = topIdx;
    if (topIdx >= 0) {
        plan.slots[topIdx].isBest = true;
        if (plan.slots[topIdx].dayIdx == 0) {
            plan.todayIsBest      = true;
            plan.todayBestDepHour = plan.slots[topIdx].depHour;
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
