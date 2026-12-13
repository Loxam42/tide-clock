#include "ota_updater.h"
#include "config.h"

#include <ArduinoJson.h>
#include <Fonts/FreeSans12pt7b.h>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>
#include <stdio.h>
#include <string.h>

static constexpr const char* NVS_NS_OTA = "ota";

static void renderOtaUpdatingScreen(EpdGray4& epd, const char* newVersion) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    c.fillRect(0, 0, EPD_WIDTH, 56, G_BLACK);
    drawCenteredTextFR(c, EPD_WIDTH / 2, 38, &FreeSansBold18pt7b, G_WHITE,
                       "MISE À JOUR LOGICIELLE");

    c.drawRoundRect(56, 108, EPD_WIDTH - 112, 236, 10, G_BLACK);
    c.fillRoundRect(58, 110, EPD_WIDTH - 116, 44, 8, G_LIGHT_GRAY);
    drawCenteredTextFR(c, EPD_WIDTH / 2, 139, &FreeSansBold12pt7b, G_BLACK,
                       "Téléchargement et vérification en cours...");

    char verLine[80];
    snprintf(verLine, sizeof(verLine), "Version actuelle : %s   ->   Nouvelle : %s",
             FW_VERSION, newVersion);
    drawCenteredTextFR(c, EPD_WIDTH / 2, 212, &FreeSans12pt7b, G_BLACK, verLine);

    drawCenteredTextFR(c, EPD_WIDTH / 2, 272, &FreeSans9pt7b, G_DARK_GRAY,
                       "Ne pas débrancher · Redémarrage automatique dans quelques secondes.");

    drawCenteredTextFR(c, EPD_WIDTH / 2, 430, &FreeSans9pt7b, G_DARK_GRAY,
                       "Protection anti-panne active (retour automatique en cas d'erreur)");

    epd.display(false);
    epd.sleep();
}

void otaCheckPreviousRollback() {
    Preferences prefs;
    if (!prefs.begin(NVS_NS_OTA, false)) return;

    char pending[32] = {};
    prefs.getString("pending_ver", pending, sizeof(pending));
    if (pending[0] != '\0' && strcmp(pending, FW_VERSION) != 0) {
        Serial.printf("[OTA] Rollback detected! Blacklisting failed version: %s\n", pending);
        prefs.putString("failed_ver", pending);
        prefs.remove("pending_ver");
    }
    prefs.end();
}

void otaConfirmRunningFirmware() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (running) {
        esp_ota_img_states_t otaState = ESP_OTA_IMG_UNDEFINED;
        if (esp_ota_get_state_partition(running, &otaState) == ESP_OK &&
            otaState == ESP_OTA_IMG_PENDING_VERIFY) {
            if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
                Serial.printf("[OTA] Firmware %s confirmed valid (rollback cancelled).\n",
                              FW_VERSION);
            }
        }
    }

    Preferences prefs;
    if (prefs.begin(NVS_NS_OTA, false)) {
        char pending[32] = {};
        prefs.getString("pending_ver", pending, sizeof(pending));
        if (pending[0] != '\0' && strcmp(pending, FW_VERSION) == 0) {
            prefs.remove("pending_ver");
            prefs.remove("failed_ver");
        }
        prefs.end();
    }
}

