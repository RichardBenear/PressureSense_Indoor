#include "display_driver.h"
#include <Arduino.h>
#include <Wire.h>
#include <esp_log.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <lvgl.h>

static const char* TAG_DISPLAY = "DISPLAY";
static const char* TAG_TOUCH = "TOUCH";
static const char* TAG_I2C = "I2C";

static esp_lcd_panel_handle_t lcd_panel = nullptr;
static uint8_t gt911_addr = GT911_I2C_ADDR;
static lv_point_t last_touch_point = {0, 0};
static bool last_touch_pressed = false;
static bool gt911_available = false;
static uint8_t ch422g_io_state = 0;
static bool ch422g_io_state_valid = false;
static bool backlight_on = true;
static bool suppress_wake_touch = false;
static uint32_t last_activity_ms = 0;
static uint32_t backlight_timeout_ms = 10UL * 60UL * 1000UL;
static bool zone_active = false;

// ── CH422G display power/reset ───────────────────────────────────────────────
static bool ch422g_write(uint8_t addr, uint8_t value) {
    Wire.beginTransmission(addr);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

static bool ch422g_write_io_state() {
    if (!ch422g_write(CH422G_REG_WR_IO, ch422g_io_state)) {
        ESP_LOGE(TAG_DISPLAY, "CH422G IO write failed");
        return false;
    }
    ch422g_io_state_valid = true;
    return true;
}

static bool ch422g_set_output(uint8_t bit, bool enabled) {
    if (enabled) {
        ch422g_io_state |= (1 << bit);
    } else {
        ch422g_io_state &= ~(1 << bit);
    }
    return ch422g_write_io_state();
}

static void ch422g_display_on() {
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
    Wire.setClock(400000);

    ch422g_io_state =
        (1 << CH422G_TOUCH_RST) |
        (1 << CH422G_LCD_BL) |
        (1 << CH422G_LCD_RST);

    if (!ch422g_write(CH422G_REG_WR_SET, 0x01) ||
        !ch422g_write(CH422G_REG_WR_OC, 0x0F) ||
        !ch422g_write_io_state()) {
        ESP_LOGE(TAG_DISPLAY, "CH422G write failed");
    }
    backlight_on = true;
    suppress_wake_touch = false;

    delay(50);
}

// ── GT911 touch controller ──────────────────────────────────────────────────
static bool gt911_write_reg(uint16_t reg, const uint8_t* data, size_t len) {
    Wire.beginTransmission(gt911_addr);
    Wire.write(reg >> 8);
    Wire.write(reg & 0xFF);
    for (size_t i = 0; i < len; ++i) {
        Wire.write(data[i]);
    }
    return Wire.endTransmission() == 0;
}

static bool gt911_read_reg(uint8_t addr, uint16_t reg, uint8_t* data, size_t len) {
    Wire.beginTransmission(addr);
    Wire.write(reg >> 8);
    Wire.write(reg & 0xFF);
    if (Wire.endTransmission(true) != 0) {
        return false;
    }

    size_t received = Wire.requestFrom((int)addr, (int)len);
    if (received != len) {
        return false;
    }

    for (size_t i = 0; i < len; ++i) {
        data[i] = Wire.read();
    }
    return true;
}

static bool gt911_probe(uint8_t addr) {
    uint8_t product_id[4] = {};
    if (!gt911_read_reg(addr, 0x8140, product_id, sizeof(product_id))) {
        return false;
    }

    gt911_addr = addr;
    ESP_LOGI(TAG_TOUCH, "GT911 detected at 0x%02X, product %.4s", addr, product_id);
    return true;
}

static void ch422g_touch_reset(bool int_high) {
    pinMode(PIN_TOUCH_INT, OUTPUT);
    digitalWrite(PIN_TOUCH_INT, int_high ? HIGH : LOW);

    ch422g_set_output(CH422G_TOUCH_RST, false);
    delay(20);
    ch422g_set_output(CH422G_TOUCH_RST, true);
    delay(100);

    pinMode(PIN_TOUCH_INT, INPUT_PULLUP);
    delay(50);
}

static void i2c_scan_for_log() {
    char found[192] = {};
    size_t used = 0;
    bool any = false;
    for (uint8_t addr = 1; addr < 0x7F; ++addr) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) {
            if (used < sizeof(found)) {
                int written = snprintf(found + used, sizeof(found) - used, " 0x%02X", addr);
                if (written > 0) {
                    used += written;
                }
            }
            any = true;
        }
    }
    ESP_LOGI(TAG_I2C, "found:%s", any ? found : " none");
}

