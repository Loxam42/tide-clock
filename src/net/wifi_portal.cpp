#include "wifi_portal.h"
#include "config.h"
#include "hw/sensors.h"
#include "net/weather_cache.h"
#include "pins.h"

#include <Fonts/FreeSans12pt7b.h>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <esp_task_wdt.h>
#include <stdio.h>
#include <string.h>

static void renderPortalInstructions(EpdGray4& epd,
                                     const char* savedSsid,
                                     bool justForgotten) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    // Header
    c.fillRect(0, 0, EPD_WIDTH, 56, G_BLACK);
    drawCenteredTextFR(c, EPD_WIDTH / 2, 38, &FreeSansBold18pt7b, G_WHITE,
                       "RÉGLAGES · WI-FI");

    // Instruction card
    c.drawRoundRect(36, 72, EPD_WIDTH - 72, 342, 10, G_BLACK);
    c.fillRoundRect(38, 74, EPD_WIDTH - 76, 42, 8, G_LIGHT_GRAY);

    const bool hasSaved = (savedSsid != nullptr && savedSsid[0] != '\0');
    char statusBanner[64] = {};
    if (justForgotten) {
        snprintf(statusBanner, sizeof(statusBanner),
                 "Wi-Fi oublié ! Choisissez un nouveau réseau ou quittez.");
    } else if (hasSaved) {
        if (strlen(savedSsid) > 26) {
            snprintf(statusBanner, sizeof(statusBanner),
                     "Réseau actuel : %.23s...", savedSsid);
        } else {
            snprintf(statusBanner, sizeof(statusBanner),
                     "Réseau actuel : %s", savedSsid);
        }
    } else {
        snprintf(statusBanner, sizeof(statusBanner),
                 "Aucun réseau enregistré (mode 100%% hors-ligne)");
    }
    drawCenteredTextFR(c, EPD_WIDTH / 2, 102, &FreeSansBold12pt7b, G_BLACK,
                       statusBanner);

    drawTextFR(c, 68, 166, &FreeSansBold12pt7b, G_BLACK, "1.");
    drawTextFR(c, 104, 166, &FreeSans12pt7b, G_BLACK,
               "Sur votre téléphone ou tablette, ouvrez les réglages Wi-Fi.");

    drawTextFR(c, 68, 222, &FreeSansBold12pt7b, G_BLACK, "2.");
    drawTextFR(c, 104, 222, &FreeSans12pt7b, G_BLACK,
               "Choisissez le réseau Wi-Fi :");
    c.fillRoundRect(435, 194, 250, 38, 6, G_BLACK);
    drawCenteredTextFR(c, 560, 220, &FreeSansBold12pt7b, G_WHITE, PORTAL_AP_NAME);

    drawTextFR(c, 68, 280, &FreeSansBold12pt7b, G_BLACK, "3.");
    drawTextFR(c, 104, 280, &FreeSans12pt7b, G_BLACK,
               "Choisissez votre Wi-Fi ou cliquez \"Oublier le Wi-Fi\"");
    drawTextFR(c, 104, 310, &FreeSans12pt7b, G_BLACK,
               "sur la page qui s'ouvre (secours : 192.168.4.1).");

    drawTextFR(c, 68, 368, &FreeSans9pt7b, G_DARK_GRAY,
               "Note : l'horloge fonctionne aussi très bien sans Wi-Fi (marées 100% hors-ligne).");

    // Footer
    if (hasSaved) {
        drawCenteredTextFR(c, EPD_WIDTH / 2, 448, &FreeSans9pt7b, G_BLACK,
                           "Bouton Vert : Oublier le Wi-Fi  ·  Bouton Blanc : Retour (auto 3 min)");
    } else {
        drawCenteredTextFR(c, EPD_WIDTH / 2, 448, &FreeSans9pt7b, G_BLACK,
                           "Bouton Blanc : Retour à l'horloge  ·  Retour automatique après 3 min");
    }

    epd.display(false);
    epd.sleep();
}

