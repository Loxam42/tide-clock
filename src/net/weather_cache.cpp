#include "weather_cache.h"
#include "config.h"
#include "hw/rtc_pcf8563.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_task_wdt.h>
#include <esp_wifi.h>
#include <string.h>

static constexpr uint32_t WEATHER_MAGIC   = 0x4C425731; // "LBW1"
static constexpr uint16_t WEATHER_VERSION = 1;
static constexpr const char* NVS_NS_METEO = "meteo";
static constexpr const char* NVS_NS_SYS   = "sys";

bool loadWeatherCache(WeatherCache& out) {
    out = {};
    Preferences prefs;
    if (!prefs.begin(NVS_NS_METEO, true)) return false;
    const size_t sz = prefs.getBytesLength("blob");
    if (sz != sizeof(WeatherCache)) {
        prefs.end();
        return false;
    }
    const size_t readBytes = prefs.getBytes("blob", &out, sizeof(WeatherCache));
    prefs.end();
    if (readBytes != sizeof(WeatherCache) ||
        out.magic != WEATHER_MAGIC ||
        out.version != WEATHER_VERSION ||
        !out.valid) {
        out = {};
        return false;
    }
    return true;
}

bool saveWeatherCache(const WeatherCache& in) {
    WeatherCache copy = in;
    copy.magic   = WEATHER_MAGIC;
    copy.version = WEATHER_VERSION;
    Preferences prefs;
    if (!prefs.begin(NVS_NS_METEO, false)) return false;
    const size_t written = prefs.putBytes("blob", &copy, sizeof(WeatherCache));
    prefs.end();
    return written == sizeof(WeatherCache);
}

bool hasStoredWifiCredentials() {
    Preferences prefs;
    if (prefs.begin(NVS_NS_SYS, true)) {
        const bool ok = prefs.getBool("wifi_cfg", false);
        prefs.end();
        if (ok) return true;
    }

    // Fallback check against ESP32 Wi-Fi NVS flash config
    WiFi.mode(WIFI_STA);
    wifi_config_t conf = {};
    const bool hasSsid = (esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK &&
                          conf.sta.ssid[0] != '\0');
    WiFi.mode(WIFI_OFF);
    return hasSsid;
}

void markWifiConfigured(bool configured) {
    Preferences prefs;
    if (prefs.begin(NVS_NS_SYS, false)) {
        prefs.putBool("wifi_cfg", configured);
        prefs.end();
    }
}

static bool syncNtpToRtc() {
    configTzTime(POSIX_TZ, "fr.pool.ntp.org", "pool.ntp.org", "time.nist.gov");

    const uint32_t start = millis();
    time_t now = 0;
    while (millis() - start < NTP_SYNC_TIMEOUT_MS) {
        esp_task_wdt_reset();
        now = time(nullptr);
        // Valid epoch after ~Nov 2023
        if (now > 1700000000) {
            return rtcWriteUtcEpoch(now);
        }
        delay(150);
    }
    return false;
}