static void gt911_init() {
    Wire.setTimeOut(100);
    Wire.setClock(400000);

    ESP_LOGI(TAG_TOUCH, "Initializing GT911");

    // GT911 samples INT while reset is released:
    // INT low selects 0x5D, INT high selects 0x14.
    ESP_LOGI(TAG_TOUCH, "Reset strap INT low, probing 0x%02X", GT911_I2C_ADDR);
    ch422g_touch_reset(false);
    bool detected = gt911_probe(GT911_I2C_ADDR);

    if (!detected) {
        ESP_LOGI(TAG_TOUCH, "Reset strap INT high, probing 0x14");
        ch422g_touch_reset(true);
        detected = gt911_probe(0x14);
    }

    if (!detected) {
        i2c_scan_for_log();
        ESP_LOGE(TAG_TOUCH, "GT911 not detected");
        gt911_available = false;
        return;
    }

    uint8_t clear_status = 0;
    gt911_write_reg(0x814E, &clear_status, 1);
    gt911_available = true;
    ESP_LOGI(TAG_TOUCH, "GT911 LVGL input enabled");
}

static bool gt911_read_touch(uint16_t& x, uint16_t& y) {
    if (!gt911_available) {
        return false;
    }

    uint8_t status = 0;
    if (!gt911_read_reg(gt911_addr, 0x814E, &status, 1)) {
        static uint32_t last_error_log = 0;
        if (millis() - last_error_log > 2000) {
            ESP_LOGE(TAG_TOUCH, "Read status failed at 0x%02X", gt911_addr);
            last_error_log = millis();
        }
        return false;
    }

    const uint8_t point_count = status & 0x0F;
    if ((status & 0x80) == 0 || point_count == 0) {
        if (status & 0x80) {
            uint8_t clear_status = 0;
            gt911_write_reg(0x814E, &clear_status, 1);
        }
        return false;
    }

    uint8_t point[8] = {};
    if (!gt911_read_reg(gt911_addr, 0x814F, point, sizeof(point))) {
        return false;
    }

    uint8_t clear_status = 0;
    gt911_write_reg(0x814E, &clear_status, 1);

    x = point[1] | (point[2] << 8);
    y = point[3] | (point[4] << 8);

    if (x >= LCD_H_RES) {
        x = LCD_H_RES - 1;
    }
    if (y >= LCD_V_RES) {
        y = LCD_V_RES - 1;
    }

    return true;
}

// ── LVGL display flush callback ───────────────────────────────────────────────
static void lvgl_flush_cb(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* color_p) {
    // In direct_mode, a single refresh pass can flush several separate
    // invalidated rectangles before it's done. esp_lcd_panel_draw_bitmap()
    // is what actually flips which physical buffer gets scanned out, so it
    // must only run on the last flush of the pass — otherwise an early,
    // small flush (e.g. a label) would flip the display to a buffer whose
    // other regions (e.g. a still-in-progress chart redraw) aren't done yet.
    if (lv_disp_flush_is_last(drv)) {
        esp_lcd_panel_draw_bitmap(
            lcd_panel,
            area->x1,
            area->y1,
            area->x2 + 1,
            area->y2 + 1,
            color_p);
    }
    lv_disp_flush_ready(drv);
}

static void lvgl_touch_read_cb(lv_indev_drv_t* drv, lv_indev_data_t* data) {
    (void)drv;

    uint16_t x = 0;
    uint16_t y = 0;
    if (gt911_read_touch(x, y)) {
        last_activity_ms = millis();
        last_touch_point.x = x;
        last_touch_point.y = y;

        if (!backlight_on) {
            display_wake();
            suppress_wake_touch = true;
            last_touch_pressed = false;
            data->point = last_touch_point;
            data->state = LV_INDEV_STATE_REL;
            ESP_LOGI(TAG_TOUCH, "wake %u,%u", x, y);
            return;
        }

        if (suppress_wake_touch) {
            last_touch_pressed = false;
            data->point = last_touch_point;
            data->state = LV_INDEV_STATE_REL;
            return;
        }

        if (!last_touch_pressed) {
            ESP_LOGI(TAG_TOUCH, "press %u,%u", x, y);
        }
        last_touch_pressed = true;
    } else {
        suppress_wake_touch = false;
        if (last_touch_pressed) {
            ESP_LOGI(TAG_TOUCH, "release %d,%d", last_touch_point.x, last_touch_point.y);
        }
        last_touch_pressed = false;
    }

    data->point = last_touch_point;
    data->state = last_touch_pressed ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
}

