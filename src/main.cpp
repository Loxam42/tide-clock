#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <Wire.h>
#include <driver/rtc_io.h>
#include <esp_bt.h>
#include <esp_sleep.h>
#include <esp_task_wdt.h>
#include <esp_wifi.h>
#include <time.h>

#include "config.h"
#include "core/astronomy.h"
#include "core/tide_engine.h"
#include "hw/epd_gray4.h"
#include "hw/rtc_pcf8563.h"
#include "hw/sensors.h"
#include "net/ota_updater.h"
#include "net/weather_cache.h"
#include "net/wifi_portal.h"
#include "pins.h"
#include "ui/dashboard.h"

// Persistent state across ESP32-S3 deep sleep cycles
RTC_DATA_ATTR static uint32_t rtcBootCount        = 0;
RTC_DATA_ATTR static uint32_t rtcRefreshCount     = 0;
RTC_DATA_ATTR static int16_t  rtcLastCleanYday    = -1;
RTC_DATA_ATTR static uint8_t  rtcPartialCount     = 0;
RTC_DATA_ATTR static uint8_t  rtcActiveView       = VIEW_DASHBOARD;
RTC_DATA_ATTR static bool     rtcSettingsEntered  = false;
RTC_DATA_ATTR static uint8_t  rtcSettingsCursor   = 0;
RTC_DATA_ATTR static time_t   rtcLastOnlineSync   = 0;
RTC_DATA_ATTR static time_t   rtcLastOtaCheck     = 0;
RTC_DATA_ATTR static bool     rtcLastSyncOk       = false;
RTC_DATA_ATTR static float    rtcCoquesWakeHour   = -1.0f;

enum WakeTrigger : uint8_t {
    WAKE_COLD_BOOT = 0,
    WAKE_TIMER,
    WAKE_BTN_GREEN,      // KEY0 (GPIO3): Active ONLY on Settings card
    WAKE_BTN_WHITE_PREV, // KEY2 (GPIO5): Previous card / move up in Settings
    WAKE_BTN_WHITE_NEXT  // KEY1 (GPIO4): Next card / move down in Settings
};

static void initWatchdog() {
#if defined(ESP_IDF_VERSION_MAJOR) && ESP_IDF_VERSION_MAJOR >= 5
    esp_task_wdt_config_t cfg = {
        .timeout_ms     = WDT_TIMEOUT_SEC * 1000U,
        .idle_core_mask = 0,
        .trigger_panic  = true
    };
    esp_task_wdt_reconfigure(&cfg);
    esp_task_wdt_add(nullptr);
#else
    esp_task_wdt_init(WDT_TIMEOUT_SEC, true);
    esp_task_wdt_add(nullptr);
#endif
}

static WakeTrigger detectWakeTrigger() {
    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (cause == ESP_SLEEP_WAKEUP_EXT1) {
        const uint64_t mask = esp_sleep_get_ext1_wakeup_status();
        // Release RTC GPIO hold/pull-ups so normal digitalRead works if needed
        rtc_gpio_deinit(static_cast<gpio_num_t>(PIN_BTN_KEY0));
        rtc_gpio_deinit(static_cast<gpio_num_t>(PIN_BTN_KEY1));
        rtc_gpio_deinit(static_cast<gpio_num_t>(PIN_BTN_KEY2));

        // Invert the 2 white buttons everywhere: KEY1=Next/Down, KEY2=Prev/Up
        if (mask & (1ULL << PIN_BTN_KEY1)) return WAKE_BTN_WHITE_NEXT;
        if (mask & (1ULL << PIN_BTN_KEY2)) return WAKE_BTN_WHITE_PREV;
        if (mask & (1ULL << PIN_BTN_KEY0)) return WAKE_BTN_GREEN;

        // Fallback direct pin sample if wake pulse was very brief
        pinMode(PIN_BTN_KEY1, INPUT);
        pinMode(PIN_BTN_KEY2, INPUT);
        pinMode(PIN_BTN_KEY0, INPUT);
        if (digitalRead(PIN_BTN_KEY1) == LOW) return WAKE_BTN_WHITE_NEXT;
        if (digitalRead(PIN_BTN_KEY2) == LOW) return WAKE_BTN_WHITE_PREV;
        return WAKE_BTN_GREEN;
    }
    if (cause == ESP_SLEEP_WAKEUP_TIMER) {
        return WAKE_TIMER;
    }
    return WAKE_COLD_BOOT;
}

