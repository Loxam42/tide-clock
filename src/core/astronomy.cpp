#include "astronomy.h"
#include "config.h"

#include <SolarCalculator.h>
#include <math.h>

double getLocalUtcOffsetHours(time_t utcEpoch) {
    struct tm tmLoc = {};
    struct tm tmUtc = {};
    localtime_r(&utcEpoch, &tmLoc);
    gmtime_r(&utcEpoch, &tmUtc);

    int dayDiff = tmLoc.tm_yday - tmUtc.tm_yday;
    if (dayDiff > 1)  dayDiff = -1;
    if (dayDiff < -1) dayDiff = 1;

    const int locMins = dayDiff * 1440 + tmLoc.tm_hour * 60 + tmLoc.tm_min;
    const int utcMins = tmUtc.tm_hour * 60 + tmUtc.tm_min;
    return static_cast<double>(locMins - utcMins) / 60.0;
}

bool computeSunForDate(int year, int month, int day, double utcOffsetHours,
                       float& sunriseLocalH, float& sunsetLocalH) {
    double transitUtc = 0.0;
    double sunriseUtc = 0.0;
    double sunsetUtc  = 0.0;
    calcSunriseSunset(year, month, day,
                      LA_BAULE_LAT, LA_BAULE_LON,
                      transitUtc, sunriseUtc, sunsetUtc);

    if (isnan(sunriseUtc) || isnan(sunsetUtc)) {
        sunriseLocalH = 8.0f;
        sunsetLocalH  = 18.0f;
        return false;
    }

    double sr = sunriseUtc + utcOffsetHours;
    double ss = sunsetUtc + utcOffsetHours;
    while (sr < 0.0)   sr += 24.0;
    while (sr >= 24.0) sr -= 24.0;
    while (ss < 0.0)   ss += 24.0;
    while (ss >= 24.0) ss -= 24.0;

    sunriseLocalH = static_cast<float>(sr);
    sunsetLocalH  = static_cast<float>(ss);
    return true;
}

void computeAstronomy(time_t nowUtc, AstronomyData& out) {
    out = {};
    struct tm tmLocal = {};
    localtime_r(&nowUtc, &tmLocal);
    const double tzOff = getLocalUtcOffsetHours(nowUtc);
    out.sunValid = computeSunForDate(tmLocal.tm_year + 1900,
                                     tmLocal.tm_mon + 1,
                                     tmLocal.tm_mday,
                                     tzOff,
                                     out.sunriseLocalH,
                                     out.sunsetLocalH);
}
