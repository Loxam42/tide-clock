#include "epd_gray4.h"
#include "pins.h"

#include <SPI.h>
#include <esp_heap_caps.h>
#include <esp_task_wdt.h>
#include <stdlib.h>
#include <string.h>

static SPIClass    s_hspi(HSPI);
static SPISettings s_spiSet(4000000, MSBFIRST, SPI_MODE0);

// UC8179 4-level grayscale LUT tables (from Seeed_GFX / OSHW-reTerminal-Series-E-D)
static const uint8_t LUT_VCOM_GRAY[] = {
    0x00, 0x00, 0x06, 0x08, 0x07, 0x01,
    0x00, 0x06, 0x0A, 0x0B, 0x0A, 0x01,
    0x00, 0x03, 0x03, 0x00, 0x00, 0x03,
    0x00, 0x05, 0x09, 0x06, 0x06, 0x01,
    0x00, 0x02, 0x02, 0x0A, 0x0A, 0x01,
    0x00, 0x0A, 0x11, 0x06, 0x07, 0x01,
    0x00, 0x02, 0x01, 0x02, 0x01, 0x01,
};

static const uint8_t LUT_WW_GRAY[] = {
    0x15, 0x00, 0x06, 0x08, 0x07, 0x01,
    0x54, 0x06, 0x0A, 0x0B, 0x0A, 0x01,
    0x90, 0x03, 0x03, 0x00, 0x00, 0x03,
    0x2A, 0x05, 0x09, 0x06, 0x06, 0x01,
    0xAA, 0x02, 0x02, 0x0A, 0x0A, 0x01,
    0x00, 0x0A, 0x11, 0x06, 0x07, 0x01,
    0x28, 0x02, 0x01, 0x02, 0x01, 0x01,
};

static const uint8_t LUT_KW_GRAY[] = {
    0x2A, 0x00, 0x06, 0x08, 0x07, 0x01,
    0x59, 0x06, 0x0A, 0x0B, 0x0A, 0x01,
    0x90, 0x03, 0x03, 0x00, 0x00, 0x03,
    0x5A, 0x05, 0x09, 0x06, 0x06, 0x01,
    0xA8, 0x02, 0x02, 0x0A, 0x0A, 0x01,
    0x45, 0x0A, 0x11, 0x06, 0x07, 0x01,
    0xA8, 0x02, 0x01, 0x02, 0x01, 0x01,
};

static const uint8_t LUT_WK_GRAY[] = {
    0x16, 0x00, 0x06, 0x08, 0x07, 0x01,
    0xA0, 0x06, 0x0A, 0x0B, 0x0A, 0x01,
    0x90, 0x03, 0x03, 0x00, 0x00, 0x03,
    0x99, 0x05, 0x09, 0x06, 0x06, 0x01,
    0xA0, 0x02, 0x02, 0x0A, 0x0A, 0x01,
    0x40, 0x0A, 0x11, 0x06, 0x07, 0x01,
    0x20, 0x02, 0x01, 0x02, 0x01, 0x01,
};

static const uint8_t LUT_KK_GRAY[] = {
    0x26, 0x00, 0x06, 0x08, 0x07, 0x01,
    0x6A, 0x06, 0x0A, 0x0B, 0x0A, 0x01,
    0x90, 0x03, 0x03, 0x00, 0x00, 0x03,
    0x65, 0x05, 0x09, 0x06, 0x06, 0x01,
    0x50, 0x02, 0x02, 0x0A, 0x0A, 0x01,
    0x10, 0x0A, 0x11, 0x06, 0x07, 0x01,
    0x10, 0x02, 0x01, 0x02, 0x01, 0x01,
};

static const uint8_t CMD_USER_GRAY[] = {
    0x17, 0x3F, 0x3F, 0x07, 0x06, 0x12,
};

// ============================================================================
// Gray4Canvas
// ============================================================================

Gray4Canvas::Gray4Canvas(uint16_t w, uint16_t h)
    : Adafruit_GFX(w, h), _buf(nullptr) {}

Gray4Canvas::~Gray4Canvas() {
    if (_buf) {
        free(_buf);
        _buf = nullptr;
    }
}

bool Gray4Canvas::begin() {
    if (_buf) return true;
    const size_t sz = (static_cast<size_t>(_width) * _height) / 4;
    if (psramFound()) {
        _buf = static_cast<uint8_t*>(ps_malloc(sz));
    }
    if (!_buf) {
        _buf = static_cast<uint8_t*>(malloc(sz));
    }
    if (_buf) {
        memset(_buf, 0xFF, sz);
    }
    return _buf != nullptr;
}