bool runWifiSetupPortal(EpdGray4& epd) {
    WiFi.persistent(true);
    WiFi.mode(WIFI_AP_STA);

    char savedSsid[36] = {};
    getStoredWifiSsid(savedSsid, sizeof(savedSsid));
    renderPortalInstructions(epd, savedSsid, false);

    WiFiManager wm;
    wm.setDebugOutput(false);
    wm.setConfigPortalBlocking(false);
    wm.setConfigPortalTimeout(PORTAL_TIMEOUT_SEC);
    wm.setBreakAfterConfig(true);
    wm.setTitle("Horloge Marées La Baule");

    static const char* kPortalMenu[] = {"wifi", "custom", "info", "exit"};
    wm.setMenu(kPortalMenu, 4);
    wm.setCustomMenuHTML(
        "<form action='/forget' method='post'>"
        "<button class='D'>Oublier le Wi-Fi</button>"
        "</form><br/>\n");
    wm.setShowInfoErase(false);
    wm.setShowInfoUpdate(false);

    bool wifiForgottenFromWeb = false;
    wm.setWebServerCallback([&wm, &wifiForgottenFromWeb]() {
        auto handleForget = [&wm, &wifiForgottenFromWeb]() {
            forgetWifiCredentials();
            wifiForgottenFromWeb = true;

            static const char kForgetHtml[] =
                "<!DOCTYPE html><html lang='fr'><head>"
                "<meta charset='UTF-8'>"
                "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                "<title>Wi-Fi oublié</title>"
                "<style>"
                "body{font-family:verdana,sans-serif;text-align:center;margin:24px;}"
                ".wrap{display:inline-block;text-align:left;min-width:260px;max-width:460px;width:100%;}"
                ".msg{padding:16px;margin:16px 0;border:1px solid #eee;border-left:5px solid #5cb85c;border-radius:.3rem;}"
                "button{cursor:pointer;border:0;border-radius:.3rem;background:#1fa3ec;color:#fff;line-height:2.4rem;font-size:1.1rem;width:100%;}"
                "</style></head><body><div class='wrap'>"
                "<h1>Wi-Fi oublié</h1>"
                "<div class='msg'>Le réseau enregistré a été effacé. "
                "L'horloge fonctionne désormais 100 % hors-ligne.</div>"
                "<form action='/wifi' method='get'><button>Choisir un nouveau Wi-Fi</button></form><br/>"
                "<form action='/exit' method='get'><button style='background:#555'>Retour à l'horloge</button></form>"
                "</div></body></html>";

            wm.server->sendHeader("Cache-Control", "no-store");
            wm.server->send(200, "text/html; charset=UTF-8", kForgetHtml);
        };

        wm.server->on("/forget", handleForget);
        wm.server->on("/erase", handleForget);
    });

    // Non-blocking start so we can feed WDT, blink LED, and handle KEY0/KEY1
    wm.startConfigPortal(PORTAL_AP_NAME);

    pinMode(PIN_BTN_KEY0, INPUT);
    pinMode(PIN_BTN_KEY1, INPUT);
    pinMode(PIN_BTN_KEY2, INPUT);
    pinMode(PIN_LED, OUTPUT);

    bool connected = false;
    const uint32_t startMs = millis();
    const uint32_t timeoutMs = static_cast<uint32_t>(PORTAL_TIMEOUT_SEC) * 1000UL;
    uint32_t lastBlinkMs = 0;
    bool ledOn = false;

    while ((millis() - startMs) < timeoutMs) {
        esp_task_wdt_reset();

        if (wm.process()) {
            // Connected to target Wi-Fi!
            connected = (WiFi.status() == WL_CONNECTED);
            break;
        }

        if (!wm.getConfigPortalActive()) {
            // Portal exited via web "/exit" button
            break;
        }

        if (wifiForgottenFromWeb) {
            wifiForgottenFromWeb = false;
            savedSsid[0] = '\0';
            playButtonBeep();
            renderPortalInstructions(epd, savedSsid, true);
        }

        // Physical button [1] (KEY0 / GPIO3): Forget saved Wi-Fi directly
        if (savedSsid[0] != '\0' && digitalRead(PIN_BTN_KEY0) == LOW) {
            delay(50);
            if (digitalRead(PIN_BTN_KEY0) == LOW) {
                const uint32_t relStart = millis();
                while (digitalRead(PIN_BTN_KEY0) == LOW && (millis() - relStart) < 500) {
                    esp_task_wdt_reset();
                    delay(20);
                }
                forgetWifiCredentials();
                savedSsid[0] = '\0';
                playButtonBeep();
                renderPortalInstructions(epd, savedSsid, true);
            }
        }

        // Allow user to abort portal cleanly with either White button (KEY1 or KEY2)
        if (digitalRead(PIN_BTN_KEY1) == LOW || digitalRead(PIN_BTN_KEY2) == LOW) {
            delay(40);
            if (digitalRead(PIN_BTN_KEY1) == LOW || digitalRead(PIN_BTN_KEY2) == LOW) {
                break;
            }
        }

        if (millis() - lastBlinkMs >= 400) {
            lastBlinkMs = millis();
            ledOn = !ledOn;
            digitalWrite(PIN_LED, ledOn ? LOW : HIGH); // Active-LOW LED
        }
        delay(20);
    }

    digitalWrite(PIN_LED, HIGH); // LED OFF
    wm.stopConfigPortal();

    if (connected) {
        markWifiConfigured(true);
    }

    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
    return connected;
}
