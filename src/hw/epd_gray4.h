#pragma once

#include <Adafruit_GFX.h>
#include <Arduino.h>

// 7.5" reTerminal E1001 resolution (800x480)
static constexpr uint16_t EPD_WIDTH  = 800;
static constexpr uint16_t EPD_HEIGHT = 480;

// 4-Level Grayscale palette
static constexpr uint8_t G_BLACK      = 0;
static constexpr uint8_t G_DARK_GRAY  = 1;
static constexpr uint8_t G_LIGHT_GRAY = 2;
static constexpr uint8_t G_WHITE      = 3;

class Gray4Canvas : public Adafruit_GFX {
public:
    Gray4Canvas(uint16_t w, uint16_t h);
    ~Gray4Canvas();

    bool     begin();
    void     drawPixel(int16_t x, int16_t y, uint16_t color) override;
    void     fillScreen(uint16_t color) override;
    uint8_t  getPixel(int16_t x, int16_t y) const;
    uint8_t* buffer() const { return _buf; }

private:
    uint8_t* _buf;
};

class EpdGray4 {
public:
    EpdGray4();

    bool begin();
    Gray4Canvas& canvas() { return _canvas; }

    // Upload canvas and refresh display.
    // If clearFirst is true, performs a 1-bit B/W flash clean before Gray4 render
    // to prevent any long-term micro-ghosting.
    void display(bool clearFirst = false);

    // Power off panel and enter UC8179 deep sleep (0x07, 0xA5).
    void sleep();

private:
    Gray4Canvas _canvas;
    bool        _initialized;

    void hwReset();
    void checkBusy(uint32_t timeoutMs = 15000);
    void writeCommand(uint8_t cmd);
    void writeData(uint8_t data);
    void writeLUT(uint8_t cmd, const uint8_t* lut, uint16_t len);
    void initBWMode();
    void initGrayMode();
    void uploadBWClear(uint8_t fillByte);
    void uploadGray4Frame();
    void refreshDisplay();
};

// ============================================================================
// French UTF-8 Typography Helpers (renders accents + degree sign cleanly
// over standard Adafruit_GFX FreeSans* ASCII fonts without extra font bloat)
// ============================================================================
int16_t measureTextFR(const GFXfont* font, const char* utf8Text);

void drawTextFR(Gray4Canvas& canvas, int16_t x, int16_t y,
                const GFXfont* font, uint8_t color, const char* utf8Text);

void drawCenteredTextFR(Gray4Canvas& canvas, int16_t cx, int16_t y,
                        const GFXfont* font, uint8_t color, const char* utf8Text);

void drawRightTextFR(Gray4Canvas& canvas, int16_t rightX, int16_t y,
                     const GFXfont* font, uint8_t color, const char* utf8Text);
