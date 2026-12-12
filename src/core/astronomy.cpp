#include "astronomy.h"
#include "config.h"

#include <SolarCalculator.h>
#include <math.h>

// Returns local UTC offset in hours (e.g. +1.0 CET winter, +2.0 CEST summer)
static double localUtcOffsetHours(time_t nowUtc) {
    struct tm tmLoc = {};
    struct tm tmUtc = {};
    localtime_r(&nowUtc, &tmLoc);
    gmtime_r(&nowUtc, &tmUtc);

    int dayDiff = tmLoc.tm_yday - tmUtc.tm_yday;
    if (dayDiff > 1)  dayDiff = -1; // Year wrap Dec 31 -> Jan 1
    if (dayDiff < -1) dayDiff = 1;

    const int locMins = dayDiff * 1440 + tmLoc.tm_hour * 60 + tmLoc.tm_min;
    const int utcMins = tmUtc.tm_hour * 60 + tmUtc.tm_min;
    return static_cast<double>(locMins - utcMins) / 60.0;
}

static const char* phaseFractionToFrenchName(float frac) {
    if (frac < 0.0625f || frac >= 0.9375f) return "Nouvelle lune";
    if (frac < 0.1875f) return "Premier croissant";
    if (frac < 0.3125f) return "Premier quartier";
    if (frac < 0.4375f) return "Gibbeuse croissante";
    if (frac < 0.5625f) return "Pleine lune";
    if (frac < 0.6875f) return "Gibbeuse décroissante";
    if (frac < 0.8125f) return "Dernier quartier";
    return "Dernier croissant";
}

void computeAstronomy(time_t nowUtc, AstronomyData& out) {
    out = {};

    struct tm tmLocal = {};
    localtime_r(&nowUtc, &tmLocal);
    const int year  = tmLocal.tm_year + 1900;
    const int month = tmLocal.tm_mon + 1;
    const int day   = tmLocal.tm_mday;

    double transitUtc = 0.0;
    double sunriseUtc = 0.0;
    double sunsetUtc  = 0.0;
    calcSunriseSunset(year, month, day,
                      LA_BAULE_LAT, LA_BAULE_LON,
                      transitUtc, sunriseUtc, sunsetUtc);

    if (!isnan(sunriseUtc) && !isnan(sunsetUtc)) {
        const double tzOffset = localUtcOffsetHours(nowUtc);
        double sr = sunriseUtc + tzOffset;
        double ss = sunsetUtc + tzOffset;
        while (sr < 0.0) sr += 24.0;
        while (sr >= 24.0) sr -= 24.0;
        while (ss < 0.0) ss += 24.0;
        while (ss >= 24.0) ss -= 24.0;

        out.sunriseLocalH = static_cast<float>(sr);
        out.sunsetLocalH  = static_cast<float>(ss);
        out.daylightH     = static_cast<float>((ss >= sr) ? (ss - sr) : (ss + 24.0 - sr));
        out.sunValid      = true;
    } else {
        out.sunValid = false;
    }

    // Synodic lunar phase relative to New Moon 2000-01-06 18:14:00 UTC (epoch 947182440)
    static constexpr double kRefNewMoonEpoch = 947182440.0;
    static constexpr double kSynodicMonth    = 29.530588853;

    const double daysSince = (static_cast<double>(nowUtc) - kRefNewMoonEpoch) / 86400.0;
    double cycles = daysSince / kSynodicMonth;
    cycles -= floor(cycles);
    if (cycles < 0.0) cycles += 1.0;

    out.moonPhaseFrac = static_cast<float>(cycles);
    out.moonAgeDays   = static_cast<float>(cycles * kSynodicMonth);
    out.moonWaxing    = (cycles < 0.5);

    const double illum = 0.5 * (1.0 - cos(2.0 * M_PI * cycles));
    out.moonIllumPct   = static_cast<uint8_t>(constrain(static_cast<int>(round(illum * 100.0)), 0, 100));
    out.moonPhaseNameFR = phaseFractionToFrenchName(out.moonPhaseFrac);
}