bool otaCheckAndApply(EpdGray4& epd, float batteryV) {
    if (WiFi.status() != WL_CONNECTED) {
        Serial.printf("[OTA] Skipped: WiFi not connected (status=%d).\n", WiFi.status());
        return false;
    }

    if (batteryV > 2.50f && batteryV < OTA_MIN_BATTERY_VOLTAGE) {
        Serial.printf("[OTA] Skipped: battery %.2fV < %.2fV safety threshold.\n",
                      batteryV, OTA_MIN_BATTERY_VOLTAGE);
        return false;
    }

    // 1. Fetch manifest.json from GitHub Releases in a tight scope so TLS buffers
    //    are released before starting the firmware binary download.
    char newVer[32] = {};
    char binUrl[256] = {};
    char expSha[65] = {};
    {
        WiFiClientSecure client;
        client.setInsecure();
        client.setTimeout(OTA_HTTP_TIMEOUT_MS / 1000 + 1);

        HTTPClient http;
        http.setTimeout(OTA_HTTP_TIMEOUT_MS);
        http.setConnectTimeout(OTA_HTTP_TIMEOUT_MS);
        http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
        http.useHTTP10(true);

        if (!http.begin(client, OTA_MANIFEST_URL)) {
            Serial.println("[OTA] Manifest http.begin failed.");
            return false;
        }

        esp_task_wdt_reset();
        const int code = http.GET();
        if (code != HTTP_CODE_OK) {
            Serial.printf("[OTA] Manifest HTTP %d (no update applied).\n", code);
            http.end();
            return false;
        }

        JsonDocument doc;
        const DeserializationError err = deserializeJson(doc, http.getStream());
        http.end();
        if (err) {
            Serial.printf("[OTA] Manifest JSON error: %s\n", err.c_str());
            return false;
        }

        strncpy(newVer, doc["version"] | "", sizeof(newVer) - 1);
        strncpy(binUrl, doc["url"]     | "", sizeof(binUrl) - 1);
        strncpy(expSha, doc["sha256"]  | "", sizeof(expSha) - 1);
    }

    if (newVer[0] == '\0' || binUrl[0] == '\0') {
        Serial.println("[OTA] Manifest missing version or url.");
        return false;
    }

    if (strcmp(newVer, FW_VERSION) == 0) {
        Serial.printf("[OTA] Firmware %s is up to date.\n", FW_VERSION);
        return false;
    }

    // Skip version if it previously failed verification and rolled back
    {
        Preferences prefs;
        if (prefs.begin(NVS_NS_OTA, true)) {
            char failedVer[32] = {};
            prefs.getString("failed_ver", failedVer, sizeof(failedVer));
            prefs.end();
            if (failedVer[0] != '\0' && strcmp(failedVer, newVer) == 0) {
                Serial.printf("[OTA] Skipping previously rolled-back version: %s\n", newVer);
                return false;
            }
        }
    }

    Serial.printf("[OTA] Update available: %s -> %s\n", FW_VERSION, newVer);
    renderOtaUpdatingScreen(epd, newVer);

    // 2. Stream firmware binary into inactive OTA partition with SHA-256 verification
    WiFiClientSecure dlClient;
    dlClient.setInsecure();
    dlClient.setTimeout(OTA_HTTP_TIMEOUT_MS / 1000 + 1);

    HTTPClient dlHttp;
    dlHttp.setTimeout(OTA_HTTP_TIMEOUT_MS);
    dlHttp.setConnectTimeout(OTA_HTTP_TIMEOUT_MS);
    dlHttp.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);

    if (!dlHttp.begin(dlClient, binUrl)) {
        Serial.println("[OTA] Binary URL begin() failed.");
        return false;
    }

    esp_task_wdt_reset();
    const int dlCode = dlHttp.GET();
    if (dlCode != HTTP_CODE_OK) {
        Serial.printf("[OTA] Binary HTTP %d.\n", dlCode);
        dlHttp.end();
        return false;
    }

    const int contentLen = dlHttp.getSize();
    const size_t updateSize = (contentLen > 0) ? static_cast<size_t>(contentLen) : UPDATE_SIZE_UNKNOWN;
    if (!Update.begin(updateSize, U_FLASH)) {
        Serial.printf("[OTA] Update.begin failed: %s\n", Update.errorString());
        dlHttp.end();
        return false;
    }

    if (strlen(expSha) == 64 && !Update.setSHA256(expSha)) {
        Serial.printf("[OTA] Invalid SHA-256 string in manifest: %s\n", expSha);
        Update.abort();
        dlHttp.end();
        return false;
    }

    constexpr size_t kOtaChunkSize = 4096;
    uint8_t* buf = static_cast<uint8_t*>(malloc(kOtaChunkSize));
    if (!buf) {
        Serial.println("[OTA] Failed to allocate download buffer.");
        Update.abort();
        dlHttp.end();
        return false;
    }

    WiFiClient* stream = dlHttp.getStreamPtr();
    size_t totalWritten = 0;
    uint32_t lastDataMs = millis();

    while (dlHttp.connected() && (contentLen <= 0 || totalWritten < static_cast<size_t>(contentLen))) {
        esp_task_wdt_reset();
        const size_t avail = stream->available();
        if (avail > 0) {
            const size_t toRead = (avail > kOtaChunkSize) ? kOtaChunkSize : avail;
            const int readLen = stream->readBytes(buf, toRead);
            if (readLen > 0) {
                if (Update.write(buf, static_cast<size_t>(readLen)) != static_cast<size_t>(readLen)) {
                    Serial.printf("[OTA] Update.write error: %s\n", Update.errorString());
                    free(buf);
                    Update.abort();
                    dlHttp.end();
                    return false;
                }
                totalWritten += static_cast<size_t>(readLen);
                lastDataMs = millis();
            }
        } else {
            if (!stream->connected()) break;
            if (millis() - lastDataMs > OTA_HTTP_TIMEOUT_MS) {
                Serial.println("[OTA] Stream read timeout.");
                free(buf);
                Update.abort();
                dlHttp.end();
                return false;
            }
            delay(5);
        }
    }
    free(buf);
    dlHttp.end();

    if (contentLen > 0 && totalWritten != static_cast<size_t>(contentLen)) {
        Serial.printf("[OTA] Incomplete download (%u / %d bytes).\n",
                      static_cast<unsigned>(totalWritten), contentLen);
        Update.abort();
        return false;
    }

    if (!Update.end(true) || !Update.isFinished()) {
        Serial.printf("[OTA] Update.end failed: %s\n", Update.errorString());
        Update.abort();
        return false;
    }

    // Record pending version in NVS so rollback detection works on next boot
    {
        Preferences prefs;
        if (prefs.begin(NVS_NS_OTA, false)) {
            prefs.putString("pending_ver", newVer);
            prefs.end();
        }
    }

    Serial.printf("[OTA] Flashed %s (%u bytes). Rebooting...\n",
                  newVer, static_cast<unsigned>(totalWritten));
    Serial.flush();

    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
    delay(100);
    ESP.restart();
    return true;
}