void Gray4Canvas::drawPixel(int16_t x, int16_t y, uint16_t color) {
    if (!_buf || x < 0 || x >= width() || y < 0 || y >= height()) return;

    int16_t rx = x;
    int16_t ry = y;
    switch (getRotation()) {
        case 1: rx = _width - 1 - y;  ry = x; break;
        case 2: rx = _width - 1 - x;  ry = _height - 1 - y; break;
        case 3: rx = y;               ry = _height - 1 - x; break;
        default: break;
    }

    const uint8_t  g     = color & 0x03;
    const uint32_t idx   = static_cast<uint32_t>(ry) * (_width / 4) + (rx / 4);
    const uint8_t  shift = (3 - (rx & 3)) * 2;
    _buf[idx] = (_buf[idx] & ~(0x03 << shift)) | (g << shift);
}

void Gray4Canvas::fillScreen(uint16_t color) {
    if (!_buf) return;
    const uint8_t g    = color & 0x03;
    const uint8_t fill = static_cast<uint8_t>((g << 6) | (g << 4) | (g << 2) | g);
    memset(_buf, fill, (static_cast<size_t>(_width) * _height) / 4);
}

uint8_t Gray4Canvas::getPixel(int16_t x, int16_t y) const {
    if (!_buf || x < 0 || x >= _width || y < 0 || y >= _height) return G_WHITE;
    const uint32_t idx   = static_cast<uint32_t>(y) * (_width / 4) + (x / 4);
    const uint8_t  shift = (3 - (x & 3)) * 2;
    return (_buf[idx] >> shift) & 0x03;
}

// ============================================================================
// EpdGray4
// ============================================================================

EpdGray4::EpdGray4() : _canvas(EPD_WIDTH, EPD_HEIGHT), _initialized(false) {}

bool EpdGray4::begin() {
    if (!_initialized) {
        pinMode(PIN_EPD_CS, OUTPUT);   digitalWrite(PIN_EPD_CS, HIGH);
        pinMode(PIN_EPD_DC, OUTPUT);   digitalWrite(PIN_EPD_DC, HIGH);
        pinMode(PIN_EPD_RST, OUTPUT);  digitalWrite(PIN_EPD_RST, HIGH);
        pinMode(PIN_EPD_BUSY, INPUT);

        s_hspi.begin(PIN_EPD_SCK, -1, PIN_EPD_MOSI, -1);
        _initialized = true;
    }
    return _canvas.begin();
}

void EpdGray4::hwReset() {
    digitalWrite(PIN_EPD_RST, HIGH);
    delay(5);
    digitalWrite(PIN_EPD_RST, LOW);
    delay(10);
    digitalWrite(PIN_EPD_RST, HIGH);
    delay(10);
    checkBusy();
}

void EpdGray4::checkBusy(uint32_t timeoutMs) {
    delay(10);
    const uint32_t start = millis();
    while (digitalRead(PIN_EPD_BUSY) == LOW) {
        if (millis() - start >= timeoutMs) {
            break;
        }
        esp_task_wdt_reset();
        delay(10);
    }
}

void EpdGray4::writeCommand(uint8_t cmd) {
    s_hspi.beginTransaction(s_spiSet);
    digitalWrite(PIN_EPD_DC, LOW);
    digitalWrite(PIN_EPD_CS, LOW);
    s_hspi.transfer(cmd);
    digitalWrite(PIN_EPD_CS, HIGH);
    digitalWrite(PIN_EPD_DC, HIGH);
    s_hspi.endTransaction();
}

void EpdGray4::writeData(uint8_t data) {
    s_hspi.beginTransaction(s_spiSet);
    digitalWrite(PIN_EPD_CS, LOW);
    s_hspi.transfer(data);
    digitalWrite(PIN_EPD_CS, HIGH);
    s_hspi.endTransaction();
}

void EpdGray4::writeLUT(uint8_t cmd, const uint8_t* lut, uint16_t len) {
    writeCommand(cmd);
    s_hspi.beginTransaction(s_spiSet);
    digitalWrite(PIN_EPD_CS, LOW);
    for (uint16_t i = 0; i < len; ++i) {
        s_hspi.transfer(lut[i]);
    }
    digitalWrite(PIN_EPD_CS, HIGH);
    s_hspi.endTransaction();
}

