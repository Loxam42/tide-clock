#include "sensors.h"
#include "config.h"
#include "pins.h"

#include <SensirionI2cSht4x.h>
#include <Wire.h>
#include <esp_task_wdt.h>

static uint8_t lipoVoltageToPercent(float v) {
    struct Point { float v; float pct; };
    static constexpr Point kCurve[] = {
        { 3.30f,   0.0f },
        { 3.55f,  15.0f },
        { 3.70f,  35.0f },
        { 3.85f,  65.0f },
        { 4.00f,  85.0f },
        { 4.18f, 100.0f }
    };
    constexpr int N = sizeof(kCurve) / sizeof(kCurve[0]);
    if (v <= kCurve[0].v) return 0;
    if (v >= kCurve[N - 1].v) return 100;
    for (int i = 0; i < N - 1; ++i) {
        if (v <= kCurve[i + 1].v) {
            const float t = (v - kCurve[i].v) / (kCurve[i + 1].v - kCurve[i].v);
            const float p = kCurve[i].pct + t * (kCurve[i + 1].pct - kCurve[i].pct);
            return static_cast<uint8_t>(p + 0.5f);
        }
    }
    return 100;
}

SensorReadings readSensors() {
    SensorReadings out = {};

    // 1. SHT40 indoor temperature (humidity still sampled by chip, ignored in UI)
    SensirionI2cSht4x sht4x;
    sht4x.begin(Wire, I2C_ADDR_SHT40);
    float temp = 0.0f;
    float hum  = 0.0f;
    const int16_t err = sht4x.measureHighPrecision(temp, hum);
    if (err == 0 && !isnan(temp) && !isnan(hum) && temp > -40.0f && temp < 85.0f) {
        out.tempC       = temp;
        out.humidityPct = constrain(hum, 0.0f, 100.0f);
        out.shtValid    = true;
    } else {
        out.shtValid = false;
    }

    // 2. Battery voltage via gated P-MOSFET divider (GPIO21 enable, GPIO1 ADC)
    pinMode(PIN_BAT_EN, OUTPUT);
    digitalWrite(PIN_BAT_EN, HIGH);
    analogReadResolution(12);
    analogSetAttenuation(ADC_11db);
    delay(8);

    uint32_t sumMv = 0;
    constexpr int kSamples = 8;
    for (int i = 0; i < kSamples; ++i) {
        sumMv += static_cast<uint32_t>(analogReadMilliVolts(PIN_BAT_ADC));
        delay(1);
    }
    digitalWrite(PIN_BAT_EN, LOW);  // Cut quiescent divider current immediately

    const float avgMv = static_cast<float>(sumMv) / static_cast<float>(kSamples);
    out.batteryV      = (avgMv / 1000.0f) * 2.0f;
    out.batteryPct    = lipoVoltageToPercent(out.batteryV);
    out.batteryLow    = (out.batteryV > 2.50f && out.batteryV < BATTERY_LOW_VOLTAGE);

    return out;
}

void playButtonBeep(uint16_t freqHz, uint16_t durationMs) {
    if (!ENABLE_BUTTON_BEEP) return;
    pinMode(PIN_BUZZER, OUTPUT);
    tone(PIN_BUZZER, freqHz, durationMs);
    delay(durationMs + 5);
    noTone(PIN_BUZZER);
    digitalWrite(PIN_BUZZER, LOW);
}

void playCoquesDepartureChime() {
    struct Note { uint16_t hz; uint16_t durMs; uint16_t gapMs; };
    static constexpr Note kMelody[] = {
        { 523,  115, 45 }, // C5
        { 659,  115, 45 }, // E5
        { 784,  115, 45 }, // G5
        { 880,   95, 40 }, // A5
        { 784,   95, 45 }, // G5
        { 1047, 250, 20 }  // C6
    };
    pinMode(PIN_BUZZER, OUTPUT);
    for (size_t i = 0; i < sizeof(kMelody) / sizeof(kMelody[0]); ++i) {
        esp_task_wdt_reset();
        tone(PIN_BUZZER, kMelody[i].hz, kMelody[i].durMs);
        delay(kMelody[i].durMs + kMelody[i].gapMs);
    }
    noTone(PIN_BUZZER);
    digitalWrite(PIN_BUZZER, LOW);
}
