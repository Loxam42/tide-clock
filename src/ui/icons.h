#pragma once

#include "hw/epd_gray4.h"

namespace ui {

// Pixel-accurate 4-gray spherical moon phase disc
void drawMoonPhaseIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t r, float phaseFrac);

// Clean 4-gray weather icons mapped from WMO weather codes
void drawWeatherIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t size, uint8_t wmoCode);

// Rising/falling tide arrow icon
void drawTideArrow(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t size, bool isRising);

// Sunrise / sunset horizon icon
void drawSunHorizonIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t size, bool isSunrise);

// Compact battery icon (renders crisp outline + fill bar, with warning mark when low)
void drawBatteryIcon(Gray4Canvas& c, int16_t x, int16_t y, uint8_t pct, bool isLow,
                     uint8_t fgColor, uint8_t bgColor);

// Compact Wi-Fi status arcs (dimmed/crossed when offline)
void drawWifiIcon(Gray4Canvas& c, int16_t cx, int16_t bottomY, bool connected,
                  uint8_t fgColor, uint8_t dimColor);

// Horizontal breeze lines wind icon
void drawWindIcon(Gray4Canvas& c, int16_t x, int16_t y, int16_t size, uint8_t color = G_BLACK);

// Crisp filled 5-pointed star & hollow black-rim 5-pointed star
void drawStarIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t rOuter, uint8_t color = G_BLACK);
void drawStarOutlineIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t rOuter, uint8_t color = G_BLACK);
void drawStarRating(Gray4Canvas& c, int16_t startX, int16_t cy, int16_t rOuter,
                    uint8_t filledCount, uint8_t totalCount = 3, uint8_t color = G_BLACK);

// Crisp "Don't / Prohibited" sign (circle with diagonal bar)
void drawNoEntryIcon(Gray4Canvas& c, int16_t cx, int16_t cy, int16_t r, uint8_t color = G_BLACK);

// Literal cardinal compass arrow (0=N up .. 7=NO up-left)
void drawCompassArrow(Gray4Canvas& c, int16_t cx, int16_t cy, uint8_t dirOctant, uint8_t color = G_BLACK);

} // namespace ui