static bool lcd_panel_init() {
    esp_lcd_rgb_panel_config_t panel_config = {};
    panel_config.clk_src = LCD_CLK_SRC_PLL160M;
    // Confirmed by A/B testing on hardware: 16MHz reliably reproduces a
    // ~16-20px vertical shift (PSRAM-bandwidth starvation outrunning the
    // bounce-buffer refill — see bb_size comment below), 12MHz has run
    // shift-free for 1hr+. Raise only if retested carefully.
    panel_config.timings.pclk_hz = 12 * 1000 * 1000;
    panel_config.timings.h_res = LCD_H_RES;
    panel_config.timings.v_res = LCD_V_RES;
    panel_config.timings.hsync_pulse_width = 4;
    panel_config.timings.hsync_back_porch = 8;
    panel_config.timings.hsync_front_porch = 8;
    panel_config.timings.vsync_pulse_width = 4;
    panel_config.timings.vsync_back_porch = 8;
    panel_config.timings.vsync_front_porch = 8;
    panel_config.timings.flags.hsync_idle_low = 0;
    panel_config.timings.flags.vsync_idle_low = 0;
    panel_config.timings.flags.de_idle_high = 0;
    panel_config.timings.flags.pclk_active_neg = 1;
    panel_config.timings.flags.pclk_idle_high = 0;
    panel_config.data_width = 16;
    panel_config.sram_trans_align = 8;
    panel_config.psram_trans_align = 64;
    panel_config.hsync_gpio_num = PIN_LCD_HSYNC;
    panel_config.vsync_gpio_num = PIN_LCD_VSYNC;
    panel_config.de_gpio_num = PIN_LCD_DE;
    panel_config.pclk_gpio_num = PIN_LCD_PCLK;
    panel_config.disp_gpio_num = -1;
    panel_config.data_gpio_nums[0] = PIN_LCD_B0;
    panel_config.data_gpio_nums[1] = PIN_LCD_B1;
    panel_config.data_gpio_nums[2] = PIN_LCD_B2;
    panel_config.data_gpio_nums[3] = PIN_LCD_B3;
    panel_config.data_gpio_nums[4] = PIN_LCD_B4;
    panel_config.data_gpio_nums[5] = PIN_LCD_G0;
    panel_config.data_gpio_nums[6] = PIN_LCD_G1;
    panel_config.data_gpio_nums[7] = PIN_LCD_G2;
    panel_config.data_gpio_nums[8] = PIN_LCD_G3;
    panel_config.data_gpio_nums[9] = PIN_LCD_G4;
    panel_config.data_gpio_nums[10] = PIN_LCD_G5;
    panel_config.data_gpio_nums[11] = PIN_LCD_R0;
    panel_config.data_gpio_nums[12] = PIN_LCD_R1;
    panel_config.data_gpio_nums[13] = PIN_LCD_R2;
    panel_config.data_gpio_nums[14] = PIN_LCD_R3;
    panel_config.data_gpio_nums[15] = PIN_LCD_R4;
    panel_config.flags.fb_in_psram = 1;
    panel_config.flags.double_fb   = 1;
    // Bounce buffer: real-time DMA reads from these small internal-SRAM
    // buffers instead of PSRAM directly, so WiFi/TCP activity contending for
    // the PSRAM bus can no longer stall the panel's pixel clock. Must divide
    // LCD_V_RES (480) evenly — driver requires fb_size % bb_size == 0.
    // This value alone didn't reliably prevent the vertical-shift bug (see
    // pclk_hz above, which did); 16 lines is what was in place when pclk_hz
    // was identified as the real lever and hasn't been retested since.
    panel_config.bounce_buffer_size_px = LCD_H_RES * 16;

    esp_err_t err = esp_lcd_new_rgb_panel(&panel_config, &lcd_panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG_DISPLAY, "esp_lcd_new_rgb_panel failed: 0x%x", err);
        return false;
    }

    err = esp_lcd_panel_reset(lcd_panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG_DISPLAY, "esp_lcd_panel_reset failed: 0x%x", err);
        return false;
    }

    err = esp_lcd_panel_init(lcd_panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG_DISPLAY, "esp_lcd_panel_init failed: 0x%x", err);
        return false;
    }

    err = esp_lcd_panel_disp_on_off(lcd_panel, true);
    if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGE(TAG_DISPLAY, "esp_lcd_panel_disp_on_off failed: 0x%x", err);
        return false;
    }
    if (err == ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGI(TAG_DISPLAY, "esp_lcd_panel_disp_on_off not supported by RGB panel");
    }

    return true;
}

