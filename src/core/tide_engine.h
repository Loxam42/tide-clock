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
    float   endHour;   // Longest safe contiguous window >= 2h within daylight & 30m buffered port limits
    uint8_t stars;     // 1..3 stars rating duration + sea state
    uint8_t avgWindKmh;
    uint8_t windDirOct; // 0..7 (N..NO), 255=unknown
    float   avgWaveM;   // Average swell height (m), or < 0 if unknown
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
    uint8_t windDirOct;  // 0..7 (N..NO), 255=unknown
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

struct DayWindSummary {
    uint8_t avgWindKmh;
    uint8_t dirOctant; // 0..7 (N..NO), 255=unknown
};

// Drawback / restriction codes for 5-day detail cards
enum OutingDrawback : uint8_t {
    DRAWBACK_NONE          = 0,
    DRAWBACK_LUNCH         = 1, // Touches 12h-14h
    DRAWBACK_LIGHT_RAIN    = 2, // Bruine / petite averse
    DRAWBACK_HEAVY_RAIN    = 3, // Pluie modérée/forte / orage -> Don't sign
    DRAWBACK_HIGH_WIND     = 4, // Vent excessif -> Don't sign
    DRAWBACK_HIGH_WAVE     = 5, // Houle excessive -> Don't sign
    DRAWBACK_LOW_WIND      = 6, // Vent très faible (Hobie Cat)
    DRAWBACK_NO_DAYLIGHT   = 7, // Strict: aucune fenêtre de jour
    DRAWBACK_PORT_TOO_SHORT = 8 // Strict: port ouvert < 2h de jour (avec marge 30 min)
};

struct CoquesDayDetail {
    uint8_t dayIdx;
    uint8_t month;
    uint8_t day;
    uint8_t weekday;
    uint8_t coeff;
    uint8_t stars;        // 0 = Don't sign, 1..3 = stars
    uint8_t weatherWmo;
    uint8_t avgWindKmh;
    uint8_t windDirOct;   // 0..7 (N..NO), 255=unknown
    uint8_t drawbackCode; // OutingDrawback
    float   depHour;
    float   bmHour;
    float   bmHeightM;
    bool    lunchOverlap;
    bool    alreadyPassed;
    bool    eligible;     // True when daylight + tide ok & not heavy rain (stars >= 1)
    bool    isBestDay;
};

struct BoatDayDetail {
    uint8_t          dayIdx;
    uint8_t          month;
    uint8_t          day;
    uint8_t          weekday;
    uint8_t          portWinCount;
    PortAccessWindow portWins[3];
    uint8_t          stars;        // 0 = Don't sign, 1..3 = stars
    float            startHour;
    float            endHour;
    uint8_t          avgWindKmh;
    uint8_t          windDirOct;   // 0..7 (N..NO), 255=unknown
    float            avgWaveM;
    uint8_t          maxWmo;
    uint8_t          drawbackCode; // OutingDrawback
    bool             alreadyPassed;
    bool             eligible;
    bool             isBestDay;
};

struct HobieDayDetail {
    uint8_t dayIdx;
    uint8_t month;
    uint8_t day;
    uint8_t weekday;
    uint8_t stars;        // 0 = Don't sign, 1..3 = stars
    float   pmHour;
    float   startHour;
    float   endHour;
    float   minHeightM;
    uint8_t avgWindKmh;
    uint8_t windDirOct;   // 0..7 (N..NO), 255=unknown
    float   avgWaveM;
    uint8_t maxWmo;
    uint8_t drawbackCode; // OutingDrawback
    bool    lunchOverlap;
    bool    alreadyPassed;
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
    DayWindSummary     dayWind[DETAIL_PLAN_DAYS];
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