void EpdGray4::initBWMode() {
    hwReset();
    writeCommand(0x00); // Panel Setting: internal OTP LUT for clean 1-bit flash
    writeData(0x1F);
    writeCommand(0x04); // Power ON
    delay(50);
    checkBusy();
    writeCommand(0x61); // Resolution 800x480
    writeData(EPD_WIDTH >> 8);
    writeData(EPD_WIDTH & 0xFF);
    writeData(EPD_HEIGHT >> 8);
    writeData(EPD_HEIGHT & 0xFF);
}

void EpdGray4::initPartialMode() {
    hwReset();
    writeCommand(0x00); // Panel Setting: internal OTP LUT
    writeData(0x1F);
    writeCommand(0x04); // Power ON
    delay(80);
    checkBusy();
    writeCommand(0x61); // Resolution 800x480
    writeData(EPD_WIDTH >> 8);
    writeData(EPD_WIDTH & 0xFF);
    writeData(EPD_HEIGHT >> 8);
    writeData(EPD_HEIGHT & 0xFF);
    writeCommand(0xE0); // Cascade setting: active temperature
    writeData(0x02);
    writeCommand(0xE5); // Force temperature for fast partial waveform
    writeData(0x6E);
}

void EpdGray4::initGrayMode() {
    hwReset();

    writeCommand(0x01); // Power setting
    writeData(0x07);
    writeData(CMD_USER_GRAY[0]);
    writeData(CMD_USER_GRAY[1]);
    writeData(CMD_USER_GRAY[2]);
    writeData(CMD_USER_GRAY[3]);

    writeCommand(0x30); // PLL
    writeData(CMD_USER_GRAY[4]);

    writeCommand(0x82); // VCOM DC
    writeData(CMD_USER_GRAY[5]);

    writeCommand(0x06); // Booster
    writeData(0x27);
    writeData(0x27);
    writeData(0x28);
    writeData(0x17);

    writeCommand(0x04); // Power ON
    delay(80);
    checkBusy();

    writeCommand(0x00); // Panel Setting: REG LUT, 800x480
    writeData(0x3F);

    writeCommand(0xE3); // Power saving
    writeData(0x88);

    writeCommand(0x50); // VCOM and Data interval
    writeData(0x10);
    writeData(0x07);

    writeCommand(0x52); // PLL setting
    writeData(0x00);

    writeCommand(0x61); // Resolution 800x480
    writeData(EPD_WIDTH >> 8);
    writeData(EPD_WIDTH & 0xFF);
    writeData(EPD_HEIGHT >> 8);
    writeData(EPD_HEIGHT & 0xFF);

    writeLUT(0x20, LUT_VCOM_GRAY, sizeof(LUT_VCOM_GRAY));
    checkBusy();
    writeLUT(0x21, LUT_WW_GRAY, sizeof(LUT_WW_GRAY));
    checkBusy();
    writeLUT(0x22, LUT_KW_GRAY, sizeof(LUT_KW_GRAY));
    checkBusy();
    writeLUT(0x23, LUT_WK_GRAY, sizeof(LUT_WK_GRAY));
    writeLUT(0x24, LUT_KK_GRAY, sizeof(LUT_KK_GRAY));
}

void EpdGray4::uploadBWClear(uint8_t fillByte) {
    const uint32_t totalBytes = (static_cast<uint32_t>(EPD_WIDTH) * EPD_HEIGHT) / 8;
    writeCommand(0x10);
    s_hspi.beginTransaction(s_spiSet);
    digitalWrite(PIN_EPD_CS, LOW);
    for (uint32_t i = 0; i < totalBytes; ++i) s_hspi.transfer(0xFF);
    digitalWrite(PIN_EPD_CS, HIGH);
    s_hspi.endTransaction();

    writeCommand(0x13);
    s_hspi.beginTransaction(s_spiSet);
    digitalWrite(PIN_EPD_CS, LOW);
    for (uint32_t i = 0; i < totalBytes; ++i) s_hspi.transfer(fillByte);
    digitalWrite(PIN_EPD_CS, HIGH);
    s_hspi.endTransaction();
}