static bool isQuietHours(time_t nowUtc) {
    struct tm tmLoc = {};
    localtime_r(&nowUtc, &tmLoc);
    const int h = tmLoc.tm_hour;
    if (QUIET_HOURS_START > QUIET_HOURS_END) {
        return (h >= QUIET_HOURS_START || h < QUIET_HOURS_END);
    }
    return (h >= QUIET_HOURS_START && h < QUIET_HOURS_END);
}

static bool isCoquesSafeForChime(const DashboardState& dash) {
    if (dash.weather.arsLevel >= 3) return false;
    const bool weatherFresh = dash.weather.valid &&
                              dash.weather.fetchedAtUtc > 0 &&
                              dash.nowUtc >= dash.weather.fetchedAtUtc &&
                              (dash.nowUtc - dash.weather.fetchedAtUtc) <= WEATHER_MAX_AGE_SEC;
    if (weatherFresh) {
        if (dash.weather.rainAlert48h) return false;
        if (dash.weather.windGustKmh >= COQUES_WIND_GUST_ALERT_KMH) return false;
        if (dash.weather.marineValid && dash.weather.waveHeightM >= COQUES_WAVE_ALERT_M) return false;
    }
    return true;
}

static uint32_t todayYmdKey(time_t nowUtc) {
    struct tm tmLoc = {};
    localtime_r(&nowUtc, &tmLoc);
    return static_cast<uint32_t>((tmLoc.tm_year + 1900) * 10000 +
                                 (tmLoc.tm_mon + 1) * 100 +
                                 tmLoc.tm_mday);
}

static bool isDaylightForChime(const DashboardState& dash, float depH) {
    if (dash.astro.sunValid) {
        return (depH >= dash.astro.sunriseLocalH && depH <= dash.astro.sunsetLocalH);
    }
    return (depH >= COQUES_CHIME_MIN_H && depH <= COQUES_CHIME_MAX_H);
}

static void maybePlayCoquesChime(time_t nowUtc, const DashboardState& dash) {
    if (!dash.chimeEnabled) return;
    const CoquesPlan& plan = dash.tides.coques;
    if (!dash.tides.valid || !plan.todayIsBest || !plan.hasHighCoeff) return;
    if (!isCoquesSafeForChime(dash)) return;

    const float depH = plan.todayBestDepHour;
    if (!isDaylightForChime(dash, depH)) return;

    const float nowH = dash.tides.nowLocalHour;
    if (nowH < (depH - 0.10f) || nowH > (depH + 0.35f)) return;

    const uint32_t ymd = todayYmdKey(nowUtc);
    Preferences prefs;
    if (!prefs.begin("sys", false)) return;
    const uint32_t lastYmd = prefs.getUInt("chime_ymd", 0);
    if (lastYmd != ymd) {
        Serial.println("[COQUES] Playing lively departure chime!");
        playCoquesDepartureChime();
        prefs.putUInt("chime_ymd", ymd);
    }
    prefs.end();
}

static uint32_t secondsUntilNextWake(time_t nowUtc, const DashboardState& dash) {
    struct tm tmLoc = {};
    localtime_r(&nowUtc, &tmLoc);
    const int secIntoSlot = (tmLoc.tm_min % 30) * 60 + tmLoc.tm_sec;
    int sleepSec = static_cast<int>(OFFLINE_REFRESH_INTERVAL_SEC) - secIntoSlot;
    if (sleepSec < 60) {
        sleepSec += static_cast<int>(OFFLINE_REFRESH_INTERVAL_SEC);
    }

    // Align wake exactly to today's winning Coques departure if within the upcoming slot
    const CoquesPlan& plan = dash.tides.coques;
    if (dash.chimeEnabled && dash.tides.valid && plan.todayIsBest && plan.hasHighCoeff &&
        isCoquesSafeForChime(dash)) {
        const float depH = plan.todayBestDepHour;
        if (isDaylightForChime(dash, depH)) {
            const float nowH = static_cast<float>(tmLoc.tm_hour) +
                               static_cast<float>(tmLoc.tm_min) / 60.0f +
                               static_cast<float>(tmLoc.tm_sec) / 3600.0f;
            const int secsToDep = static_cast<int>((depH - nowH) * 3600.0f);
            if (secsToDep > 60 && secsToDep < sleepSec) {
                sleepSec = secsToDep;
            }
        }
    }
    return static_cast<uint32_t>(sleepSec);
}

