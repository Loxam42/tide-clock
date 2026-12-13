#pragma once

#include "core/astronomy.h"
#include "core/tide_engine.h"
#include "hw/epd_gray4.h"
#include "hw/sensors.h"
#include "net/weather_cache.h"
#include <time.h>

enum DisplayView : uint8_t {
    VIEW_DASHBOARD  = 0, // 1. Tableau principal (marée du jour + météo + résumés)
    VIEW_TIDES_5D   = 1, // 2. Marées des 5 prochains jours + accès Port du Pouliguen
    VIEW_COQUES_5D  = 2, // 3. Pêche aux coques détaillée (5 jours)
    VIEW_BOAT_5D    = 3, // 4. Sortie en bateau détaillée (5 jours)
    VIEW_HOBIE_5D   = 4, // 5. Sortie en Hobie Cat détaillée (5 jours)
    VIEW_SETTINGS   = 5, // 6. Réglages (Synchro, OTA, Wi-Fi)
    VIEW_COUNT      = 6
};

struct DashboardState {
    time_t         nowUtc;
    TideSnapshot   tides;
    AstronomyData  astro;
    SensorReadings sensors;
    WeatherCache   weather;
    bool           lastWifiOk;
    DisplayView    activeView;

    // Settings screen state
    bool           settingsEntered;
    uint8_t        settingsCursor;      // 0=Sync, 1=Toggle Chime, 2=Test Chime, 3=Config Wi-Fi, 4=Forget, 5=Home
    bool           chimeEnabled;
    char           savedWifiSsid[36];
    char           settingsNotice[64];
    time_t         lastOtaCheckUtc;
};

// Renders the active view (1..6) into the Gray4 canvas.
void renderDashboard(EpdGray4& epd, const DashboardState& state);
