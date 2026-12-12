#pragma once

#include "core/astronomy.h"
#include "core/tide_engine.h"
#include "hw/epd_gray4.h"
#include "hw/sensors.h"
#include "net/weather_cache.h"
#include <time.h>

enum DisplayView : uint8_t {
    VIEW_DASHBOARD_48H  = 0,
    VIEW_MULTIDAY_TIDES = 1
};

struct DashboardState {
    time_t         nowUtc;
    TideSnapshot   tides;
    AstronomyData  astro;
    SensorReadings sensors;
    WeatherCache   weather;
    bool           lastWifiOk;
    DisplayView    activeView;
};

// Renders the active view (48h/72h tide graph + weather/astronomy,
// or 5-day full tide schedule) into the Gray4 canvas.
void renderDashboard(EpdGray4& epd, const DashboardState& state);
