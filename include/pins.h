#pragma once

// ============================================================================
// Seeed Studio reTerminal E1001 (SKU 100073581) - Verified ESP32-S3 Pinout
// Source: Seeed-Projects/OSHW-reTerminal-Series-E-D
// ============================================================================

// 7.5" Monochrome / 4-Level Grayscale ePaper (GDEY075T7, UC8179, HSPI)
#define PIN_EPD_SCK     7
#define PIN_EPD_MOSI    9
#define PIN_EPD_CS      10
#define PIN_EPD_DC      11
#define PIN_EPD_RST     12
#define PIN_EPD_BUSY    13   // Active-LOW while controller is busy

// Internal I2C Bus (PCF8563 RTC + SHT40 Temp/Humidity)
#define PIN_I2C_SDA     19
#define PIN_I2C_SCL     20
#define I2C_FREQ_HZ     400000UL

#define I2C_ADDR_SHT40    0x44
#define I2C_ADDR_PCF8563  0x51

// Battery Voltage Monitoring (P-MOSFET gated 1:2 resistor divider)
#define PIN_BAT_ADC     1    // GPIO1 (ADC1_CH0)
#define PIN_BAT_EN      21   // GPIO21: drive HIGH to sample, LOW before sleep

// Physical User Buttons (Active-LOW with external pull-ups, RTC GPIOs 0..21)
#define PIN_BTN_KEY0    3    // Green button         -> Active ONLY on Réglages (enter/validate)
#define PIN_BTN_KEY1    4    // White button (next)  -> Next card / move down
#define PIN_BTN_KEY2    5    // White button (prev)  -> Previous card / move up

// Status LED, Buzzer, Serial Bridge & MicroSD
#define PIN_LED         6    // Active-LOW onboard LED (keep HIGH when sleeping)
#define PIN_BUZZER      45   // Piezo buzzer
#define PIN_SERIAL_TX   43   // CH340 USB-UART bridge TX
#define PIN_SERIAL_RX   44   // CH340 USB-UART bridge RX
#define PIN_SD_EN       16   // MicroSD power enable (kept untouched / off)