static void loadLastOtaCheckFromNvs() {
    if (rtcLastOtaCheck != 0) return;
    Preferences prefs;
    if (prefs.begin("sys", true)) {
        rtcLastOtaCheck = static_cast<time_t>(prefs.getLong64("ota_utc", 0));
        prefs.end();
    }
}

static void saveLastOtaCheckToNvs(time_t ts) {
    rtcLastOtaCheck = ts;
    Preferences prefs;
    if (prefs.begin("sys", false)) {
        prefs.putLong64("ota_utc", static_cast<int64_t>(ts));
        prefs.end();
    }
}

static bool loadChimeEnabledFromNvs() {
    Preferences prefs;
    if (!prefs.begin("sys", true)) return true;
    const bool en = prefs.getBool("chime_en", true);
    prefs.end();
    return en;
}

static void saveChimeEnabledToNvs(bool en) {
    Preferences prefs;
    if (prefs.begin("sys", false)) {
        prefs.putBool("chime_en", en);
        prefs.end();
    }
}

static void dumpCanvasRleToSerial(EpdGray4& epd) {
    const uint8_t* buf = epd.canvas().buffer();
    if (!buf) return;

    constexpr size_t kBufLen = (static_cast<size_t>(EPD_WIDTH) * EPD_HEIGHT) / 4;
    Serial.printf("<<<SCREENSHOT_BEGIN %u %u>>>\n", EPD_WIDTH, EPD_HEIGHT);

    size_t pos = 0;
    uint8_t pairsInLine = 0;
    while (pos < kBufLen) {
        const uint8_t val = buf[pos];
        size_t run = 1;
        while ((pos + run) < kBufLen && buf[pos + run] == val && run < 255) {
            ++run;
        }
        Serial.printf("%02X%02X", static_cast<unsigned>(run), static_cast<unsigned>(val));
        pos += run;
        ++pairsInLine;
        if (pairsInLine >= 32) {
            Serial.println();
            pairsInLine = 0;
            esp_task_wdt_reset();
        }
    }
    if (pairsInLine > 0) {
        Serial.println();
    }
    Serial.println("<<<SCREENSHOT_END>>>");
    Serial.flush();
}

static void maybeDumpScreenshotToSerial(EpdGray4& epd, const DashboardState& dash) {
    if (Serial.available() <= 0) return;

    char cmd = 0;
    while (Serial.available() > 0) {
        const char ch = static_cast<char>(Serial.read());
        if (ch == 'S' || ch == 'O' || ch == 'R' || (ch >= '1' && ch <= '6')) {
            cmd = ch;
        }
    }
    if (cmd == 0) return;

    if (cmd == 'O') {
        static DashboardState offDash;
        offDash = dash;
        offDash.weather.valid        = false;
        offDash.weather.fetchedAtUtc = 0;
        offDash.lastWifiOk           = false;
        offDash.activeView           = VIEW_DASHBOARD;
        computeOrLoadTides(offDash.nowUtc, &offDash.weather, false, offDash.tides);
        renderDashboard(epd, offDash);
    } else if (cmd == 'R') {
        static DashboardState setDash;
        setDash = dash;
        setDash.activeView      = VIEW_SETTINGS;
        setDash.settingsEntered = true;
        setDash.settingsCursor  = 0;
        renderDashboard(epd, setDash);
    } else if (cmd >= '1' && cmd <= '6') {
        static DashboardState viewDash;
        viewDash = dash;
        viewDash.activeView = static_cast<DisplayView>(cmd - '1');
        renderDashboard(epd, viewDash);
    }
    dumpCanvasRleToSerial(epd);
}