void EpdGray4::uploadGray4Frame() {
    const uint32_t bytesPerRow = EPD_WIDTH / 4;
    uint8_t        rowOut[EPD_WIDTH / 8];

    // Bit plane 0 -> DTM1 (0x10)
    writeCommand(0x10);
    s_hspi.beginTransaction(s_spiSet);
    digitalWrite(PIN_EPD_CS, LOW);
    for (uint16_t row = 0; row < EPD_HEIGHT; ++row) {
        const uint8_t* rp = _canvas.buffer() + static_cast<uint32_t>(row) * bytesPerRow;
        for (uint16_t col8 = 0; col8 < EPD_WIDTH / 8; ++col8) {
            uint8_t out = 0;
            for (uint8_t bit = 0; bit < 8; ++bit) {
                const uint16_t px    = col8 * 8 + bit;
                const uint32_t idx   = px / 4;
                const uint8_t  shift = (3 - (px & 3)) * 2;
                const uint8_t  gray  = 3 - ((rp[idx] >> shift) & 0x03);
                if (gray & 0x01) out |= (0x80 >> bit);
            }
            rowOut[col8] = out;
        }
        s_hspi.transferBytes(rowOut, nullptr, sizeof(rowOut));
    }
    digitalWrite(PIN_EPD_CS, HIGH);
    s_hspi.endTransaction();

    // Bit plane 1 -> DTM2 (0x13)
    writeCommand(0x13);
    s_hspi.beginTransaction(s_spiSet);
    digitalWrite(PIN_EPD_CS, LOW);
    for (uint16_t row = 0; row < EPD_HEIGHT; ++row) {
        const uint8_t* rp = _canvas.buffer() + static_cast<uint32_t>(row) * bytesPerRow;
        for (uint16_t col8 = 0; col8 < EPD_WIDTH / 8; ++col8) {
            uint8_t out = 0;
            for (uint8_t bit = 0; bit < 8; ++bit) {
                const uint16_t px    = col8 * 8 + bit;
                const uint32_t idx   = px / 4;
                const uint8_t  shift = (3 - (px & 3)) * 2;
                const uint8_t  gray  = 3 - ((rp[idx] >> shift) & 0x03);
                if (gray & 0x02) out |= (0x80 >> bit);
            }
            rowOut[col8] = out;
        }
        s_hspi.transferBytes(rowOut, nullptr, sizeof(rowOut));
    }
    digitalWrite(PIN_EPD_CS, HIGH);
    s_hspi.endTransaction();
}

void EpdGray4::refreshDisplay() {
    writeCommand(0x12);
    delay(80);
    checkBusy();
}

void EpdGray4::display(bool clearFirst) {
    if (!_canvas.buffer()) return;

    if (clearFirst) {
        initBWMode();
        uploadBWClear(0xFF); // White clean flash
        refreshDisplay();
    }

    initGrayMode();
    uploadGray4Frame();
    refreshDisplay();
}

void EpdGray4::extractWindowBW(int16_t x, int16_t y, int16_t w, int16_t h,
                               uint8_t* outBuf) const {
    if (!_canvas.buffer() || !outBuf || w <= 0 || h <= 0) return;

    int16_t x0 = x & ~7;
    if (x0 < 0) x0 = 0;
    int16_t xEndExcl = (x + w + 7) & ~7;
    if (xEndExcl > static_cast<int16_t>(EPD_WIDTH)) xEndExcl = EPD_WIDTH;
    int16_t y0 = (y < 0) ? 0 : y;
    int16_t yEndExcl = y + h;
    if (yEndExcl > static_cast<int16_t>(EPD_HEIGHT)) yEndExcl = EPD_HEIGHT;
    if (xEndExcl <= x0 || yEndExcl <= y0) return;

    const uint16_t cols8 = static_cast<uint16_t>((xEndExcl - x0) / 8);
    uint8_t* dst = outBuf;
    for (int16_t row = y0; row < yEndExcl; ++row) {
        for (uint16_t col8 = 0; col8 < cols8; ++col8) {
            uint8_t out = 0;
            const int16_t baseX = x0 + static_cast<int16_t>(col8 * 8);
            for (uint8_t bit = 0; bit < 8; ++bit) {
                if (_canvas.getPixel(baseX + bit, row) >= G_LIGHT_GRAY) {
                    out |= static_cast<uint8_t>(0x80 >> bit);
                }
            }
            *dst++ = out;
        }
    }
}

