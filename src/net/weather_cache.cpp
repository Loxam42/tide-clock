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
#include <math.h>
#include <string.h>

static constexpr uint32_t WEATHER_MAGIC   = 0x4C425733; // "LBW3"
static constexpr uint16_t WEATHER_VERSION = 10;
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

    WiFi.mode(WIFI_STA);
    wifi_config_t conf = {};
    const bool hasSsid = (esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK &&
                          conf.sta.ssid[0] != '\0');
    WiFi.mode(WIFI_OFF);
    return hasSsid;
}

bool getStoredWifiSsid(char* outSsid, size_t maxLen) {
    if (!outSsid || maxLen == 0) return false;
    outSsid[0] = '\0';

    const WiFiMode_t prevMode = WiFi.getMode();
    if (prevMode == WIFI_OFF) {
        WiFi.mode(WIFI_STA);
    }

    wifi_config_t conf = {};
    if (esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK && conf.sta.ssid[0] != '\0') {
        size_t copyLen = sizeof(conf.sta.ssid);
        if (copyLen >= maxLen) copyLen = maxLen - 1;
        memcpy(outSsid, conf.sta.ssid, copyLen);
        outSsid[copyLen] = '\0';
    }

    if (prevMode == WIFI_OFF) {
        WiFi.mode(WIFI_OFF);
    }
    return outSsid[0] != '\0';
}

void markWifiConfigured(bool configured) {
    Preferences prefs;
    if (prefs.begin(NVS_NS_SYS, false)) {
        prefs.putBool("wifi_cfg", configured);
        prefs.end();
    }
}

void forgetWifiCredentials() {
    markWifiConfigured(false);

    const WiFiMode_t prevMode = WiFi.getMode();
    if (prevMode == WIFI_OFF) {
        WiFi.mode(WIFI_STA);
    } else if (prevMode == WIFI_AP) {
        WiFi.mode(WIFI_AP_STA);
    }

    WiFi.persistent(true);
    esp_wifi_set_storage(WIFI_STORAGE_FLASH);
    WiFi.disconnect(false, true);

    wifi_config_t emptySta = {};
    esp_wifi_set_config(WIFI_IF_STA, &emptySta);

    if (prevMode == WIFI_OFF) {
        WiFi.mode(WIFI_OFF);
    }
    Serial.println("[WIFI] Saved Wi-Fi credentials forgotten.");
}

static bool syncNtpToRtc() {
    configTzTime(POSIX_TZ, "fr.pool.ntp.org", "pool.ntp.org", "time.nist.gov");

    const uint32_t start = millis();
    time_t now = 0;
    while (millis() - start < NTP_SYNC_TIMEOUT_MS) {
        esp_task_wdt_reset();
        now = time(nullptr);
        if (now > 1700000000) {
            return rtcWriteUtcEpoch(now);
        }
        delay(150);
    }
    return false;
}

