#include "tide_engine.h"
#include "StationConfig.h"
#include "config.h"

#include <Tides.h>
#include <esp_task_wdt.h>
#include <math.h>
#include <stdlib.h>

// Cache 5 days of precomputed tides in ESP32-S3 RTC Slow RAM (~2.3 KB total)
// so 30-min wakes only recalculate instantaneous height & progress in <1 ms!
struct RtcTideCache {
    uint32_t       magic;
    int16_t        year;
    uint8_t        month;
    uint8_t        day;
    CompactTideDay days[TIDE_DAYS_WINDOW];
};

static constexpr uint32_t TIDE_CACHE_MAGIC = 0x54494431; // "TID1"
RTC_DATA_ATTR static RtcTideCache s_rtcTideCache = {};

static float interpolateDaySample(const CompactTideDay& d, float localHour) {
    float h = localHour;
    while (h < 0.0f) h += 24.0f;
    while (h >= 24.0f) h -= 24.0f;

    const float pos = h * (TIDE_SAMPLES_PER_DAY / 24.0f);
    int idx0 = static_cast<int>(floorf(pos));
    if (idx0 < 0) idx0 = 0;
    if (idx0 >= TIDE_SAMPLES_PER_DAY) idx0 = TIDE_SAMPLES_PER_DAY - 1;
    const int idx1 = (idx0 + 1 < TIDE_SAMPLES_PER_DAY) ? (idx0 + 1) : idx0;
    const float frac = pos - static_cast<float>(idx0);
    return d.samples[idx0] * (1.0f - frac) + d.samples[idx1] * frac;
}

static void populateDay(int y, int m, int d, int wday, CompactTideDay& dst) {
    dst.year    = static_cast<int16_t>(y);
    dst.month   = static_cast<uint8_t>(m);
    dst.day     = static_cast<uint8_t>(d);
    dst.weekday = static_cast<uint8_t>(wday);

    // Tides.cpp's getFranceTimezoneOffset() calls mktime() assuming TZ=UTC.
    // Temporarily force TZ=UTC0 around tides() and restore POSIX_TZ immediately.
    setenv("TZ", "UTC0", 1);
    tzset();
    const TideInfo ti = tides(y, m, d);
    setenv("TZ", POSIX_TZ, 1);
    tzset();

    dst.numEvents = static_cast<uint8_t>(min(ti.numEvents, 4));
    dst.amCoeff   = static_cast<uint8_t>(constrain(ti.morningCoefficient, 0, 120));
    dst.pmCoeff   = static_cast<uint8_t>(constrain(ti.afternoonCoefficient, 0, 120));

    for (int i = 0; i < dst.numEvents; ++i) {
        dst.events[i].localHour = ti.events[i].time;
        dst.events[i].heightM   = static_cast<float>(ti.events[i].amplitude) + TIDE_Z0_SHOM_OFFSET_M;
        dst.events[i].isHigh    = ti.events[i].isPeak;
    }

    for (int i = 0; i < TIDE_SAMPLES_PER_DAY; ++i) {
        dst.samples[i] = static_cast<float>(ti.amplitudePoints[i]) + TIDE_Z0_SHOM_OFFSET_M;
    }
}