void EpdGray4::displayPartialWindow(int16_t x, int16_t y, int16_t w, int16_t h,
                                    const uint8_t* oldWinBW) {
    if (!_canvas.buffer() || !oldWinBW || w <= 0 || h <= 0) return;

    int16_t x0 = x & ~7;
    if (x0 < 0) x0 = 0;
    int16_t xEndExcl = (x + w + 7) & ~7;
    if (xEndExcl > static_cast<int16_t>(EPD_WIDTH)) xEndExcl = EPD_WIDTH;
    int16_t y0 = (y < 0) ? 0 : y;
    int16_t yEndExcl = y + h;
    if (yEndExcl > static_cast<int16_t>(EPD_HEIGHT)) yEndExcl = EPD_HEIGHT;
    if (xEndExcl <= x0 || yEndExcl <= y0) return;

    const uint16_t xEnd = static_cast<uint16_t>(xEndExcl - 1);
    const uint16_t yEnd = static_cast<uint16_t>(yEndExcl - 1);
    const uint16_t cols8 = static_cast<uint16_t>((xEndExcl - x0) / 8);
    const uint16_t rows  = static_cast<uint16_t>(yEndExcl - y0);
    uint8_t rowOut[EPD_WIDTH / 8];

    initPartialMode();

    writeCommand(0x50); // Border floating, 1 = White / 0 = Black
    writeData(0xA9);
    writeData(0x07);

    writeCommand(0x91); // PARTIAL_IN
    writeCommand(0x90); // PARTIAL_WINDOW (inclusive xEnd, yEnd)
    writeData(static_cast<uint8_t>(x0 >> 8));
    writeData(static_cast<uint8_t>(x0 & 0xFF));
    writeData(static_cast<uint8_t>(xEnd >> 8));
    writeData(static_cast<uint8_t>(xEnd & 0xFF));
    writeData(static_cast<uint8_t>(y0 >> 8));
    writeData(static_cast<uint8_t>(y0 & 0xFF));
    writeData(static_cast<uint8_t>(yEnd >> 8));
    writeData(static_cast<uint8_t>(yEnd & 0xFF));
    writeData(0x01);

    // Old 1-bit pixels -> DTM1 (0x10)
    writeCommand(0x10);
    s_hspi.beginTransaction(s_spiSet);
    digitalWrite(PIN_EPD_CS, LOW);
    for (uint16_t r = 0; r < rows; ++r) {
        memcpy(rowOut, oldWinBW + static_cast<size_t>(r) * cols8, cols8);
        s_hspi.transferBytes(rowOut, nullptr, cols8);
        if ((r & 31) == 31) esp_task_wdt_reset();
    }
    digitalWrite(PIN_EPD_CS, HIGH);
    s_hspi.endTransaction();

    // New 1-bit pixels -> DTM2 (0x13)
    writeCommand(0x13);
    s_hspi.beginTransaction(s_spiSet);
    digitalWrite(PIN_EPD_CS, LOW);
    for (uint16_t r = 0; r < rows; ++r) {
        const int16_t py = y0 + static_cast<int16_t>(r);
        for (uint16_t col8 = 0; col8 < cols8; ++col8) {
            uint8_t out = 0;
            const int16_t baseX = x0 + static_cast<int16_t>(col8 * 8);
            for (uint8_t bit = 0; bit < 8; ++bit) {
                if (_canvas.getPixel(baseX + bit, py) >= G_LIGHT_GRAY) {
                    out |= static_cast<uint8_t>(0x80 >> bit);
                }
            }
            rowOut[col8] = out;
        }
        s_hspi.transferBytes(rowOut, nullptr, cols8);
        if ((r & 31) == 31) esp_task_wdt_reset();
    }
    digitalWrite(PIN_EPD_CS, HIGH);
    s_hspi.endTransaction();

    refreshDisplay();
    writeCommand(0x92); // PARTIAL_OUT
}

void EpdGray4::sleep() {
    writeCommand(0x50); // Border floating before power off
    writeData(0xF7);
    writeCommand(0x02); // Power OFF
    checkBusy(5000);
    writeCommand(0x07); // Deep Sleep
    writeData(0xA5);
}

// ============================================================================
// French UTF-8 Typography Helpers
// ============================================================================