static bool fetchOpenMeteoWeather(WeatherCache& next) {
    char url[460];
    snprintf(
        url, sizeof(url),
        "http://api.open-meteo.com/v1/forecast"
        "?latitude=%.3f&longitude=%.3f"
        "&current=temperature_2m,weather_code,wind_speed_10m,wind_gusts_10m,wind_direction_10m"
        "&hourly=temperature_2m,weather_code,wind_speed_10m,wind_direction_10m"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,precipitation_sum"
        "&past_days=2&forecast_days=7&timezone=Europe%%2FParis",
        LA_BAULE_LAT, LA_BAULE_LON);

    WiFiClient client;
    client.setTimeout(HTTP_TIMEOUT_MS / 1000 + 1);

    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setConnectTimeout(HTTP_TIMEOUT_MS);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.useHTTP10(true);

    if (!http.begin(client, url)) {
        Serial.println("[METEO] http.begin failed");
        return false;
    }

    esp_task_wdt_reset();
    const int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[METEO] HTTP %d\n", code);
        http.end();
        return false;
    }

    JsonDocument filter;
    filter["current"]["temperature_2m"]     = true;
    filter["current"]["weather_code"]       = true;
    filter["current"]["wind_speed_10m"]     = true;
    filter["current"]["wind_gusts_10m"]     = true;
    filter["current"]["wind_direction_10m"] = true;
    filter["hourly"]["temperature_2m"]      = true;
    filter["hourly"]["weather_code"]        = true;
    filter["hourly"]["wind_speed_10m"]      = true;
    filter["hourly"]["wind_direction_10m"]  = true;
    filter["daily"]["time"]                 = true;
    filter["daily"]["weather_code"]         = true;
    filter["daily"]["temperature_2m_max"]   = true;
    filter["daily"]["temperature_2m_min"]   = true;
    filter["daily"]["precipitation_probability_max"] = true;
    filter["daily"]["precipitation_sum"]    = true;

    JsonDocument doc;
    const DeserializationError err = deserializeJson(
        doc, http.getStream(), DeserializationOption::Filter(filter));
    http.end();
    if (err) {
        Serial.printf("[METEO] JSON error: %s\n", err.c_str());
        return false;
    }

    JsonObjectConst cur    = doc["current"];
    JsonObjectConst hourly = doc["hourly"];
    JsonObjectConst daily  = doc["daily"];
    if (cur.isNull() || daily.isNull()) return false;

    next.valid        = true;
    next.fetchedAtUtc = time(nullptr);
    next.tempC        = cur["temperature_2m"] | 0.0f;
    next.wmoCode      = static_cast<uint8_t>(cur["weather_code"] | 0);
    next.windKmh      = cur["wind_speed_10m"] | 0.0f;
    next.windGustKmh  = cur["wind_gusts_10m"] | next.windKmh;
    next.windDirDeg   = static_cast<int16_t>(cur["wind_direction_10m"] | 0);

    // Hourly array has 2 past days (48h) + 7 forecast days (168h): Today..J+6 starts at [48]
    JsonArrayConst hTemp = hourly["temperature_2m"];
    JsonArrayConst hCode = hourly["weather_code"];
    JsonArrayConst hWind = hourly["wind_speed_10m"];
    JsonArrayConst hWdir = hourly["wind_direction_10m"];
    if (!hTemp.isNull() && !hCode.isNull() && hTemp.size() >= 72 && hCode.size() >= 72) {
        for (int h = 0; h < 24; ++h) {
            const float t = hTemp[48 + h] | 0.0f;
            next.hourlyTempC[h] = static_cast<int8_t>(constrain(static_cast<int>(roundf(t)), -50, 60));
            next.hourlyWmo[h]   = static_cast<uint8_t>(hCode[48 + h] | 0);
        }
        next.hourlyValid = true;

        next.hourly7dValid = (hCode.size() >= 216);
        if (next.hourly7dValid) {
            const bool hasWind = (!hWind.isNull() && hWind.size() >= 216);
            const bool hasWdir = (!hWdir.isNull() && hWdir.size() >= 216);
            for (int d = 0; d < 7; ++d) {
                for (int h = 0; h < 24; ++h) {
                    const size_t idx = static_cast<size_t>(48 + d * 24 + h);
                    next.hourlyWmo7d[d][h]  = static_cast<uint8_t>(hCode[idx] | 0);
                    const float w = hasWind ? (hWind[idx] | 0.0f) : 0.0f;
                    next.hourlyWind7d[d][h] = static_cast<uint8_t>(constrain(static_cast<int>(roundf(w)), 0, 200));
                    if (hasWdir && !hWdir[idx].isNull()) {
                        int deg = static_cast<int>(roundf(hWdir[idx] | 0.0f)) % 360;
                        if (deg < 0) deg += 360;
                        next.hourlyWindDir8_7d[d][h] = static_cast<uint8_t>(((deg + 22) / 45) % 8);
                    } else {
                        next.hourlyWindDir8_7d[d][h] = 255;
                    }
                }
            }
        }
    }

    // Daily array has past_days=2 ([0],[1]) then Today ([2])..J+3 ([5])
    JsonArrayConst times = daily["time"];
    JsonArrayConst codes = daily["weather_code"];
    JsonArrayConst tMax  = daily["temperature_2m_max"];
    JsonArrayConst tMin  = daily["temperature_2m_min"];
    JsonArrayConst pProb = daily["precipitation_probability_max"];
    JsonArrayConst pSum  = daily["precipitation_sum"];

    const int dailyBase = (times.size() >= 6) ? 2 : 0;
    if (times.size() >= 6 && pSum.size() >= 2) {
        const float r0 = pSum[0] | 0.0f;
        const float r1 = pSum[1] | 0.0f;
        next.rainPast48hMm = r0 + r1;
        next.rainAlert48h  = (next.rainPast48hMm >= COQUES_RAIN_48H_ALERT_MM);
    }

    for (int i = 0; i < WEATHER_FORECAST_DAYS; ++i) {
        const size_t idx = static_cast<size_t>(dailyBase + i);
        if (idx >= times.size()) break;
        const char* iso = times[idx] | "";
        strncpy(next.days[i].dateIso, iso, sizeof(next.days[i].dateIso) - 1);
        next.days[i].dateIso[sizeof(next.days[i].dateIso) - 1] = '\0';
        next.days[i].wmoCode       = static_cast<uint8_t>(codes[idx] | 0);
        next.days[i].tempMaxC      = tMax[idx] | 0.0f;
        next.days[i].tempMinC      = tMin[idx] | 0.0f;
        next.days[i].precipProbPct = static_cast<uint8_t>(pProb[idx] | 0);
    }
    return true;
}