static void enterDeepSleep(uint32_t sleepSeconds) {
    // Ensure battery divider and status LED are strictly OFF before sleep
    pinMode(PIN_BAT_EN, OUTPUT);
    digitalWrite(PIN_BAT_EN, LOW);
    pinMode(PIN_LED, OUTPUT);
    digitalWrite(PIN_LED, HIGH);

    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);

    // Arm timer wakeup aligned to :00 / :30
    esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(sleepSeconds) * 1000000ULL);

    // Arm all 3 active-LOW user buttons via EXT1 (GPIO3, GPIO4, GPIO5)
    static constexpr gpio_num_t kBtnPins[3] = {
        static_cast<gpio_num_t>(PIN_BTN_KEY0),
        static_cast<gpio_num_t>(PIN_BTN_KEY1),
        static_cast<gpio_num_t>(PIN_BTN_KEY2)
    };
    const uint64_t btnMask = (1ULL << PIN_BTN_KEY0) |
                             (1ULL << PIN_BTN_KEY1) |
                             (1ULL << PIN_BTN_KEY2);
    for (int i = 0; i < 3; ++i) {
        rtc_gpio_init(kBtnPins[i]);
        rtc_gpio_set_direction(kBtnPins[i], RTC_GPIO_MODE_INPUT_ONLY);
        rtc_gpio_pullup_en(kBtnPins[i]);
        rtc_gpio_pulldown_dis(kBtnPins[i]);
    }
    esp_sleep_enable_ext1_wakeup(btnMask, ESP_EXT1_WAKEUP_ANY_LOW);

    Serial.printf("[SLEEP] Sleeping %lu s until next half-hour.\n",
                  static_cast<unsigned long>(sleepSeconds));
    Serial.flush();
    delay(10);

    esp_deep_sleep_start();
}