namespace {

enum AccentKind : uint8_t {
    ACC_NONE = 0,
    ACC_ACUTE,
    ACC_GRAVE,
    ACC_CIRCUMFLEX,
    ACC_DIAERESIS,
    ACC_CEDILLA,
    ACC_DEGREE,
    ACC_MIDDOT
};

struct DecodedGlyph {
    char       ascii;
    AccentKind accent;
};

DecodedGlyph nextUtf8Glyph(const char*& p) {
    const uint8_t c0 = static_cast<uint8_t>(*p);
    if (c0 == 0) return { '\0', ACC_NONE };

    if (c0 < 0x80) {
        ++p;
        return { static_cast<char>(c0), ACC_NONE };
    }

    // 2-byte UTF-8 sequence (Latin-1 Supplement U+0080..U+00FF)
    if ((c0 & 0xE0) == 0xC0 && p[1] != '\0') {
        const uint8_t  c1 = static_cast<uint8_t>(p[1]);
        const uint16_t cp = ((c0 & 0x1F) << 6) | (c1 & 0x3F);
        p += 2;
        switch (cp) {
            case 0x00A0: return { ' ', ACC_NONE };        // NBSP
            case 0x00B0: return { '\0', ACC_DEGREE };     // °
            case 0x00B7: return { '\0', ACC_MIDDOT };     // ·
            case 0x00C0: return { 'A', ACC_GRAVE };       // À
            case 0x00C2: return { 'A', ACC_CIRCUMFLEX };  // Â
            case 0x00C7: return { 'C', ACC_CEDILLA };     // Ç
            case 0x00C8: return { 'E', ACC_GRAVE };       // È
            case 0x00C9: return { 'E', ACC_ACUTE };       // É
            case 0x00CA: return { 'E', ACC_CIRCUMFLEX };  // Ê
            case 0x00CB: return { 'E', ACC_DIAERESIS };   // Ë
            case 0x00CE: return { 'I', ACC_CIRCUMFLEX };  // Î
            case 0x00CF: return { 'I', ACC_DIAERESIS };   // Ï
            case 0x00D4: return { 'O', ACC_CIRCUMFLEX };  // Ô
            case 0x00D9: return { 'U', ACC_GRAVE };       // Ù
            case 0x00DB: return { 'U', ACC_CIRCUMFLEX };  // Û
            case 0x00E0: return { 'a', ACC_GRAVE };       // à
            case 0x00E2: return { 'a', ACC_CIRCUMFLEX };  // â
            case 0x00E7: return { 'c', ACC_CEDILLA };     // ç
            case 0x00E8: return { 'e', ACC_GRAVE };       // è
            case 0x00E9: return { 'e', ACC_ACUTE };       // é
            case 0x00EA: return { 'e', ACC_CIRCUMFLEX };  // ê
            case 0x00EB: return { 'e', ACC_DIAERESIS };   // ë
            case 0x00EE: return { 'i', ACC_CIRCUMFLEX };  // î
            case 0x00EF: return { 'i', ACC_DIAERESIS };   // ï
            case 0x00F4: return { 'o', ACC_CIRCUMFLEX };  // ô
            case 0x00F9: return { 'u', ACC_GRAVE };       // ù
            case 0x00FB: return { 'u', ACC_CIRCUMFLEX };  // û
            default:     return { ' ', ACC_NONE };
        }
    }

    // 3-byte UTF-8 (e.g. U+2022 bullet, U+2019 apostrophe)
    if ((c0 & 0xF0) == 0xE0 && p[1] != '\0' && p[2] != '\0') {
        const uint16_t cp = ((c0 & 0x0F) << 12) |
                            ((static_cast<uint8_t>(p[1]) & 0x3F) << 6) |
                            (static_cast<uint8_t>(p[2]) & 0x3F);
        p += 3;
        if (cp == 0x2019 || cp == 0x2018) return { '\'', ACC_NONE };
        if (cp == 0x2022) return { '\0', ACC_MIDDOT };
        return { ' ', ACC_NONE };
    }

    ++p;
    return { ' ', ACC_NONE };
}

int16_t glyphAdvance(const GFXfont* font, const DecodedGlyph& g) {
    if (!font) {
        if (g.accent == ACC_DEGREE) return 5;
        if (g.accent == ACC_MIDDOT) return 5;
        return 6;
    }
    if (g.accent == ACC_DEGREE) {
        return (font->yAdvance >= 24) ? 9 : 6;
    }
    if (g.accent == ACC_MIDDOT) {
        return (font->yAdvance >= 24) ? 8 : 6;
    }
    const uint8_t ch = static_cast<uint8_t>(g.ascii);
    if (ch < font->first || ch > font->last) return 6;
    return font->glyph[ch - font->first].xAdvance;
}

void drawAccentMark(Gray4Canvas& canvas, const GFXfont* font,
                    int16_t cursorX, int16_t baselineY,
                    const DecodedGlyph& g, uint8_t color) {
    if (g.accent == ACC_NONE || g.accent == ACC_DEGREE || g.accent == ACC_MIDDOT) {
        return;
    }

    int16_t gx = cursorX;
    int16_t gw = 5;
    int16_t gyTop = baselineY + 2;
    int16_t gyBot = baselineY + 7;

    if (font) {
        const uint8_t ch = static_cast<uint8_t>(g.ascii);
        if (ch >= font->first && ch <= font->last) {
            const GFXglyph& gl = font->glyph[ch - font->first];
            gx    = cursorX + gl.xOffset;
            gw    = gl.width;
            gyTop = baselineY + gl.yOffset;
            gyBot = gyTop + gl.height;
        }
    }

    const int16_t midX = gx + gw / 2;
    const bool large = (font && font->yAdvance >= 28);
    const bool small = (font && font->yAdvance <= 16);
    const int16_t h = large ? 4 : (small ? 2 : 3);
    const int16_t w = large ? 4 : (small ? 2 : 3);
    const int16_t ay = gyTop - (large ? 3 : (small ? 1 : 2));

    switch (g.accent) {
        case ACC_ACUTE:
            canvas.drawLine(midX - 1, ay, midX + w - 1, ay - h, color);
            if (large) canvas.drawLine(midX, ay, midX + w, ay - h, color);
            break;
        case ACC_GRAVE:
            canvas.drawLine(midX + 1, ay, midX - w + 1, ay - h, color);
            if (large) canvas.drawLine(midX, ay, midX - w, ay - h, color);
            break;
        case ACC_CIRCUMFLEX:
            canvas.drawLine(midX - w, ay, midX, ay - h, color);
            canvas.drawLine(midX, ay - h, midX + w, ay, color);
            if (large) {
                canvas.drawLine(midX - w, ay - 1, midX, ay - h - 1, color);
                canvas.drawLine(midX, ay - h - 1, midX + w, ay - 1, color);
            }
            break;
        case ACC_DIAERESIS:
            canvas.fillRect(midX - 3, ay - 2, 2, 2, color);
            canvas.fillRect(midX + 1, ay - 2, 2, 2, color);
            break;
        case ACC_CEDILLA:
            canvas.drawLine(midX, gyBot, midX, gyBot + 2, color);
            canvas.drawLine(midX, gyBot + 2, midX - 2, gyBot + 2, color);
            break;
        default:
            break;
    }
}

} // namespace

