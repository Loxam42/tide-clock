#include "rtc_pcf8563.h"
#include "config.h"
#include "pins.h"

#include <Wire.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

static constexpr uint8_t REG_CTRL1   = 0x00;
static constexpr uint8_t REG_CTRL2   = 0x01;
static constexpr uint8_t REG_SECONDS = 0x02;
static constexpr uint8_t REG_CLKOUT  = 0x0D;

static inline uint8_t bcdToDec(uint8_t bcd) {
    return static_cast<uint8_t>(((bcd >> 4) * 10U) + (bcd & 0x0FU));
}

static inline uint8_t decToBcd(uint8_t dec) {
    return static_cast<uint8_t>(((dec / 10U) << 4) | (dec % 10U));
}

static bool readRegs(uint8_t reg, uint8_t* buf, size_t len) {
    Wire.beginTransmission(I2C_ADDR_PCF8563);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(static_cast<uint8_t>(I2C_ADDR_PCF8563),
                         static_cast<uint8_t>(len)) != len) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        buf[i] = static_cast<uint8_t>(Wire.read());
    }
    return true;
}

static bool writeReg(uint8_t reg, uint8_t val) {
    Wire.beginTransmission(I2C_ADDR_PCF8563);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission() == 0;
}

// Howard Hinnant civil-from-days / days-from-civil (exact UTC epoch, TZ-free)
static int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= (m <= 2);
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

time_t utcToEpoch(int year, int month, int day, int hour, int minute, int second) {
    const int64_t days = daysFromCivil(year, static_cast<unsigned>(month),
                                       static_cast<unsigned>(day));
    const int64_t secs = days * 86400LL + hour * 3600LL + minute * 60LL + second;
    return static_cast<time_t>(secs);
}

static void parseCompileUtcFallback(int& y, int& m, int& d, int& hh, int& mm, int& ss) {
    const char* abbr  = __DATE__;
    const char* names = "JanFebMarAprMayJunJulAugSepOctNovDec";
    m = 1;
    for (int i = 0; i < 12; ++i) {
        if (strncmp(abbr, names + i * 3, 3) == 0) {
            m = i + 1;
            break;
        }
    }
    d  = atoi(__DATE__ + 4);
    y  = atoi(__DATE__ + 7);
    hh = atoi(__TIME__);
    mm = atoi(__TIME__ + 3);
    ss = atoi(__TIME__ + 6);
    // Approximate CET (-1h) -> UTC when initializing from build host clock
    if (hh > 0) {
        hh -= 1;
    }
}

bool rtcReadUtc(RtcDateTime& out) {
    uint8_t raw[7] = {};
    if (!readRegs(REG_SECONDS, raw, sizeof(raw))) return false;

    out.voltageOK = (raw[0] & 0x80U) == 0U;
    out.second    = bcdToDec(raw[0] & 0x7FU);
    out.minute    = bcdToDec(raw[1] & 0x7FU);
    out.hour      = bcdToDec(raw[2] & 0x3FU);
    out.day       = bcdToDec(raw[3] & 0x3FU);
    out.weekday   = bcdToDec(raw[4] & 0x07U);
    out.month     = bcdToDec(raw[5] & 0x1FU);
    const int yr  = bcdToDec(raw[6]);
    out.year      = ((raw[5] & 0x80U) != 0U) ? (1900 + yr) : (2000 + yr);
    return true;
}

bool rtcWriteUtcEpoch(time_t utcEpoch) {
    struct tm tmUtc = {};
    gmtime_r(&utcEpoch, &tmUtc);

    const int year   = tmUtc.tm_year + 1900;
    const int month  = tmUtc.tm_mon + 1;
    const int day    = tmUtc.tm_mday;
    const int wday   = tmUtc.tm_wday;
    const int hour   = tmUtc.tm_hour;
    const int minute = tmUtc.tm_min;
    const int second = tmUtc.tm_sec;

    if (year < 2000 || year > 2099) return false;

    Wire.beginTransmission(I2C_ADDR_PCF8563);
    Wire.write(REG_SECONDS);
    Wire.write(decToBcd(static_cast<uint8_t>(second)));   // VL bit (bit 7) = 0
    Wire.write(decToBcd(static_cast<uint8_t>(minute)));
    Wire.write(decToBcd(static_cast<uint8_t>(hour)));
    Wire.write(decToBcd(static_cast<uint8_t>(day)));
    Wire.write(static_cast<uint8_t>(wday & 0x07));
    Wire.write(decToBcd(static_cast<uint8_t>(month)));    // Century bit = 0 (2000s)
    Wire.write(decToBcd(static_cast<uint8_t>(year % 100)));
    if (Wire.endTransmission() != 0) return false;

    struct timeval tv = { utcEpoch, 0 };
    settimeofday(&tv, nullptr);
    return true;
}

bool rtcInitAndSyncSystemClock(bool& needsNtpOut) {
    needsNtpOut = false;

    // Configure French automatic CET/CEST POSIX timezone
    setenv("TZ", POSIX_TZ, 1);
    tzset();

    Wire.beginTransmission(I2C_ADDR_PCF8563);
    if (Wire.endTransmission() != 0) {
        return false;
    }

    // Ensure oscillator runs and CLKOUT pin is disabled (saves power)
    if (!writeReg(REG_CTRL1, 0x00))  return false;
    if (!writeReg(REG_CTRL2, 0x00))  return false;
    if (!writeReg(REG_CLKOUT, 0x00)) return false;

    RtcDateTime rt = {};
    if (!rtcReadUtc(rt)) return false;

    const bool datePlausible = (rt.year >= 2025 && rt.year <= 2099 &&
                                rt.month >= 1 && rt.month <= 12 &&
                                rt.day >= 1 && rt.day <= 31 &&
                                rt.hour >= 0 && rt.hour <= 23 &&
                                rt.minute >= 0 && rt.minute <= 59 &&
                                rt.second >= 0 && rt.second <= 59);

    if (!rt.voltageOK || !datePlausible) {
        int cy, cm, cd, ch, cmin, cs;
        parseCompileUtcFallback(cy, cm, cd, ch, cmin, cs);
        const time_t fallbackEpoch = utcToEpoch(cy, cm, cd, ch, cmin, cs);
        rtcWriteUtcEpoch(fallbackEpoch);
        needsNtpOut = true;
        return true;
    }

    const time_t utcEpoch = utcToEpoch(rt.year, rt.month, rt.day,
                                       rt.hour, rt.minute, rt.second);
    struct timeval tv = { utcEpoch, 0 };
    settimeofday(&tv, nullptr);
    return true;
}
