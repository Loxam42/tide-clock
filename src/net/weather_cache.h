#pragma once

#include <Arduino.h>
#include <time.h>

static constexpr int WEATHER_FORECAST_DAYS = 4; // [0]=Today, [1..3]=Next 3 days

struct DailyWeather {
    char    dateIso[11];     // "YYYY-MM-DD"
    float   tempMinC;
    float   tempMaxC;
    float   windMaxKmh;
    uint8_t precipProbPct;
    uint8_t wmoCode;
};

struct WeatherCache {
    uint32_t     magic;
    uint16_t     version;
    bool         valid;
    time_t       fetchedAtUtc;

    // Current weather
    float        tempC;
    float        windKmh;
    float        windGustKmh;
    int16_t      windDirDeg;
    uint8_t      wmoCode;

    // Today's 24 hourly points (00h..23h local) for sinusoid weather bar
    int8_t       hourlyTempC[24];
    uint8_t      hourlyWmo[24];
    bool         hourlyValid;

    // 7-day hourly weather codes, wind speeds & wind directions (Today..J+6)
    uint8_t      hourlyWmo7d[7][24];
    uint8_t      hourlyWind7d[7][24];
    uint8_t      hourlyWindDir8_7d[7][24]; // 0..7 (N..NO), 255=unknown
    bool         hourly7dValid;

    // 48h heavy-rain runoff check (past 2 days precipitation sum)
    float        rainPast48hMm;
    bool         rainAlert48h;

    // Open-Meteo Marine API
    float        seaTempC;
    float        waveHeightM;
    bool         marineValid;
    uint8_t      hourlyWaveDm7d[7][24]; // Hourly wave_height in decimetres (12 = 1.2m)
    bool         marine7dValid;

    // ARS Pays de la Loire & Préfecture 44 restrictions (updated daily via GitHub Action)
    uint8_t      arsLevel;       // 0=OK/Silent, 1=Tolérée, 2=Déconseillée, 3=Interdite/Fermée
    uint16_t     arsEcoli;       // Latest ARS E. coli CFU/100g (0 = unavailable)
    char         arsAdvice[40];
    char         arsDetail[96];
    time_t       arsFetchedAtUtc;

    // Multi-day forecast ([0]=Today, [1..3]=Next 3 days)
    DailyWeather days[WEATHER_FORECAST_DAYS];
};

struct SyncResult {
    bool wifiConnected;
    bool ntpSynced;
    bool weatherUpdated;
    bool marineUpdated;
    bool arsUpdated;
};

bool loadWeatherCache(WeatherCache& out);
bool saveWeatherCache(const WeatherCache& in);

bool hasStoredWifiCredentials();
bool getStoredWifiSsid(char* outSsid, size_t maxLen);
void markWifiConfigured(bool configured);
void forgetWifiCredentials();

SyncResult performOnlineSync(WeatherCache& cache, bool keepWifiConnected = false);
void wifiDisconnectAndOff();

const char* wmoToFrenchLabel(uint8_t code);
const char* degToFrenchCompass(int16_t deg);
const char* windOctantToFrench(uint8_t oct);
bool        isRainyWmo(uint8_t code);