int16_t measureTextFR(const GFXfont* font, const char* utf8Text) {
    if (!utf8Text) return 0;
    int16_t width = 0;
    const char* p = utf8Text;
    while (*p) {
        const DecodedGlyph g = nextUtf8Glyph(p);
        width += glyphAdvance(font, g);
    }
    return width;
}

void drawTextFR(Gray4Canvas& canvas, int16_t x, int16_t y,
                const GFXfont* font, uint8_t color, const char* utf8Text) {
    if (!utf8Text) return;
    canvas.setFont(font);
    canvas.setTextColor(color);
    canvas.setTextWrap(false);

    int16_t cx = x;
    const char* p = utf8Text;
    while (*p) {
        const DecodedGlyph g = nextUtf8Glyph(p);
        if (g.accent == ACC_DEGREE) {
            const int16_t capH = font ? static_cast<int16_t>(font->yAdvance * 0.48f) : 5;
            const int16_t r    = (font && font->yAdvance >= 28) ? 3 : 2;
            canvas.drawCircle(cx + r + 1, y - capH, r, color);
            cx += glyphAdvance(font, g);
            continue;
        }
        if (g.accent == ACC_MIDDOT) {
            const int16_t midH = font ? static_cast<int16_t>(font->yAdvance * 0.25f) : 3;
            canvas.fillCircle(cx + 3, y - midH, 1, color);
            cx += glyphAdvance(font, g);
            continue;
        }

        if (g.ascii != '\0') {
            canvas.setCursor(cx, y);
            canvas.write(static_cast<uint8_t>(g.ascii));
            drawAccentMark(canvas, font, cx, y, g, color);
            cx += glyphAdvance(font, g);
        }
    }
}

void drawCenteredTextFR(Gray4Canvas& canvas, int16_t cx, int16_t y,
                        const GFXfont* font, uint8_t color, const char* utf8Text) {
    const int16_t w = measureTextFR(font, utf8Text);
    drawTextFR(canvas, cx - w / 2, y, font, color, utf8Text);
}

void drawRightTextFR(Gray4Canvas& canvas, int16_t rightX, int16_t y,
                     const GFXfont* font, uint8_t color, const char* utf8Text) {
    const int16_t w = measureTextFR(font, utf8Text);
    drawTextFR(canvas, rightX - w, y, font, color, utf8Text);
}

// ============================================================================
// Native 2-Bit (4-Gray) Anti-Aliased Font Renderer
// ============================================================================