static bool fetchOpenMeteoMarine(WeatherCache& next) {
    char url[320];
    snprintf(
        url, sizeof(url),
        "http://marine-api.open-meteo.com/v1/marine"
        "?latitude=%.3f&longitude=%.3f"
        "&current=sea_surface_temperature,wave_height"
        "&hourly=wave_height"
        "&forecast_days=7&timezone=Europe%%2FParis",
        LA_BAULE_LAT, LA_BAULE_LON);

    WiFiClient client;
    client.setTimeout(HTTP_TIMEOUT_MS / 1000 + 1);

    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setConnectTimeout(HTTP_TIMEOUT_MS);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.useHTTP10(true);

    if (!http.begin(client, url)) {
        Serial.println("[MARINE] http.begin failed");
        return false;
    }

    esp_task_wdt_reset();
    const int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[MARINE] HTTP %d\n", code);
        http.end();
        return false;
    }

    JsonDocument filter;
    filter["current"]["sea_surface_temperature"] = true;
    filter["current"]["wave_height"]             = true;
    filter["hourly"]["wave_height"]              = true;

    JsonDocument doc;
    const DeserializationError err = deserializeJson(
        doc, http.getStream(), DeserializationOption::Filter(filter));
    http.end();
    if (err) {
        Serial.printf("[MARINE] JSON error: %s\n", err.c_str());
        return false;
    }

    JsonObjectConst cur = doc["current"];
    if (cur.isNull()) return false;

    bool updated = false;
    if (!cur["sea_surface_temperature"].isNull()) {
        next.seaTempC    = cur["sea_surface_temperature"] | 12.0f;
        next.waveHeightM = cur["wave_height"] | 0.0f;
        next.marineValid = true;
        updated          = true;
    }

    JsonArrayConst hWave = doc["hourly"]["wave_height"];
    if (!hWave.isNull() && hWave.size() >= 120) {
        for (int d = 0; d < 7; ++d) {
            for (int h = 0; h < 24; ++h) {
                const size_t idx = static_cast<size_t>(d * 24 + h);
                const float w = (idx < hWave.size()) ? (hWave[idx] | 0.0f) : 0.0f;
                next.hourlyWaveDm7d[d][h] = static_cast<uint8_t>(
                    constrain(static_cast<int>(roundf(w * 10.0f)), 0, 250));
            }
        }
        next.marine7dValid = true;
        updated            = true;
    }
    return updated;
}

static bool fetchArsCoquesAlert(WeatherCache& next) {
    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(HTTP_TIMEOUT_MS / 1000 + 1);

    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setConnectTimeout(HTTP_TIMEOUT_MS);
    http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
    http.useHTTP10(true);

    if (!http.begin(client, ARS_ALERT_URL)) {
        Serial.println("[ARS] http.begin failed");
        return false;
    }

    esp_task_wdt_reset();
    const int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[ARS] HTTP %d\n", code);
        http.end();
        return false;
    }

    JsonDocument doc;
    const DeserializationError err = deserializeJson(doc, http.getStream());
    http.end();
    if (err) {
        Serial.printf("[ARS] JSON error: %s\n", err.c_str());
        return false;
    }

    const char* lvl = doc["level"]  | "ok";
    const char* adv = doc["advice"] | "";
    const char* lbl = doc["label"]  | "";

    if (strcmp(lvl, "closed") == 0) {
        next.arsLevel = 3;
    } else if (strcmp(lvl, "warn") == 0) {
        next.arsLevel = 2;
    } else if (strcmp(lvl, "toleree") == 0) {
        next.arsLevel = 1;
    } else {
        next.arsLevel = 0;
    }

    const uint32_t ec = doc["ecoli"] | 0u;
    next.arsEcoli = (ec > 65535u) ? 65535u : static_cast<uint16_t>(ec);

    strncpy(next.arsAdvice, adv, sizeof(next.arsAdvice) - 1);
    next.arsAdvice[sizeof(next.arsAdvice) - 1] = '\0';

    strncpy(next.arsDetail, lbl, sizeof(next.arsDetail) - 1);
    next.arsDetail[sizeof(next.arsDetail) - 1] = '\0';
    next.arsFetchedAtUtc = time(nullptr);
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
        res.wifiConnected = true;
        res.ntpSynced     = syncNtpToRtc();
        esp_task_wdt_reset();

        // Preserve existing marine/ARS data if one sub-request fails
        static WeatherCache next;
        next         = cache;
        next.magic   = WEATHER_MAGIC;
        next.version = WEATHER_VERSION;

        res.weatherUpdated = fetchOpenMeteoWeather(next);
        esp_task_wdt_reset();
        res.marineUpdated  = fetchOpenMeteoMarine(next);
        esp_task_wdt_reset();
        res.arsUpdated     = fetchArsCoquesAlert(next);

        if (res.weatherUpdated || res.marineUpdated || res.arsUpdated) {
            cache = next;
            saveWeatherCache(cache);
        }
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

const char* windOctantToFrench(uint8_t oct) {
    static const char* kDirs[8] = { "N", "NE", "E", "SE", "S", "SO", "O", "NO" };
    return (oct < 8) ? kDirs[oct] : "";
}

bool isRainyWmo(uint8_t code) {
    return code >= 51; // Drizzle, rain, snow, showers, thunderstorm
}