void setup() {
    ++rtcBootCount;

    // Immediately keep radios & LED off at boot to minimize current draw
    WiFi.mode(WIFI_OFF);
    btStop();
    pinMode(PIN_LED, OUTPUT);
    digitalWrite(PIN_LED, HIGH); // Active-LOW LED OFF

    Serial.begin(115200);
    initWatchdog();
    otaCheckPreviousRollback();

    const WakeTrigger trigger = detectWakeTrigger();
    const bool isButtonWake = (trigger == WAKE_BTN_GREEN ||
                               trigger == WAKE_BTN_WHITE_PREV ||
                               trigger == WAKE_BTN_WHITE_NEXT);

    // 1. Initialize I2C & PCF8563 RTC -> POSIX system clock (CET/CEST DST)
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
    Wire.setClock(I2C_FREQ_HZ);

    bool rtcNeedsNtp = false;
    const bool rtcOk = rtcInitAndSyncSystemClock(rtcNeedsNtp);

    // Green button does NOTHING on Cards 1..5 (sleep straight back with 0 beep / 0 E-Ink refresh)
    if (trigger == WAKE_BTN_GREEN && rtcActiveView != VIEW_SETTINGS) {
        const time_t nowTmp = time(nullptr);
        struct tm tmTmp = {};
        localtime_r(&nowTmp, &tmTmp);
        const int secIntoSlot = (tmTmp.tm_min % 30) * 60 + tmTmp.tm_sec;
        int sleepSec = static_cast<int>(OFFLINE_REFRESH_INTERVAL_SEC) - secIntoSlot;
        if (sleepSec < 60) sleepSec += static_cast<int>(OFFLINE_REFRESH_INTERVAL_SEC);
        if (rtcCoquesWakeHour >= 0.0f) {
            const float nowH = static_cast<float>(tmTmp.tm_hour) +
                               static_cast<float>(tmTmp.tm_min) / 60.0f +
                               static_cast<float>(tmTmp.tm_sec) / 3600.0f;
            const int secsToDep = static_cast<int>((rtcCoquesWakeHour - nowH) * 3600.0f);
            if (secsToDep > 60 && secsToDep < sleepSec) sleepSec = secsToDep;
        }
        enterDeepSleep(static_cast<uint32_t>(sleepSec));
    }

    if (isButtonWake) {
        playButtonBeep();
    }

    Serial.printf("\n[BOOT #%lu] Trigger=%d\n",
                  static_cast<unsigned long>(rtcBootCount), static_cast<int>(trigger));
    if (!rtcOk) {
        Serial.println("[RTC] PCF8563 init failed; falling back to system clock.");
    }
    loadLastOtaCheckFromNvs();
    bool chimeEnabled = loadChimeEnabledFromNvs();

    // 2. Read onboard SHT40 & Battery voltage
    const SensorReadings sensors = readSensors();
    Serial.printf("[SENS] T=%.1fC H=%.0f%% (ok=%d) | Bat=%.2fV (%u%%, low=%d)\n",
                  sensors.tempC, sensors.humidityPct, sensors.shtValid,
                  sensors.batteryV, sensors.batteryPct, sensors.batteryLow);

    // 3. Load cached weather from NVS (static to keep loopTask stack small)
    static WeatherCache weather;
    weather = {};
    loadWeatherCache(weather);

    // 4. Initialize 4-gray E-Ink canvas
    static EpdGray4 epd;
    const bool epdReady = epd.begin();
    if (!epdReady) {
        Serial.println("[EPD] FATAL: Framebuffer alloc failed!");
    }

    // 5. Handle 6-card multi-button navigation (2 White = cycle/move, Green = enter/validate)
    const uint8_t prevView            = rtcActiveView;
    const bool    prevSettingsEntered = rtcSettingsEntered;
    const uint8_t prevSettingsCursor  = rtcSettingsCursor;
    const bool    prevChimeEnabled    = chimeEnabled;
    bool skipDisplayRefresh  = false;
    bool portalConnected     = false;
    bool manualSyncRequested = false;
    char settingsNotice[64]  = {};

    if (!isButtonWake) {
        // Auto-return to Main Dashboard on 30-min timer wakes or cold boot
        rtcActiveView      = VIEW_DASHBOARD;
        rtcSettingsEntered = false;
        rtcSettingsCursor  = 0;
    } else if (trigger == WAKE_BTN_WHITE_PREV) {
        if (rtcActiveView == VIEW_SETTINGS && rtcSettingsEntered) {
            rtcSettingsCursor = (rtcSettingsCursor + 5) % 6;
        } else {
            rtcActiveView = (rtcActiveView + VIEW_COUNT - 1) % VIEW_COUNT;
        }
    } else if (trigger == WAKE_BTN_WHITE_NEXT) {
        if (rtcActiveView == VIEW_SETTINGS && rtcSettingsEntered) {
            rtcSettingsCursor = (rtcSettingsCursor + 1) % 6;
        } else {
            rtcActiveView = (rtcActiveView + 1) % VIEW_COUNT;
        }
    } else if (trigger == WAKE_BTN_GREEN && rtcActiveView == VIEW_SETTINGS) {
        if (!rtcSettingsEntered) {
            rtcSettingsEntered = true;
            rtcSettingsCursor  = 0;
        } else {
            switch (rtcSettingsCursor) {
                case 0: // Synchroniser maintenant (Météo + OTA)
                    manualSyncRequested = true;
                    rtcSettingsEntered  = false;
                    rtcActiveView       = VIEW_DASHBOARD;
                    break;
                case 1: // Activer / Désactiver le carillon coques
                    chimeEnabled = !chimeEnabled;
                    saveChimeEnabledToNvs(chimeEnabled);
                    break;
                case 2: // Tester le carillon coques immédiatement
                    playCoquesDepartureChime();
                    skipDisplayRefresh = true;
                    break;
                case 3: // Configurer le Wi-Fi (portail captif)
                    if (epdReady) {
                        portalConnected = runWifiSetupPortal(epd);
                    }
                    rtcSettingsEntered = false;
                    if (portalConnected) {
                        rtcActiveView = VIEW_DASHBOARD;
                    } else {
                        snprintf(settingsNotice, sizeof(settingsNotice), "Portail Wi-Fi fermé");
                    }
                    break;
                case 4: // Oublier le Wi-Fi
                    forgetWifiCredentials();
                    rtcLastSyncOk      = false;
                    rtcSettingsEntered = false;
                    snprintf(settingsNotice, sizeof(settingsNotice),
                             "Réseau Wi-Fi oublié (hors-ligne)");
                    break;
                case 5: // Retour à l'accueil
                default:
                    rtcSettingsEntered = false;
                    rtcActiveView      = VIEW_DASHBOARD;
                    break;
            }
        }
    }

    // 6. Decide whether to perform brief Wi-Fi sync (NTP -> PCF8563 + Open-Meteo)
    time_t nowUtc = time(nullptr);
    const bool hasWifi = hasStoredWifiCredentials();
    if (!hasWifi) {
        rtcLastSyncOk = false;
    }
    const bool intervalElapsed = (rtcLastOnlineSync == 0) ||
                                 (nowUtc < rtcLastOnlineSync) ||
                                 ((nowUtc - rtcLastOnlineSync) >= ONLINE_SYNC_INTERVAL_SEC);

    const bool coldBootNeedsInitialCache = (trigger == WAKE_COLD_BOOT) && hasWifi && !weather.valid;
    const bool shouldSync =
        manualSyncRequested ||
        portalConnected ||
        coldBootNeedsInitialCache ||
        (!isButtonWake &&
         hasWifi &&
         !isQuietHours(nowUtc) &&
         (intervalElapsed || rtcNeedsNtp));

    const bool shouldCheckOta =
        manualSyncRequested ||
        portalConnected ||
        (rtcLastOtaCheck == 0) ||
        (nowUtc < rtcLastOtaCheck) ||
        ((nowUtc - rtcLastOtaCheck) >= OTA_CHECK_INTERVAL_SEC);

    if (shouldSync && (hasWifi || manualSyncRequested || portalConnected)) {
        Serial.println("[NET] Starting brief online sync...");
        const SyncResult sr = performOnlineSync(weather, shouldCheckOta);
        rtcLastSyncOk       = sr.wifiConnected && (sr.ntpSynced || sr.weatherUpdated);
        rtcLastOnlineSync   = time(nullptr);
        nowUtc              = rtcLastOnlineSync;
        Serial.printf("[NET] wifi=%d ntp=%d meteo=%d marine=%d (7d=%d) ars=%d\n",
                      sr.wifiConnected, sr.ntpSynced, sr.weatherUpdated,
                      sr.marineUpdated, weather.marine7dValid, sr.arsUpdated);

        if (sr.wifiConnected && shouldCheckOta) {
            if (epdReady) {
                otaCheckAndApply(epd, sensors.batteryV);
            }
            saveLastOtaCheckToNvs(nowUtc);
            wifiDisconnectAndOff();
        }
    }

    // 7. Compute 100% offline tides & astronomy using RTC timestamp
    static DashboardState dash;
    dash = {};
    dash.nowUtc          = nowUtc;
    dash.sensors         = sensors;
    dash.weather         = weather;
    dash.lastWifiOk      = rtcLastSyncOk;
    dash.activeView      = static_cast<DisplayView>(rtcActiveView);
    dash.settingsEntered = rtcSettingsEntered;
    dash.settingsCursor  = rtcSettingsCursor;
    dash.chimeEnabled    = chimeEnabled;
    dash.lastOtaCheckUtc = rtcLastOtaCheck;
    getStoredWifiSsid(dash.savedWifiSsid, sizeof(dash.savedWifiSsid));
    strncpy(dash.settingsNotice, settingsNotice, sizeof(dash.settingsNotice) - 1);

    esp_task_wdt_reset();
    const bool weatherFresh = weather.valid &&
                              weather.fetchedAtUtc > 0 &&
                              nowUtc >= weather.fetchedAtUtc &&
                              (nowUtc - weather.fetchedAtUtc) <= WEATHER_MAX_AGE_SEC;
    computeAstronomy(nowUtc, dash.astro);
    computeOrLoadTides(nowUtc, &weather, weatherFresh, dash.tides);
    rtcCoquesWakeHour = (chimeEnabled && dash.tides.valid && dash.tides.coques.todayIsBest &&
                         dash.tides.coques.hasHighCoeff && isCoquesSafeForChime(dash))
                            ? dash.tides.coques.todayBestDepHour
                            : -1.0f;

    if (dash.tides.valid && dash.tides.coques.bestIndex >= 0) {
        const CoquesSlot& best = dash.tides.coques.slots[dash.tides.coques.bestIndex];
        char depStr[8];
        formatFrenchHour(best.depHour, depStr, sizeof(depStr));
        Serial.printf("[COQUES] Slots=%u | Best: %02d/%02d Dep=%s C.%u Stars=%u\n",
                      dash.tides.coques.count, best.day, best.month, depStr, best.coeff, best.stars);
    }
    if (dash.tides.valid && dash.tides.hobieCat.valid) {
        const HobieCatSlot& hc = dash.tides.hobieCat;
        char sStr[8], eStr[8];
        formatFrenchHour(hc.startHour, sStr, sizeof(sStr));
        formatFrenchHour(hc.endHour, eStr, sizeof(eStr));
        Serial.printf("[HOBIE] Best: %02d/%02d %s-%s (minH=%.1fm wind=%u wmo=%u)\n",
                      hc.day, hc.month, sStr, eStr, hc.minHeightM, hc.avgWindKmh, hc.maxWmo);
    }
    if (dash.tides.valid && dash.tides.portPouliguen.bestTour3h.valid) {
        const BoatTourSlot& bt = dash.tides.portPouliguen.bestTour3h;
        char sStr[8], eStr[8];
        formatFrenchHour(bt.startHour, sStr, sizeof(sStr));
        formatFrenchHour(bt.endHour, eStr, sizeof(eStr));
        Serial.printf("[BOAT] Best: %02d/%02d %s-%s (wind=%u wmo=%u dry=%d)\n",
                      bt.day, bt.month, sStr, eStr, bt.avgWindKmh, bt.maxWmo, bt.dryWeather);
    }

    // 8. Render & refresh E-Ink display, then put panel to sleep
    if (epdReady && !skipDisplayRefresh) {
        const bool useSettingsPartial =
            isButtonWake &&
            (prevView == VIEW_SETTINGS) &&
            (rtcActiveView == VIEW_SETTINGS) &&
            prevSettingsEntered &&
            rtcSettingsEntered &&
            (settingsNotice[0] == '\0') &&
            (rtcPartialCount < 10) &&
            ((rtcSettingsCursor != prevSettingsCursor) || (chimeEnabled != prevChimeEnabled));

        bool didPartial = false;
        if (useSettingsPartial) {
            constexpr int16_t PX = 352;
            constexpr int16_t PY = 108;
            constexpr int16_t PW = 424;
            constexpr int16_t PH = 358;
            constexpr size_t kWinBytes = static_cast<size_t>(PW / 8) * PH;
            uint8_t* oldWinBW = psramFound()
                                    ? static_cast<uint8_t*>(ps_malloc(kWinBytes))
                                    : static_cast<uint8_t*>(malloc(kWinBytes));
            if (!oldWinBW) {
                oldWinBW = static_cast<uint8_t*>(malloc(kWinBytes));
            }
            if (oldWinBW) {
                static DashboardState prevDash;
                prevDash = dash;
                prevDash.activeView        = VIEW_SETTINGS;
                prevDash.settingsEntered   = true;
                prevDash.settingsCursor    = prevSettingsCursor;
                prevDash.chimeEnabled      = prevChimeEnabled;
                prevDash.settingsNotice[0] = '\0';
                renderDashboard(epd, prevDash);
                epd.extractWindowBW(PX, PY, PW, PH, oldWinBW);

                renderDashboard(epd, dash);
                epd.displayPartialWindow(PX, PY, PW, PH, oldWinBW);
                free(oldWinBW);
                ++rtcPartialCount;
                didPartial = true;
                Serial.printf("[EPD] Settings partial refresh #%u\n",
                              static_cast<unsigned>(rtcPartialCount));
            }
        }

        if (!didPartial) {
            ++rtcRefreshCount;
            rtcPartialCount = 0;
            struct tm tmDisp = {};
            localtime_r(&nowUtc, &tmDisp);
            const bool isNightlyClean = !isButtonWake &&
                                        (tmDisp.tm_hour == FULL_BW_CLEAR_HOUR) &&
                                        (rtcLastCleanYday != tmDisp.tm_yday);
            const bool doCleanBw = (rtcRefreshCount == 1) || isNightlyClean;
            if (doCleanBw) {
                rtcLastCleanYday = tmDisp.tm_yday;
            }
            renderDashboard(epd, dash);
            epd.display(doCleanBw);
        }

        epd.sleep();
        maybeDumpScreenshotToSerial(epd, dash);
        otaConfirmRunningFirmware();
    }

    // 9. Play lively departure chime if today is the winning Coques departure window
    maybePlayCoquesChime(nowUtc, dash);

    // 10. Enter ultra-low-power deep sleep until next :00/:30 (or exact Coques departure)
    enterDeepSleep(secondsUntilNextWake(time(nullptr), dash));
}

void loop() {
    // Should never be reached; safeguard to guarantee deep sleep
    enterDeepSleep(OFFLINE_REFRESH_INTERVAL_SEC);
}