// ── Public: init ─────────────────────────────────────────────────────────────
void display_init() {
    ESP_LOGI(TAG_DISPLAY, "Display init begin");

    // 1. Power on backlight/reset lines via IO expander before LCD init
    ch422g_display_on();
    ESP_LOGI(TAG_DISPLAY, "CH422G configured");

    // 2. Init ESP-IDF RGB LCD peripheral
    if (!lcd_panel_init()) {
        ESP_LOGE(TAG_DISPLAY, "LCD panel init failed");
    }
    ESP_LOGI(TAG_DISPLAY, "RGB panel configured");

    // 3. Fetch the panel's own two frame buffers so LVGL can draw directly
    // into them (true page-flip double buffering) instead of a separate
    // scratch buffer.
    void* fb0 = nullptr;
    void* fb1 = nullptr;
    esp_lcd_rgb_panel_get_frame_buffer(lcd_panel, 2, &fb0, &fb1);
    assert(fb0 && fb1 && "Failed to get RGB panel frame buffers");

    // 4. Init LVGL
    lv_init();

    // 5. Register display driver
    static lv_disp_draw_buf_t disp_draw_buf;
    lv_disp_draw_buf_init(&disp_draw_buf, fb0, fb1, LCD_H_RES * LCD_V_RES);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res   = LCD_H_RES;
    disp_drv.ver_res   = LCD_V_RES;
    disp_drv.flush_cb  = lvgl_flush_cb;
    disp_drv.draw_buf  = &disp_draw_buf;
    // direct_mode: LVGL draws straight into whichever of the panel's own two
    // frame buffers (fb0/fb1) isn't currently being scanned out, and
    // forward-copies regions that changed while a buffer wasn't the draw
    // target so both buffers stay fully valid. esp_lcd_panel_draw_bitmap()
    // detects the buffer address belongs to the panel and defers the actual
    // swap to the next VSYNC — true tear-free page-flipping.
    disp_drv.direct_mode = 1;
    lv_disp_drv_register(&disp_drv);

    // 6. Register GT911 touch using Arduino Wire to avoid old/new I2C conflicts
    gt911_init();

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = lvgl_touch_read_cb;
    lv_indev_drv_register(&indev_drv);
    last_activity_ms = millis();
    ESP_LOGI(TAG_DISPLAY, "Display init complete");
}

void display_set_sleep_timeout(uint32_t timeout_ms) {
    backlight_timeout_ms = timeout_ms;
    last_activity_ms = millis();
}

void display_sleep() {
    if (!backlight_on || !ch422g_io_state_valid) {
        return;
    }

    if (ch422g_set_output(CH422G_LCD_BL, false)) {
        backlight_on = false;
        suppress_wake_touch = false;
        last_touch_pressed = false;
        ESP_LOGI(TAG_DISPLAY, "Backlight off");
    }
}

void display_wake() {
    if (!ch422g_io_state_valid) {
        return;
    }

    if (!backlight_on && ch422g_set_output(CH422G_LCD_BL, true)) {
        ESP_LOGI(TAG_DISPLAY, "Backlight on");
    }
    backlight_on = true;
    last_activity_ms = millis();
}

bool display_is_awake() {
    return backlight_on;
}

// Called whenever the set of active zones (scheduled or manual) changes.
// While any zone is running, the backlight timeout is suppressed; if the
// backlight is already off when a zone starts, it's woken immediately.
void display_set_zone_active(bool active) {
    zone_active = active;
    if (zone_active) {
        display_wake();
    }
}

// ── Public: tick — call every loop() ─────────────────────────────────────────
void display_tick() {
    lv_timer_handler();

    if (backlight_timeout_ms > 0 &&
        backlight_on &&
        !zone_active &&
        last_activity_ms > 0 &&
        millis() - last_activity_ms >= backlight_timeout_ms) {
        display_sleep();
    }
}
