#pragma once

#include "hw/epd_gray4.h"

// Displays clear French instructions on the E-Ink screen and starts a
// non-blocking WiFiManager captive portal ("LaBaule-Maree") for up to
// PORTAL_TIMEOUT_SEC seconds. Parents can cancel early with KEY1.
// Returns true if Wi-Fi credentials were saved and connected.
bool runWifiSetupPortal(EpdGray4& epd);
