#pragma once

#include <Arduino.h>
#include <time.h>

struct AstronomyData {
    float       sunriseLocalH;
    float       sunsetLocalH;
    float       daylightH;
    bool        sunValid;

    float       moonAgeDays;     // 0 .. 29.53
    float       moonPhaseFrac;   // 0.0 = New, 0.5 = Full, 1.0 = New
    uint8_t     moonIllumPct;    // 0 .. 100%
    bool        moonWaxing;
    const char* moonPhaseNameFR;
};

// Computes sunrise, sunset, daylight duration, and moon phase/illumination
// 100% offline for La Baule using SolarCalculator and synodic ephemeris.
void computeAstronomy(time_t nowUtc, AstronomyData& out);
