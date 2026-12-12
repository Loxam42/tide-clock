#include "wifi_portal.h"
#include "config.h"
#include "net/weather_cache.h"
#include "pins.h"

#include <Fonts/FreeSans12pt7b.h>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <esp_task_wdt.h>

static void renderPortalInstructions(EpdGray4& epd) {
    Gray4Canvas& c = epd.canvas();
    c.fillScreen(G_WHITE);

    // Header
    c.fillRect(0, 0, EPD_WIDTH, 56, G_BLACK);
    drawCenteredTextFR(c, EPD_WIDTH / 2, 38, &FreeSansBold18pt7b, G_WHITE,
                       "CONFIGURATION WI-FI");

    // Instruction card
    c.drawRoundRect(36, 80, EPD_WIDTH - 72, 320, 10, G_BLACK);
    c.fillRoundRect(38, 82, EPD_WIDTH - 76, 44, 8, G_LIGHT_GRAY);
    drawCenteredTextFR(c, EPD_WIDTH / 2, 112, &FreeSansBold12pt7b, G_BLACK,
                       "Connectez l'horloge à votre box Internet");

    drawTextFR(c, 68, 175, &FreeSansBold12pt7b, G_BLACK, "1.");
    drawTextFR(c, 104, 175, &FreeSans12pt7b, G_BLACK,
               "Sur votre téléphone ou tablette, ouvrez les réglages Wi-Fi.");

    drawTextFR(c, 68, 232, &FreeSansBold12pt7b, G_BLACK, "2.");
    drawTextFR(c, 104, 232, &FreeSans12pt7b, G_BLACK,
               "Choisissez le réseau Wi-Fi :");
    c.fillRoundRect(435, 204, 250, 38, 6, G_BLACK);
    drawCenteredTextFR(c, 560, 230, &FreeSansBold12pt7b, G_WHITE, PORTAL_AP_NAME);

    drawTextFR(c, 68, 290, &FreeSansBold12pt7b, G_BLACK, "3.");
    drawTextFR(c, 104, 290, &FreeSans12pt7b, G_BLACK,
               "Une page s'ouvre : sélectionnez votre Wi-Fi maison et");
    drawTextFR(c, 104, 320, &FreeSans12pt7b, G_BLACK,
               "entrez le mot de passe (adresse secours : 192.168.4.1).");

    drawTextFR(c, 68, 372, &FreeSans9pt7b, G_DARK_GRAY,
               "Note : l'horloge fonctionne aussi très bien sans Wi-Fi (marées 100% hors-ligne).");

    // Footer
    drawCenteredTextFR(c, EPD_WIDTH / 2, 446, &FreeSans9pt7b, G_BLACK,
                       "Appuyez sur le bouton [2] pour annuler · Retour automatique après 3 min");

    epd.display(false);
    epd.sleep();
}

bool runWifiSetupPortal(EpdGray4& epd) {
    renderPortalInstructions(epd);

    WiFi.persistent(true);
    WiFi.mode(WIFI_AP_STA);

    WiFiManager wm;
    wm.setDebugOutput(false);
    wm.setConfigPortalBlocking(false);
    wm.setConfigPortalTimeout(PORTAL_TIMEOUT_SEC);
    wm.setBreakAfterConfig(true);
    wm.setTitle("Horloge Marées La Baule");

    // Non-blocking start so we can feed WDT, blink LED, and allow KEY1 cancel
    wm.startConfigPortal(PORTAL_AP_NAME);

    pinMode(PIN_BTN_KEY1, INPUT);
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

        // Allow user to abort portal cleanly with KEY1 (GPIO4)
        if (digitalRead(PIN_BTN_KEY1) == LOW) {
            delay(40);
            if (digitalRead(PIN_BTN_KEY1) == LOW) {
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
