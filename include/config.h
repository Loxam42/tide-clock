#pragma once

// ============================================================================
// La Baule Tide & Weather Clock - Application Configuration
// ============================================================================

#ifndef FW_VERSION
#define FW_VERSION "1.0.0"
#endif

// Geographic coordinates: La Baule-Escoublac, France
constexpr double LA_BAULE_LAT = 47.286;
constexpr double LA_BAULE_LON = -2.392;

// Tide calculation configuration (perpective2410/Tides)
// "Le Pouliguen" sits directly at the western edge of La Baule bay.
// The library's LePouliguen harmonic file has z0 = 0.0 (mean sea level).
// Adding the SHOM Saint-Nazaire / Baie du Pouliguen mean level offset (+3.31 m)
// aligns predicted heights with French SHOM Chart Datum (Zero Hydrographique).
constexpr const char* TIDE_STATION_ID       = "Le Pouliguen";
constexpr float       TIDE_Z0_SHOM_OFFSET_M = 3.31f;
constexpr double      TIDE_MIN_AMPLITUDE    = 0.005;

// Automatic French Winter/Summer DST (CET/CEST)
constexpr const char* POSIX_TZ = "CET-1CEST,M3.5.0,M10.5.0/3";

// Deep-sleep & decoupled sync schedule
constexpr uint32_t OFFLINE_REFRESH_INTERVAL_SEC = 1800;   // 30 min (:00 and :30)
constexpr uint32_t ONLINE_SYNC_INTERVAL_SEC     = 10800;  // 3 hours
constexpr int      QUIET_HOURS_START            = 23;     // Skip auto Wi-Fi 23:00..05:59
constexpr int      QUIET_HOURS_END              = 6;

// Strict short timeouts for battery preservation & graceful degradation
constexpr uint32_t WIFI_CONNECT_TIMEOUT_MS = 8000;
constexpr uint32_t NTP_SYNC_TIMEOUT_MS     = 4000;
constexpr uint32_t HTTP_TIMEOUT_MS         = 5000;
constexpr uint16_t PORTAL_TIMEOUT_SEC      = 180;
constexpr uint32_t WEATHER_MAX_AGE_SEC     = 86400; // Hide forecast if older than 24h

// Power & panel longevity
constexpr float    BATTERY_LOW_VOLTAGE          = 3.55f; // ~15% LiPo recharge alert
constexpr uint32_t WDT_TIMEOUT_SEC              = 35;
constexpr uint32_t FULL_BW_CLEAR_EVERY_N_WAKES  = 16;    // Clean B/W cycle every ~8h
constexpr bool     ENABLE_BUTTON_BEEP           = true;

// Captive portal SSID (open AP when parent presses KEY2)
constexpr const char* PORTAL_AP_NAME = "LaBaule-Maree";

// Pull-based HTTPS OTA (GitHub Releases published from the `live` branch)
constexpr const char* OTA_MANIFEST_URL =
    "https://github.com/Loxam42/tide-clock/releases/latest/download/manifest.json";
constexpr uint32_t OTA_CHECK_INTERVAL_SEC  = 86400; // Check once every 24h (or on KEY0)
constexpr float    OTA_MIN_BATTERY_VOLTAGE = 3.70f; // Never flash on low battery
constexpr uint32_t OTA_HTTP_TIMEOUT_MS     = 12000;
