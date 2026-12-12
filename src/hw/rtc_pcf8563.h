#pragma once

#include <Arduino.h>
#include <time.h>

struct RtcDateTime {
    int  year;
    int  month;
    int  day;
    int  weekday;
    int  hour;
    int  minute;
    int  second;
    bool voltageOK;
};

// Pure UTC civil-date <-> Unix epoch conversion (independent of TZ)
time_t utcToEpoch(int year, int month, int day, int hour, int minute, int second);

// Initialize POSIX TZ, probe PCF8563 (0x51), recover if VL bit set,
// and synchronize ESP32 system clock (settimeofday) from RTC UTC time.
// Sets needsNtpOut = true if VL flag was set or RTC time was invalid.
bool rtcInitAndSyncSystemClock(bool& needsNtpOut);

// Write a UTC Unix epoch to the PCF8563 hardware clock (clears VL flag)
// and immediately updates the ESP32 system clock.
bool rtcWriteUtcEpoch(time_t utcEpoch);

// Read raw UTC fields from PCF8563.
bool rtcReadUtc(RtcDateTime& out);
