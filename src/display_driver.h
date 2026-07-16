#pragma once

#include <stdint.h>

// ── Waveshare ESP32-S3-Touch-LCD-7 pin assignments ───────────────────────────
// Source: Waveshare ESP32-S3-Touch-LCD-7 hardware reference.

// I2C — shared by GT911 touch and CH422G IO expander
#define PIN_I2C_SDA     8
#define PIN_I2C_SCL     9

// CH422G IO expander
#define CH422G_REG_WR_SET   0x24
#define CH422G_REG_WR_OC    0x23
#define CH422G_REG_WR_IO    0x38
#define CH422G_TOUCH_RST    1
#define CH422G_LCD_BL       2
#define CH422G_LCD_RST      3

// GT911 capacitive touch
#define GT911_I2C_ADDR  0x5D
#define PIN_TOUCH_INT   4

// RGB parallel bus (16-bit, RGB565)
// SYNC / clock
#define PIN_LCD_PCLK     7
#define PIN_LCD_VSYNC    3
#define PIN_LCD_HSYNC   46
#define PIN_LCD_DE       5

// Red[4:0] — RGB565 data bits D11..D15, physical R3..R7
#define PIN_LCD_R0   1
#define PIN_LCD_R1   2
#define PIN_LCD_R2  42
#define PIN_LCD_R3  41
#define PIN_LCD_R4  40

// Green[5:0] — RGB565 data bits D5..D10, physical G2..G7
#define PIN_LCD_G0  39
#define PIN_LCD_G1   0
#define PIN_LCD_G2  45
#define PIN_LCD_G3  48
#define PIN_LCD_G4  47
#define PIN_LCD_G5  21

// Blue[4:0] — RGB565 data bits D0..D4, physical B3..B7
#define PIN_LCD_B0  14
#define PIN_LCD_B1  38
#define PIN_LCD_B2  18
#define PIN_LCD_B3  17
#define PIN_LCD_B4  10

// Panel geometry
#define LCD_H_RES   800
#define LCD_V_RES   480

// ── Public API ───────────────────────────────────────────────────────────────
void display_init();    // init backlight, RGB panel, touch, and LVGL drivers
void display_tick();    // call every loop() iteration — drives lv_timer_handler
void display_set_sleep_timeout(uint32_t timeout_ms);
void display_sleep();
void display_wake();
bool display_is_awake();
void display_set_zone_active(bool active);  // suppress backlight timeout + wake while a zone (incl. manual) runs
