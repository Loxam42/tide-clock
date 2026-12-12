#pragma once

#include <Arduino.h>

struct SensorReadings {
    float   tempC;
    float   humidityPct;
    bool    shtValid;
    float   batteryV;
    uint8_t batteryPct;
    bool    batteryLow;
};

// Read SHT40 indoor temperature/humidity and LiPo battery voltage.
// Always gates PIN_BAT_EN LOW immediately after ADC sampling.
SensorReadings readSensors();

// Gentle tactile feedback beep on manual button wake (if enabled in config.h).
void playButtonBeep(uint16_t freqHz = 1800, uint16_t durationMs = 35);

// Lively, non-stressful major-pentatonic chime for the best Coques departure.
void playCoquesDepartureChime();
