#pragma once

#include <Arduino.h>
#include <time.h>

static constexpr int TIDE_SAMPLES_PER_DAY = 96; // 15-min resolution (matches Tides.h)
static constexpr int TIDE_DAYS_WINDOW     = 5;  // [0]=Yesterday, [1]=Today, [2..4]=Next 3 days

struct CompactTideEvent {
    float localHour; // 0.0 .. 24.0
    float heightM;   // SHOM chart datum height (metres)
    bool  isHigh;    // true = Pleine Mer, false = Basse Mer
};

struct CompactTideDay {
    int16_t          year;
    uint8_t          month;
    uint8_t          day;
    uint8_t          weekday;   // 0=Dimanche .. 6=Samedi
    uint8_t          numEvents;
    uint8_t          amCoeff;
    uint8_t          pmCoeff;
    CompactTideEvent events[4];
    float            samples[TIDE_SAMPLES_PER_DAY];
};

struct TideSnapshot {
    CompactTideDay   days[TIDE_DAYS_WINDOW];
    float            nowLocalHour;
    float            currentHeightM;
    bool             isRising;
    float            progressPct;        // 0..100% between prev & next extremum
    CompactTideEvent nextHigh;
    bool             nextHighIsTomorrow;
    bool             hasNextHigh;
    CompactTideEvent nextLow;
    bool             nextLowIsTomorrow;
    bool             hasNextLow;
    uint8_t          currentCoeff;       // Active AM or PM French coefficient
    float            minHeightM;         // Min across days[0..2] for graph scaling
    float            maxHeightM;         // Max across days[0..2] for graph scaling
    bool             valid;
};

// Computes (or restores from RTC Slow RAM cache) 5 days of tides centered around
// today (-1..+3 days), and updates instantaneous height/direction/next events.
bool computeOrLoadTides(time_t nowUtc, TideSnapshot& out);

// Formats a decimal hour (e.g. 14.75) as "14h45".
void formatFrenchHour(float localHour, char* buf, size_t bufLen);