static bool fetchOpenMeteo(WeatherCache& cache) {
    char url[384];
    snprintf(
        url, sizeof(url),
        "https://api.open-meteo.com/v1/forecast"
        "?latitude=%.3f&longitude=%.3f"
        "&current=temperature_2m,apparent_temperature,relative_humidity_2m,"
        "weather_code,wind_speed_10m,wind_gusts_10m,wind_direction_10m"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,"
        "precipitation_probability_max,wind_speed_10m_max"
        "&forecast_days=4&timezone=Europe%%2FParis",
        LA_BAULE_LAT, LA_BAULE_LON);

    WiFiClientSecure client;
    client.setInsecure(); // Prevents multi-year CA rotation lockouts on unattended clock
    client.setTimeout(HTTP_TIMEOUT_MS / 1000 + 1);

    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setConnectTimeout(HTTP_TIMEOUT_MS);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

    if (!http.begin(client, url)) {
        return false;
    }

    esp_task_wdt_reset();
    const int code = http.GET();
    if (code != HTTP_CODE_OK) {
        http.end();
        return false;
    }

    // Filter only fields we render to keep JSON memory tiny
    JsonDocument filter;
    filter["current"]["temperature_2m"]        = true;
    filter["current"]["apparent_temperature"]  = true;
    filter["current"]["relative_humidity_2m"]  = true;
    filter["current"]["weather_code"]          = true;
    filter["current"]["wind_speed_10m"]        = true;
    filter["current"]["wind_gusts_10m"]        = true;
    filter["current"]["wind_direction_10m"]    = true;
    filter["daily"]["time"]                    = true;
    filter["daily"]["weather_code"]            = true;
    filter["daily"]["temperature_2m_max"]      = true;
    filter["daily"]["temperature_2m_min"]      = true;
    filter["daily"]["precipitation_probability_max"] = true;
    filter["daily"]["wind_speed_10m_max"]      = true;

    JsonDocument doc;
    const DeserializationError err = deserializeJson(
        doc, http.getStream(), DeserializationOption::Filter(filter));
    http.end();

    if (err) {
        return false;
    }

    JsonObjectConst cur = doc["current"];
    JsonObjectConst daily = doc["daily"];
    if (cur.isNull() || daily.isNull()) {
        return false;
    }

    WeatherCache next = {};
    next.magic         = WEATHER_MAGIC;
    next.version       = WEATHER_VERSION;
    next.valid         = true;
    next.fetchedAtUtc  = time(nullptr);
    next.tempC         = cur["temperature_2m"] | 0.0f;
    next.apparentTempC = cur["apparent_temperature"] | next.tempC;
    next.humidityPct   = static_cast<uint8_t>(cur["relative_humidity_2m"] | 0);
    next.wmoCode       = static_cast<uint8_t>(cur["weather_code"] | 0);
    next.windKmh       = cur["wind_speed_10m"] | 0.0f;
    next.windGustKmh   = cur["wind_gusts_10m"] | next.windKmh;
    next.windDirDeg    = static_cast<int16_t>(cur["wind_direction_10m"] | 0);

    JsonArrayConst times = daily["time"];
    JsonArrayConst codes = daily["weather_code"];
    JsonArrayConst tMax  = daily["temperature_2m_max"];
    JsonArrayConst tMin  = daily["temperature_2m_min"];
    JsonArrayConst pProb = daily["precipitation_probability_max"];
    JsonArrayConst wMax  = daily["wind_speed_10m_max"];

    for (int i = 0; i < WEATHER_FORECAST_DAYS; ++i) {
        const char* iso = times[i] | "";
        strncpy(next.days[i].dateIso, iso, sizeof(next.days[i].dateIso) - 1);
        next.days[i].dateIso[sizeof(next.days[i].dateIso) - 1] = '\0';
        next.days[i].wmoCode       = static_cast<uint8_t>(codes[i] | 0);
        next.days[i].tempMaxC      = tMax[i] | 0.0f;
        next.days[i].tempMinC      = tMin[i] | 0.0f;
        next.days[i].precipProbPct = static_cast<uint8_t>(pProb[i] | 0);
        next.days[i].windMaxKmh    = wMax[i] | 0.0f;
    }

    cache = next;
    saveWeatherCache(cache);
    return true;
}

void wifiDisconnectAndOff() {
    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
}

SyncResult performOnlineSync(WeatherCache& cache, bool keepWifiConnected) {
    SyncResult res = {};

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);
    WiFi.begin();

    const uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - start) < WIFI_CONNECT_TIMEOUT_MS) {
        esp_task_wdt_reset();
        delay(100);
    }

    if (WiFi.status() == WL_CONNECTED) {
        res.wifiConnected  = true;
        res.ntpSynced      = syncNtpToRtc();
        esp_task_wdt_reset();
        res.weatherUpdated = fetchOpenMeteo(cache);
    }

    if (!keepWifiConnected || !res.wifiConnected) {
        wifiDisconnectAndOff();
    }
    return res;
}

const char* wmoToFrenchLabel(uint8_t code) {
    switch (code) {
        case 0:  return "Ciel dégagé";
        case 1:  return "Peu nuageux";
        case 2:  return "Éclaircies";
        case 3:  return "Couvert";
        case 45:
        case 48: return "Brouillard";
        case 51:
        case 53:
        case 55: return "Bruine";
        case 56:
        case 57: return "Bruine verglaçante";
        case 61: return "Pluie faible";
        case 63: return "Pluie modérée";
        case 65: return "Pluie forte";
        case 66:
        case 67: return "Pluie verglaçante";
        case 71:
        case 73:
        case 75:
        case 77: return "Neige";
        case 80:
        case 81:
        case 82: return "Averses";
        case 85:
        case 86: return "Averses de neige";
        case 95:
        case 96:
        case 99: return "Orage";
        default: return "Variable";
    }
}

const char* degToFrenchCompass(int16_t deg) {
    static const char* kDirs[8] = { "N", "NE", "E", "SE", "S", "SO", "O", "NO" };
    int d = deg % 360;
    if (d < 0) d += 360;
    return kDirs[((d + 22) / 45) % 8];
}
