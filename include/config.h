#pragma once

// ============================================================================
// La Baule Tide & Weather Clock - Application Configuration
// ============================================================================

#ifndef FW_VERSION
#define FW_VERSION "1.1.1"
#endif

constexpr const char* BRAND_NAME = "Hubault Technologies";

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
constexpr uint32_t ONLINE_SYNC_INTERVAL_SEC     = 21600;  // 6 hours daytime Wi-Fi sync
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
constexpr int      FULL_BW_CLEAR_HOUR           = 3;     // Clean B/W anti-ghosting flash once daily at 03:00
constexpr bool     ENABLE_BUTTON_BEEP           = true;

// Captive portal SSID (open AP when parent presses KEY2)
constexpr const char* PORTAL_AP_NAME = "LaBaule-Maree";

// Pull-based HTTPS OTA & Daily ARS Sanitary Status (GitHub)
constexpr const char* OTA_MANIFEST_URL =
    "https://github.com/Loxam42/tide-clock/releases/latest/download/manifest.json";
constexpr const char* ARS_ALERT_URL =
    "https://raw.githubusercontent.com/Loxam42/tide-clock/ars-data/coques_alert.json";
constexpr uint32_t OTA_CHECK_INTERVAL_SEC  = 604800; // Check automatically once a week (or manually in Settings)
constexpr float    OTA_MIN_BATTERY_VOLTAGE = 3.70f; // Never flash on low battery
constexpr uint32_t OTA_HTTP_TIMEOUT_MS     = 12000;

// La Pêche aux Coques planner & safety thresholds
constexpr float   COQUES_LUNCH_START_H        = 12.0f; // Lunch exclusion 12h00..14h00
constexpr float   COQUES_LUNCH_END_H          = 14.0f;
constexpr float   COQUES_DEPARTURE_LEAD_H     = 0.5f;  // Depart 30 min before low tide
constexpr float   COQUES_RETURN_MARGIN_H      = 0.75f; // Need 45 min after BM before sunset
constexpr uint8_t COQUES_MIN_GOOD_COEFF       = 65;
constexpr float   COQUES_RAIN_48H_ALERT_MM    = 15.0f; // 48h heavy rain runoff warning
constexpr float   COQUES_WIND_GUST_ALERT_KMH  = 55.0f;
constexpr float   COQUES_WAVE_ALERT_M         = 2.0f;
constexpr float   COQUES_CHIME_MIN_H          = 7.5f;  // Only play audio cue 07h30..20h00
constexpr float   COQUES_CHIME_MAX_H          = 20.0f;

// Port de La Baule - Le Pouliguen official access (Loire-Atlantique Nautisme:
// sill at +1.60m, official indicative marine access datum >= +3.10m / 1.50m water)
constexpr float PORT_POULIGUEN_SILL_M       = 1.60f;
constexpr float PORT_POULIGUEN_MIN_HEIGHT_M = 3.10f;

// 5-day outing planners: Sea-state & wind separation (Boat vs. Hobie Cat)
constexpr int     ACTIVITY_PLAN_DAYS        = 5;     // Coques, Boat & Hobie Cat: next 5 days
constexpr float   BOAT_MIN_TOUR_HOURS       = 2.0f;  // Boat tour minimum 2h
constexpr float   BOAT_PORT_BUFFER_HOURS    = 0.5f;  // Always apply 30 min safety buffer before port close
constexpr float   BOAT_MAX_SAFE_WAVE_M      = 1.2f;  // Avoid choppy swell > 1.2m
constexpr uint8_t BOAT_CALM_WIND_KMH        = 16;    // Ideal calm wind for small motorboat
constexpr uint8_t BOAT_MAX_SAFE_WIND_KMH    = 30;    // Too choppy above 30 km/h
constexpr uint8_t HOBIE_MIN_WIND_KMH        = 10;    // Strict minimum wind 10 km/h
constexpr uint8_t HOBIE_MAX_WIND_KMH        = 28;    // Strict maximum wind 28 km/h
constexpr uint8_t HOBIE_MIN_IDEAL_WIND_KMH  = 12;    // Sweet spot: 12..24 km/h breeze
constexpr uint8_t HOBIE_MAX_IDEAL_WIND_KMH  = 24;
constexpr float   HOBIE_MAX_SAFE_WAVE_M     = 1.4f;  // Heavy swell limit for beach launch
constexpr float   HOBIE_MIN_HEIGHT_M        = 3.10f; // Water >= 3.10m for beach launch/return
constexpr float   HOBIE_MIN_TOUR_HOURS      = 2.0f;  // Minimum 2h continuous daylight window
