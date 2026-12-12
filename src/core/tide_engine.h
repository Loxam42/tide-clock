#pragma once

#include <Arduino.h>
#include <time.h>

struct WeatherCache;

static constexpr int TIDE_SAMPLES_PER_DAY = 96; // 15-min resolution
static constexpr int TIDE_DAYS_WINDOW     = 7;  // [0]=Today .. [6]=Today+6
static constexpr int COQUES_MAX_SLOTS     = 5;

struct CompactTideEvent {
    float localHour; // 0.0 .. 24.0
    float heightM;   // SHOM chart datum height (metres)
    bool  isHigh;    // true = Pleine Mer, false = Basse Mer
};

struct CompactTideDayMeta {
    int16_t          year;
    uint8_t          month;
    uint8_t          day;
    uint8_t          weekday;   // 0=Dimanche .. 6=Samedi
    uint8_t          numEvents;
    uint8_t          amCoeff;
    uint8_t          pmCoeff;
    float            sunriseLocalH;
    float            sunsetLocalH;
    CompactTideEvent events[4];
};

struct CoquesSlot {
    uint8_t dayIdx;     // 0=Today .. 6=J+6
    int16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t weekday;
    uint8_t coeff;
    float   depHour;    // BM - 30 min
    float   bmHour;
    float   bmHeightM;
    bool    isBest;
};

struct CoquesPlan {
    CoquesSlot slots[COQUES_MAX_SLOTS];
    uint8_t    count;
    int8_t     bestIndex;      // Index into slots[], or -1 if none
    bool       hasHighCoeff;   // True if bestIndex has coeff >= COQUES_MIN_GOOD_COEFF
    bool       todayIsBest;    // True if the winning slot is Today
    float      todayBestDepHour;
};

struct TideSnapshot {
    CompactTideDayMeta days[TIDE_DAYS_WINDOW];
    float              todaySamples[TIDE_SAMPLES_PER_DAY];
    float              tomorrowSamples[TIDE_SAMPLES_PER_DAY];
    float              nowLocalHour;
    float              currentHeightM;
    bool               isRising;
    uint8_t            currentCoeff;
    float              minHeightM; // Across Today for clean curve scaling
    float              maxHeightM;
    CoquesPlan         coques;
    bool               valid;
};

// Computes (or restores from RTC Slow RAM cache) 7 days of tides starting Today
// plus Today/Tomorrow 96-pt curves, and evaluates chronological Coques outings
// (excluding lunch overlap 12h-14h and rainy hourly forecast windows).
bool computeOrLoadTides(time_t nowUtc, const WeatherCache* weather,
                        bool weatherFresh, TideSnapshot& out);

// Formats a decimal hour (e.g. 14.75) as "14h45".
void formatFrenchHour(float localHour, char* buf, size_t bufLen);
