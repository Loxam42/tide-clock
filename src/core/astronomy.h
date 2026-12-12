#pragma once

#include <Arduino.h>
#include <time.h>

struct AstronomyData {
    float sunriseLocalH;
    float sunsetLocalH;
    bool  sunValid;
};

// Returns local UTC offset in hours (e.g. +1.0 CET winter, +2.0 CEST summer)
// for the given UTC epoch.
double getLocalUtcOffsetHours(time_t utcEpoch);

// Computes sunrise and sunset (local hours 0..24) for any calendar date.
bool computeSunForDate(int year, int month, int day, double utcOffsetHours,
                       float& sunriseLocalH, float& sunsetLocalH);

// Computes today's sunrise & sunset 100% offline for La Baule.
void computeAstronomy(time_t nowUtc, AstronomyData& out);
