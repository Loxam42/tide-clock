#pragma once

#include <Arduino.h>
#include <time.h>

struct WeatherCache;

static constexpr int TIDE_SAMPLES_PER_DAY = 96; // 15-min resolution
static constexpr int TIDE_DAYS_WINDOW     = 10; // [0]=Today .. [9]=Today+9
static constexpr int COQUES_MAX_SLOTS     = 3;
static constexpr int DETAIL_PLAN_DAYS     = 5;  // 5-day detail cards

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
    uint8_t dayIdx;            // 0=Today .. 9=J+9
    int16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t weekday;
    uint8_t coeff;
    float   depHour;           // Basse mer - 30 min
    float   bmHour;
    float   bmHeightM;
    bool    isBest;
    bool    lightRainFallback; // True if selected only as last-resort drizzle backup
    uint8_t weatherWmo;        // Peak forecast WMO code during outing (0 if unknown / J+7+)
    uint8_t stars;             // 1..3 stars rating condition quality
};

struct CoquesPlan {
    CoquesSlot slots[COQUES_MAX_SLOTS];
    uint8_t    count;
    int8_t     bestIndex;      // Index into slots[], or -1 if none
    bool       hasHighCoeff;   // True if bestIndex has coeff >= COQUES_MIN_GOOD_COEFF
    bool       todayIsBest;    // True if the winning slot is Today
    float      todayBestDepHour;
};

struct BoatTourSlot {
    uint8_t dayIdx;
    uint8_t month;
    uint8_t day;
    uint8_t weekday;
    float   startHour;
    float   endHour;   // >= startHour + 3.0f, up to tide close - 30min buffer (no buffer if <= 3h)
    uint8_t avgWindKmh;
    float   avgWaveM;  // Average swell height (m), or < 0 if unknown
    uint8_t maxWmo;
    bool    dryWeather;
    bool    unsafeWeek; // True if tide windows existed in 5d, but all were unsafe (swell/wind/rain)
    bool    valid;
};

struct HobieCatSlot {
    uint8_t dayIdx;
    uint8_t month;
    uint8_t day;
    uint8_t weekday;
    float   startHour;
    float   endHour;     // startHour + 2.0f around high tide, out of 12h-14h
    float   pmHour;      // Associated Pleine Mer hour
    float   minHeightM;  // Min tide height at start/end (beach launch/return)
    uint8_t avgWindKmh;
    float   avgWaveM;    // Average swell height (m), or < 0 if unknown
    uint8_t maxWmo;
    bool    dryWeather;
    bool    unsafeWeek;  // True if beach-launch windows existed in 5d, but all were unsafe
    bool    valid;
};

struct PortAccessWindow {
    float openHour;             // 0.0..24.0
    float closeHour;            // 0.0..24.0
    bool  startsBeforeMidnight; // true if already open at 00h00
    bool  endsAfterMidnight;    // true if still open at 24h00
};

struct CoquesDayDetail {
    uint8_t dayIdx;
    uint8_t month;
    uint8_t day;
    uint8_t weekday;
    uint8_t coeff;
    uint8_t stars;
    uint8_t weatherWmo;
    uint8_t avgWindKmh;
    uint8_t status; // 0=OK, 1=Passee, 2=Repas 12h-14h, 3=Hors jour, 4=Pluie, 5=Bruine
    float   depHour;
    float   bmHour;
    float   bmHeightM;
    bool    eligible;
    bool    isBestDay;
};

struct BoatDayDetail {
    uint8_t          dayIdx;
    uint8_t          month;
    uint8_t          day;
    uint8_t          weekday;
    uint8_t          portWinCount;
    PortAccessWindow portWins[3];
    float            startHour;
    float            endHour;
    uint8_t          avgWindKmh;
    float            avgWaveM;
    uint8_t          maxWmo;
    uint8_t          status; // 0=OK, 1=Pas de 3h, 2=Pluie, 3=Vent fort, 4=Houle, 5=Passee
    bool             eligible;
    bool             isBestDay;
};

struct HobieDayDetail {
    uint8_t dayIdx;
    uint8_t month;
    uint8_t day;
    uint8_t weekday;
    float   pmHour;
    float   startHour;
    float   endHour;
    float   minHeightM;
    uint8_t avgWindKmh;
    float   avgWaveM;
    uint8_t maxWmo;
    uint8_t status; // 0=OK, 1=Repas, 2=Hors jour, 3=Pluie, 4=Vent fort, 5=Houle, 6=Passee
    bool    eligible;
    bool    isBestDay;
};

struct PortAccessInfo {
    PortAccessWindow windows[3];
    uint8_t          count;
    bool             openNow;
    float            waterAboveSillM;   // max(0, currentHeightM - 1.60m)
    float            nextEventHour;     // Close hour if openNow, else next open hour
    bool             nextEventTomorrow; // True if nextEventHour falls tomorrow
    BoatTourSlot     bestTour3h;        // Best >=3h daylight outing in next 7 days
    bool             valid;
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
    HobieCatSlot       hobieCat;
    PortAccessInfo     portPouliguen;
    CoquesDayDetail    coquesDays[DETAIL_PLAN_DAYS];
    BoatDayDetail      boatDays[DETAIL_PLAN_DAYS];
    HobieDayDetail     hobieDays[DETAIL_PLAN_DAYS];
    bool               valid;
};

// Computes (or restores from RTC Slow RAM cache) 10 days of tides starting Today
// plus Today/Tomorrow 96-pt curves, Port du Pouliguen boat access windows, and
// evaluates chronological Coques outings (targeting at least 2 slots when possible).
bool computeOrLoadTides(time_t nowUtc, const WeatherCache* weather,
                        bool weatherFresh, TideSnapshot& out);

// Formats a decimal hour (e.g. 14.75) as "14h45".
void formatFrenchHour(float localHour, char* buf, size_t bufLen);
