#pragma once

#include "hw/epd_gray4.h"

// Must be called early on boot: detects if a previous OTA version failed to
// confirm and rolled back to the older firmware, blacklisting that broken
// version in NVS so it is not re-downloaded in a loop.
void otaCheckPreviousRollback();

// Must be called after the firmware completes a healthy boot + E-Ink render.
// Cancels bootloader rollback when running in ESP_OTA_IMG_PENDING_VERIFY state.
void otaConfirmRunningFirmware();

// Checks OTA_MANIFEST_URL on an already-connected Wi-Fi session.
// If a valid, non-blacklisted release with version != FW_VERSION is available
// and battery voltage >= OTA_MIN_BATTERY_VOLTAGE, downloads, verifies SHA-256,
// flashes the inactive OTA partition, and reboots (does not return on success).
// Returns false if no update was needed or if an error occurred safely.
bool otaCheckAndApply(EpdGray4& epd, float batteryV);
