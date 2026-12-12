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
    float        apparentTempC;
    float        windKmh;
    float        windGustKmh;
    int16_t      windDirDeg;
    uint8_t      wmoCode;
    uint8_t      humidityPct;

    // Multi-day forecast
    DailyWeather days[WEATHER_FORECAST_DAYS];
};

struct SyncResult {
    bool wifiConnected;
    bool ntpSynced;
    bool weatherUpdated;
};

// Load/save cached weather blob from NVS ("meteo" namespace)
bool loadWeatherCache(WeatherCache& out);
bool saveWeatherCache(const WeatherCache& in);

// Track whether Wi-Fi credentials have been configured in NVS
bool hasStoredWifiCredentials();
void markWifiConfigured(bool configured);

// Perform a short, timeout-bounded Wi-Fi connection, NTP->PCF8563 sync,
// and Open-Meteo forecast fetch. If keepWifiConnected is true and Wi-Fi
// connected, leaves Wi-Fi up so caller can run OTA without reconnecting;
// caller must then invoke wifiDisconnectAndOff().
SyncResult performOnlineSync(WeatherCache& cache, bool keepWifiConnected = false);
void wifiDisconnectAndOff();

// French UI helpers for WMO codes & compass directions
const char* wmoToFrenchLabel(uint8_t code);
const char* degToFrenchCompass(int16_t deg);