namespace {

uint16_t nextUtf8Codepoint(const char*& p) {
    const uint8_t c0 = static_cast<uint8_t>(*p);
    if (c0 == 0) return 0;

    if (c0 < 0x80) {
        ++p;
        return c0;
    }
    if ((c0 & 0xE0) == 0xC0 && p[1] != '\0') {
        const uint16_t cp = static_cast<uint16_t>(((c0 & 0x1F) << 6) |
                                                  (static_cast<uint8_t>(p[1]) & 0x3F));
        p += 2;
        return (cp == 0x00A0) ? ' ' : cp;
    }
    if ((c0 & 0xF0) == 0xE0 && p[1] != '\0' && p[2] != '\0') {
        const uint16_t cp = static_cast<uint16_t>(((c0 & 0x0F) << 12) |
                                                  ((static_cast<uint8_t>(p[1]) & 0x3F) << 6) |
                                                  (static_cast<uint8_t>(p[2]) & 0x3F));
        p += 3;
        if (cp == 0x2018) return 0x2019;
        return cp;
    }
    ++p;
    return ' ';
}

const Gray2Glyph* findGray2Glyph(const Gray2Font* font, uint16_t cp) {
    if (!font || font->glyphCount == 0) return nullptr;
    int32_t lo = 0;
    int32_t hi = static_cast<int32_t>(font->glyphCount) - 1;
    while (lo <= hi) {
        const int32_t mid = (lo + hi) / 2;
        const uint16_t midCp = font->glyphs[mid].codepoint;
        if (midCp == cp) return &font->glyphs[mid];
        if (midCp < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    if (cp == 0x2019) return findGray2Glyph(font, '\'');
    if (cp == 0x2013 || cp == 0x2014) return findGray2Glyph(font, '-');
    if (cp == 0x2022) return findGray2Glyph(font, 0x00B7);
    return &font->glyphs[0]; // Fallback to space (0x0020)
}

} // namespace

int16_t measureTextFR(const Gray2Font* font, const char* utf8Text) {
    if (!font || !utf8Text) return 0;
    int16_t width = 0;
    const char* p = utf8Text;
    while (*p) {
        const uint16_t cp = nextUtf8Codepoint(p);
        if (cp == 0) break;
        const Gray2Glyph* g = findGray2Glyph(font, cp);
        if (g) width += g->xAdvance;
    }
    return width;
}

void drawTextFR(Gray4Canvas& canvas, int16_t x, int16_t y,
                const Gray2Font* font, uint8_t color, const char* utf8Text) {
    if (!font || !utf8Text) return;
    const uint8_t fg = color & 0x03;

    int16_t cx = x;
    const char* p = utf8Text;
    while (*p) {
        const uint16_t cp = nextUtf8Codepoint(p);
        if (cp == 0) break;
        const Gray2Glyph* g = findGray2Glyph(font, cp);
        if (!g) continue;

        const uint8_t gw = g->width;
        const uint8_t gh = g->height;
        if (gw > 0 && gh > 0) {
            const uint8_t* ptr = font->bitmaps + g->offset;
            const int16_t gx0  = cx + g->xOffset;
            const int16_t gy0  = y + g->yOffset;
            uint32_t k = 0;
            for (uint8_t yy = 0; yy < gh; ++yy) {
                const int16_t py = gy0 + yy;
                for (uint8_t xx = 0; xx < gw; ++xx) {
                    const uint8_t byteVal = ptr[k >> 2];
                    const uint8_t shift   = (3 - (k & 3)) * 2;
                    const uint8_t a       = (byteVal >> shift) & 0x03;
                    ++k;
                    if (a == 0) continue;

                    const int16_t px = gx0 + xx;
                    if (a == 3) {
                        canvas.drawPixel(px, py, fg);
                    } else {
                        const uint8_t bg  = canvas.getPixel(px, py);
                        const uint8_t out = static_cast<uint8_t>((bg * (3 - a) + fg * a + 1) / 3);
                        canvas.drawPixel(px, py, out);
                    }
                }
            }
        }
        cx += g->xAdvance;
    }
}

void drawCenteredTextFR(Gray4Canvas& canvas, int16_t cx, int16_t y,
                        const Gray2Font* font, uint8_t color, const char* utf8Text) {
    const int16_t w = measureTextFR(font, utf8Text);
    drawTextFR(canvas, cx - w / 2, y, font, color, utf8Text);
}

void drawRightTextFR(Gray4Canvas& canvas, int16_t rightX, int16_t y,
                     const Gray2Font* font, uint8_t color, const char* utf8Text) {
    const int16_t w = measureTextFR(font, utf8Text);
    drawTextFR(canvas, rightX - w, y, font, color, utf8Text);
}