bool computeOrLoadTides(time_t nowUtc, TideSnapshot& out) {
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

        // Anchor at local noon today to step +/- days cleanly across DST transitions
        struct tm noonTm = tmLocal;
        noonTm.tm_hour   = 12;
        noonTm.tm_min    = 0;
        noonTm.tm_sec    = 0;
        noonTm.tm_isdst  = -1;
        const time_t noonToday = mktime(&noonTm);

        for (int offset = -1; offset <= 3; ++offset) {
            esp_task_wdt_reset();
            const time_t target = noonToday + static_cast<time_t>(offset) * 86400;
            struct tm targetTm  = {};
            localtime_r(&target, &targetTm);
            populateDay(targetTm.tm_year + 1900,
                        targetTm.tm_mon + 1,
                        targetTm.tm_mday,
                        targetTm.tm_wday,
                        s_rtcTideCache.days[offset + 1]);
        }

        s_rtcTideCache.magic = TIDE_CACHE_MAGIC;
        s_rtcTideCache.year  = static_cast<int16_t>(todayY);
        s_rtcTideCache.month = static_cast<uint8_t>(todayM);
        s_rtcTideCache.day   = static_cast<uint8_t>(todayD);
    }

    for (int i = 0; i < TIDE_DAYS_WINDOW; ++i) {
        out.days[i] = s_rtcTideCache.days[i];
    }

    // Current local decimal hour & height
    out.nowLocalHour = static_cast<float>(tmLocal.tm_hour) +
                       static_cast<float>(tmLocal.tm_min) / 60.0f +
                       static_cast<float>(tmLocal.tm_sec) / 3600.0f;

    const CompactTideDay& yesterday = out.days[0];
    const CompactTideDay& today     = out.days[1];
    const CompactTideDay& tomorrow  = out.days[2];

    out.currentHeightM = interpolateDaySample(today, out.nowLocalHour);

    // Determine rising/falling slope across +/-15 min
    const float prevH = (out.nowLocalHour >= 0.25f)
                            ? interpolateDaySample(today, out.nowLocalHour - 0.25f)
                            : interpolateDaySample(yesterday, 24.0f + out.nowLocalHour - 0.25f);
    const float nextH = (out.nowLocalHour < 23.75f)
                            ? interpolateDaySample(today, out.nowLocalHour + 0.25f)
                            : interpolateDaySample(tomorrow, out.nowLocalHour + 0.25f - 24.0f);
    out.isRising = (nextH >= prevH);

    // Find immediate previous & next extrema (for progress bar) and next High/Low
    bool   foundPrev = false;
    float  prevRelH  = -24.0f;
    bool   foundNext = false;
    float  nextRelH  = 48.0f;

    for (int dIdx = 0; dIdx <= 2; ++dIdx) {
        const float dayBase = static_cast<float>(dIdx - 1) * 24.0f;
        const CompactTideDay& dayRef = out.days[dIdx];
        for (int e = 0; e < dayRef.numEvents; ++e) {
            const float relH = dayBase + dayRef.events[e].localHour;
            if (relH <= out.nowLocalHour) {
                if (!foundPrev || relH > prevRelH) {
                    foundPrev = true;
                    prevRelH  = relH;
                }
            } else {
                if (!foundNext || relH < nextRelH) {
                    foundNext = true;
                    nextRelH  = relH;
                }
                if (dayRef.events[e].isHigh && !out.hasNextHigh) {
                    out.hasNextHigh        = true;
                    out.nextHigh           = dayRef.events[e];
                    out.nextHighIsTomorrow = (dIdx == 2);
                }
                if (!dayRef.events[e].isHigh && !out.hasNextLow) {
                    out.hasNextLow        = true;
                    out.nextLow           = dayRef.events[e];
                    out.nextLowIsTomorrow = (dIdx == 2);
                }
            }
        }
    }

    if (foundPrev && foundNext && (nextRelH > prevRelH)) {
        out.progressPct = constrain(((out.nowLocalHour - prevRelH) / (nextRelH - prevRelH)) * 100.0f,
                                    0.0f, 100.0f);
    } else {
        out.progressPct = 50.0f;
    }

    // Active French tidal coefficient (AM before 12h, PM from 12h)
    if (out.nowLocalHour < 12.0f) {
        out.currentCoeff = (today.amCoeff > 0) ? today.amCoeff : today.pmCoeff;
    } else {
        out.currentCoeff = (today.pmCoeff > 0) ? today.pmCoeff : today.amCoeff;
    }

    // Graph min/max across days[0..2] (72-hour curve)
    float minH = 99.0f;
    float maxH = -99.0f;
    for (int dIdx = 0; dIdx <= 2; ++dIdx) {
        for (int s = 0; s < TIDE_SAMPLES_PER_DAY; ++s) {
            const float v = out.days[dIdx].samples[s];
            if (v < minH) minH = v;
            if (v > maxH) maxH = v;
        }
    }
    out.minHeightM = (minH < 90.0f) ? minH : 0.0f;
    out.maxHeightM = (maxH > -90.0f) ? maxH : 6.0f;
    out.valid      = true;
    return true;
}

void formatFrenchHour(float localHour, char* buf, size_t bufLen) {
    float h = localHour;
    while (h >= 24.0f) h -= 24.0f;
    while (h < 0.0f) h += 24.0f;
    int hh = static_cast<int>(h);
    int mm = static_cast<int>((h - static_cast<float>(hh)) * 60.0f + 0.5f);
    if (mm >= 60) {
        hh = (hh + 1) % 24;
        mm = 0;
    }
    snprintf(buf, bufLen, "%02dh%02d", hh, mm);
}
