#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#include "network_provisioning/manager.h"
#include "esp_rmaker_common_events.h"
#include "esp_rmaker_ota.h"
#include "esp_rmaker_time_sync.h"
#include "qrcode.h"

#include "app_display.h"
#include "app_priv.h"
#include "app_state.h"

static const char *TAG = "app_display";

/* Single small DMA strip buffer (240 x 16 px = 7,680 bytes) to conserve heap for Wi-Fi/TLS/RainMaker */
#define DISP_DMA_BUF_PIXELS     (DISP_LCD_H_RES * 16)
#define DISP_TASK_STACK_SIZE    4096
#define DISP_TASK_PRIORITY      4

/* RGB565 big-endian helper (byte-swapped for SPI 8-bit/16-bit ST7789 RAMWR) */
#define RGB565_BE(r, g, b) ((uint16_t)( \
    ((((uint16_t)(r) & 0xF8U) << 8) | (((uint16_t)(g) & 0xFCU) << 3) | ((uint16_t)(b) >> 3)) >> 8 | \
    (((((uint16_t)(r) & 0xF8U) << 8) | (((uint16_t)(g) & 0xFCU) << 3) | ((uint16_t)(b) >> 3)) << 8)))

/* Theme Colors (RGB565 BE) */
#define COL_BLACK       RGB565_BE(0, 0, 0)
#define COL_WHITE       RGB565_BE(255, 255, 255)
#define COL_BG_DARK     RGB565_BE(11, 16, 32)
#define COL_CARD_BG     RGB565_BE(20, 28, 47)
#define COL_CARD_BORDER RGB565_BE(42, 57, 88)
#define COL_HEADER_BG   RGB565_BE(16, 24, 44)
#define COL_CYAN        RGB565_BE(56, 189, 248)
#define COL_BLUE        RGB565_BE(59, 130, 246)
#define COL_GREEN       RGB565_BE(34, 197, 94)
#define COL_GREEN_DARK  RGB565_BE(22, 163, 74)
#define COL_AMBER       RGB565_BE(245, 158, 11)
#define COL_RED         RGB565_BE(239, 68, 68)
#define COL_GRAY        RGB565_BE(148, 163, 184)
#define COL_DARK_GRAY   RGB565_BE(51, 65, 85)
#define COL_INDIGO      RGB565_BE(129, 140, 248)

/* ============================================================================
 * Compact 5x7 ASCII Bitmap Font (ASCII 32..126, 475 bytes in flash)
 * Each character has 5 columns; bit 0 is top pixel, bit 6 is bottom pixel.
 * ============================================================================ */
static const uint8_t s_font5x7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x00, 0x00, 0x5F, 0x00, 0x00}, /* '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* '"' */
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, /* '#' */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, /* '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* ''' */
    {0x00, 0x1C, 0x22, 0x41, 0x00}, /* '(' */
    {0x00, 0x41, 0x22, 0x1C, 0x00}, /* ')' */
    {0x14, 0x08, 0x3E, 0x08, 0x14}, /* '*' */
    {0x08, 0x08, 0x3E, 0x08, 0x08}, /* '+' */
    {0x00, 0x50, 0x30, 0x00, 0x00}, /* ',' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* '-' */
    {0x00, 0x60, 0x60, 0x00, 0x00}, /* '.' */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* '/' */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, /* '0' */
    {0x00, 0x42, 0x7F, 0x40, 0x00}, /* '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* '2' */
    {0x21, 0x41, 0x45, 0x4B, 0x31}, /* '3' */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, /* '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* '5' */
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, /* '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1E}, /* '9' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* ':' */
    {0x00, 0x56, 0x36, 0x00, 0x00}, /* ';' */
    {0x08, 0x14, 0x22, 0x41, 0x00}, /* '<' */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* '=' */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* '>' */
    {0x02, 0x01, 0x51, 0x09, 0x06}, /* '?' */
    {0x32, 0x49, 0x79, 0x41, 0x3E}, /* '@' */
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, /* 'A' */
    {0x7F, 0x49, 0x49, 0x49, 0x36}, /* 'B' */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, /* 'C' */
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, /* 'D' */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, /* 'E' */
    {0x7F, 0x09, 0x09, 0x09, 0x01}, /* 'F' */
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, /* 'G' */
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* 'H' */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, /* 'I' */
    {0x20, 0x40, 0x41, 0x3F, 0x01}, /* 'J' */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, /* 'K' */
    {0x7F, 0x40, 0x40, 0x40, 0x40}, /* 'L' */
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, /* 'M' */
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* 'N' */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, /* 'O' */
    {0x7F, 0x09, 0x09, 0x09, 0x06}, /* 'P' */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, /* 'Q' */
    {0x7F, 0x09, 0x19, 0x29, 0x46}, /* 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 'S' */
    {0x01, 0x01, 0x7F, 0x01, 0x01}, /* 'T' */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, /* 'U' */
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* 'V' */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, /* 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 'Z' */
    {0x00, 0x7F, 0x41, 0x41, 0x00}, /* '[' */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* '\' */
    {0x00, 0x41, 0x41, 0x7F, 0x00}, /* ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* '_' */
    {0x00, 0x01, 0x02, 0x04, 0x00}, /* '`' */
    {0x20, 0x54, 0x54, 0x54, 0x78}, /* 'a' */
    {0x7F, 0x48, 0x44, 0x44, 0x38}, /* 'b' */
    {0x38, 0x44, 0x44, 0x44, 0x20}, /* 'c' */
    {0x38, 0x44, 0x44, 0x48, 0x7F}, /* 'd' */
    {0x38, 0x54, 0x54, 0x54, 0x18}, /* 'e' */
    {0x08, 0x7E, 0x09, 0x01, 0x02}, /* 'f' */
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, /* 'g' */
    {0x7F, 0x08, 0x04, 0x04, 0x78}, /* 'h' */
    {0x00, 0x44, 0x7D, 0x40, 0x00}, /* 'i' */
    {0x20, 0x40, 0x44, 0x3D, 0x00}, /* 'j' */
    {0x7F, 0x10, 0x28, 0x44, 0x00}, /* 'k' */
    {0x00, 0x41, 0x7F, 0x40, 0x00}, /* 'l' */
    {0x7C, 0x04, 0x18, 0x04, 0x78}, /* 'm' */
    {0x7C, 0x08, 0x04, 0x04, 0x78}, /* 'n' */
    {0x38, 0x44, 0x44, 0x44, 0x38}, /* 'o' */
    {0x7C, 0x14, 0x14, 0x14, 0x08}, /* 'p' */
    {0x08, 0x14, 0x14, 0x18, 0x7C}, /* 'q' */
    {0x7C, 0x08, 0x04, 0x04, 0x08}, /* 'r' */
    {0x48, 0x54, 0x54, 0x54, 0x20}, /* 's' */
    {0x04, 0x3F, 0x44, 0x40, 0x20}, /* 't' */
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, /* 'u' */
    {0x1C, 0x20, 0x40, 0x20, 0x1C}, /* 'v' */
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, /* 'w' */
    {0x44, 0x28, 0x10, 0x28, 0x44}, /* 'x' */
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, /* 'y' */
    {0x44, 0x64, 0x54, 0x4C, 0x44}, /* 'z' */
    {0x00, 0x08, 0x36, 0x41, 0x00}, /* '{' */
    {0x00, 0x00, 0x7F, 0x00, 0x00}, /* '|' */
    {0x00, 0x41, 0x36, 0x08, 0x00}, /* '}' */
    {0x10, 0x08, 0x08, 0x10, 0x08}, /* '~' */
};
_Static_assert(sizeof(s_font5x7) / sizeof(s_font5x7[0]) == 95, "font5x7 must cover ASCII 0x20..0x7E");

typedef enum {
    OTA_UI_NONE = 0,
    OTA_UI_STARTING,
    OTA_UI_IN_PROGRESS,
    OTA_UI_SUCCESSFUL,
    OTA_UI_FAILED,
    OTA_UI_REJECTED,
    OTA_UI_DELAYED,
    OTA_UI_REBOOT,
} ota_ui_stage_t;

typedef struct {
    display_state_t state;
    bool state_dirty;

    /* Provisioning QR info */
    char qr_payload[160];
    char prov_name[24];
    bool has_qr_payload;
    bool prov_active;

    /* Wi-Fi / Connecting info */
    char wifi_ssid[33];
    char connect_msg[48];
    bool wifi_connected;
    bool rmaker_connected;
    bool prov_auth_failed;
    uint8_t anim_step;

    /* OTA status */
    ota_ui_stage_t ota_stage;
    char ota_detail[96];
    int ota_progress;
    int64_t ota_end_us;
    bool ota_dirty;

    /* Power / Wake boost */
    int64_t wake_until_us;
    uint8_t current_backlight;
} disp_ctx_t;

/* Clock partial-redraw cache (only used by display_task) */
typedef struct {
    int hour;
    int min;
    int sec;
    int day;
    int mon;
    int year;
    bool colon_on;
    bool show_seconds;
    bool time_synced;
    bool wifi_connected;
    bool rmaker_connected;
    bool time_wifi_connected;
    bool time_rmaker_connected;
    bool night_mode;
    bool light_on;
    uint8_t brightness;
    uint8_t r;
    uint8_t g;
    uint8_t b;
    char scene_name[24];
    uint32_t sleep_timer_rem_sec;
} clock_cache_t;

static esp_lcd_panel_io_handle_t s_io_handle = NULL;
static esp_lcd_panel_handle_t s_panel_handle = NULL;
static uint16_t *s_dma_buf = NULL;
static SemaphoreHandle_t s_mutex = NULL;
static SemaphoreHandle_t s_trans_done_sem = NULL;
static TaskHandle_t s_disp_task = NULL;

static disp_ctx_t s_disp = {
    .state = DISP_STATE_CONNECTING,
    .state_dirty = true,
    .connect_msg = "Connecting Wi-Fi...",
    .ota_progress = -1,
    .current_backlight = 255,
};

static clock_cache_t s_clock_cache = {0};

/* ============================================================================
 * Backlight LEDC PWM Driver
 * ============================================================================ */
static esp_err_t disp_backlight_init(void)
{
    if (DISP_PIN_BLK < 0) {
        return ESP_OK;
    }

    ledc_timer_config_t timer_cfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = DISP_BL_LEDC_RES,
        .timer_num = DISP_BL_LEDC_TIMER,
        .freq_hz = DISP_BL_LEDC_FREQ_HZ,
        .clk_cfg = LEDC_USE_RC_FAST_CLK,
    };
    esp_err_t err = ledc_timer_config(&timer_cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "RC_FAST_CLK LEDC timer failed (%s), falling back to LEDC_AUTO_CLK", esp_err_to_name(err));
        timer_cfg.clk_cfg = LEDC_AUTO_CLK;
        ESP_RETURN_ON_ERROR(ledc_timer_config(&timer_cfg), TAG, "LEDC timer config failed");
    }

    ledc_channel_config_t ch_cfg = {
        .gpio_num = DISP_PIN_BLK,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = DISP_BL_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = DISP_BL_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
        .sleep_mode = LEDC_SLEEP_MODE_KEEP_ALIVE,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ch_cfg), TAG, "LEDC channel config failed");
    return ESP_OK;
}

void app_display_set_backlight(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    if (DISP_PIN_BLK < 0) {
        return;
    }

    uint32_t max_duty = (1U << DISP_BL_LEDC_RES);
    uint32_t duty = (percent == 100) ? max_duty : ((uint32_t)percent * (max_duty - 1U)) / 100U;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, DISP_BL_LEDC_CHANNEL, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, DISP_BL_LEDC_CHANNEL);
}

static void disp_apply_backlight_cached(uint8_t percent)
{
    if (s_disp.current_backlight != percent) {
        s_disp.current_backlight = percent;
        app_display_set_backlight(percent);
    }
}

/* ============================================================================
 * Lightweight Primitive Drawing Engine (uses single s_dma_buf)
 * ============================================================================ */
static bool IRAM_ATTR disp_on_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
                                               esp_lcd_panel_io_event_data_t *edata,
                                               void *user_ctx)
{
    (void)panel_io;
    (void)edata;
    (void)user_ctx;
    BaseType_t high_task_wakeup = pdFALSE;
    if (s_trans_done_sem) {
        xSemaphoreGiveFromISR(s_trans_done_sem, &high_task_wakeup);
    }
    return (high_task_wakeup == pdTRUE);
}

static void disp_flush_bitmap(int x_start, int y_start, int x_end, int y_end, const void *data)
{
    if (!s_panel_handle || !data) {
        return;
    }
    if (s_trans_done_sem) {
        xSemaphoreTake(s_trans_done_sem, 0);
    }
    esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel_handle, x_start, y_start, x_end, y_end, data);
    if (err == ESP_OK && s_trans_done_sem) {
        xSemaphoreTake(s_trans_done_sem, portMAX_DELAY);
    }
}

static void disp_fill_rect(int x, int y, int w, int h, uint16_t color_be)
{
    if (!s_panel_handle || !s_dma_buf || w <= 0 || h <= 0) {
        return;
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > DISP_LCD_H_RES) {
        w = DISP_LCD_H_RES - x;
    }
    if (y + h > DISP_LCD_V_RES) {
        h = DISP_LCD_V_RES - y;
    }
    if (w <= 0 || h <= 0) {
        return;
    }

    int max_rows = DISP_DMA_BUF_PIXELS / w;
    if (max_rows < 1) {
        max_rows = 1;
    }
    int prefill_rows = (h < max_rows) ? h : max_rows;
    int prefill_px = w * prefill_rows;
    for (int i = 0; i < prefill_px; i++) {
        s_dma_buf[i] = color_be;
    }

    int cur_y = y;
    int rem_h = h;
    while (rem_h > 0) {
        int rows = (rem_h < max_rows) ? rem_h : max_rows;
        disp_flush_bitmap(x, cur_y, x + w, cur_y + rows, s_dma_buf);
        cur_y += rows;
        rem_h -= rows;
    }
}

static void disp_draw_rect_border(int x, int y, int w, int h, int t, uint16_t color_be)
{
    if (w <= 0 || h <= 0 || t <= 0) {
        return;
    }
    disp_fill_rect(x, y, w, t, color_be);
    disp_fill_rect(x, y + h - t, w, t, color_be);
    disp_fill_rect(x, y + t, t, h - 2 * t, color_be);
    disp_fill_rect(x + w - t, y + t, t, h - 2 * t, color_be);
}

static void disp_draw_char(int x, int y, char ch, uint16_t fg_be, uint16_t bg_be, int scale)
{
    if (!s_panel_handle || !s_dma_buf || scale < 1) {
        return;
    }
    unsigned char uc = (unsigned char)ch;
    if (uc < 0x20U || uc > 0x7EU) {
        uc = (unsigned char)'?';
    }

    int ch_px = 7 * scale;
    int adv_w = 6 * scale; /* include 1-col spacing for clean background wipe */
    if (x < 0 || y < 0 || x + adv_w > DISP_LCD_H_RES || y + ch_px > DISP_LCD_V_RES) {
        return;
    }
    if (adv_w * ch_px > DISP_DMA_BUF_PIXELS) {
        return;
    }

    const uint8_t *glyph = s_font5x7[uc - 0x20U];
    for (int row = 0; row < 7; row++) {
        uint8_t mask = (uint8_t)(1U << row);
        for (int sy = 0; sy < scale; sy++) {
            uint16_t *dst = &s_dma_buf[(row * scale + sy) * adv_w];
            for (int col = 0; col < 5; col++) {
                uint16_t px = (glyph[col] & mask) ? fg_be : bg_be;
                for (int sx = 0; sx < scale; sx++) {
                    *dst++ = px;
                }
            }
            for (int sx = 0; sx < scale; sx++) {
                *dst++ = bg_be;
            }
        }
    }
    disp_flush_bitmap(x, y, x + adv_w, y + ch_px, s_dma_buf);
}

static void disp_draw_text(int x, int y, const char *str, uint16_t fg_be, uint16_t bg_be, int scale)
{
    if (!str || !s_panel_handle || !s_dma_buf || scale < 1 || x < 0 || y < 0) {
        return;
    }

    int step = 6 * scale;
    int ch_px = 7 * scale;
    if (y + ch_px > DISP_LCD_V_RES) {
        return;
    }

    int max_chars = (DISP_LCD_H_RES - x) / step;
    int len = 0;
    while (str[len] != '\0' && len < max_chars) {
        len++;
    }
    if (len <= 0) {
        return;
    }

    int total_w = len * step;
    if (total_w * ch_px <= DISP_DMA_BUF_PIXELS) {
        for (int row = 0; row < 7; row++) {
            uint8_t mask = (uint8_t)(1U << row);
            for (int sy = 0; sy < scale; sy++) {
                uint16_t *dst = &s_dma_buf[(row * scale + sy) * total_w];
                for (int i = 0; i < len; i++) {
                    unsigned char uc = (unsigned char)str[i];
                    if (uc < 0x20U || uc > 0x7EU) {
                        uc = (unsigned char)'?';
                    }
                    const uint8_t *glyph = s_font5x7[uc - 0x20U];
                    for (int col = 0; col < 5; col++) {
                        uint16_t px = (glyph[col] & mask) ? fg_be : bg_be;
                        for (int sx = 0; sx < scale; sx++) {
                            *dst++ = px;
                        }
                    }
                    for (int sx = 0; sx < scale; sx++) {
                        *dst++ = bg_be;
                    }
                }
            }
        }
        disp_flush_bitmap(x, y, x + total_w, y + ch_px, s_dma_buf);
        return;
    }

    int cur_x = x;
    for (int i = 0; i < len; i++) {
        disp_draw_char(cur_x, y, str[i], fg_be, bg_be, scale);
        cur_x += step;
    }
}

static void disp_draw_text_centered(int y, const char *str, uint16_t fg_be, uint16_t bg_be, int scale)
{
    if (!str) {
        return;
    }
    int len = (int)strlen(str);
    int total_w = len * 6 * scale;
    int x = (DISP_LCD_H_RES - total_w) / 2;
    if (x < 0) {
        x = 0;
    }
    disp_draw_text(x, y, str, fg_be, bg_be, scale);
}

/* ============================================================================
 * Crisp Large Clock Digits (42x60 px) & Colon (18x60 px)
 * ============================================================================ */
#define BIG_DIG_W    42
#define BIG_DIG_H    60
#define BIG_COL_W    18
#define BIG_DIG_DASH 10

static void buf_fill_round_rect(uint16_t *buf, int bw, int bh, int x, int y, int w, int h, uint16_t color_be)
{
    for (int py = y; py < y + h; py++) {
        if (py < 0 || py >= bh) {
            continue;
        }
        for (int px = x; px < x + w; px++) {
            if (px < 0 || px >= bw) {
                continue;
            }
            /* Clip 1px corners for smooth rounded segments */
            bool is_corner = ((px == x || px == x + w - 1) && (py == y || py == y + h - 1));
            if (!is_corner) {
                buf[py * bw + px] = color_be;
            }
        }
    }
}

static void disp_draw_big_digit(int x, int y, int digit, uint16_t fg_be, uint16_t bg_be)
{
    /* Segment bits: A=0, B=1, C=2, D=3, E=4, F=5, G=6 */
    static const uint8_t seg_lut[11] = {
        0x3F, /* 0 */
        0x06, /* 1 */
        0x5B, /* 2 */
        0x4F, /* 3 */
        0x66, /* 4 */
        0x6D, /* 5 */
        0x7D, /* 6 */
        0x07, /* 7 */
        0x7F, /* 8 */
        0x6F, /* 9 */
        0x40, /* 10: '-' (segment G only, used for unsynced '--:--') */
    };

    if (!s_panel_handle || !s_dma_buf || digit < 0 || digit > BIG_DIG_DASH) {
        return;
    }

    int total_px = BIG_DIG_W * BIG_DIG_H;
    for (int i = 0; i < total_px; i++) {
        s_dma_buf[i] = bg_be;
    }

    uint8_t mask = seg_lut[digit];
    /* Horizontal segments */
    if (mask & (1U << 0)) buf_fill_round_rect(s_dma_buf, BIG_DIG_W, BIG_DIG_H, 5, 2, 32, 7, fg_be);   /* A */
    if (mask & (1U << 6)) buf_fill_round_rect(s_dma_buf, BIG_DIG_W, BIG_DIG_H, 5, 26, 32, 7, fg_be);  /* G */
    if (mask & (1U << 3)) buf_fill_round_rect(s_dma_buf, BIG_DIG_W, BIG_DIG_H, 5, 51, 32, 7, fg_be);  /* D */
    /* Vertical segments */
    if (mask & (1U << 5)) buf_fill_round_rect(s_dma_buf, BIG_DIG_W, BIG_DIG_H, 2, 5, 7, 24, fg_be);   /* F */
    if (mask & (1U << 1)) buf_fill_round_rect(s_dma_buf, BIG_DIG_W, BIG_DIG_H, 33, 5, 7, 24, fg_be);  /* B */
    if (mask & (1U << 4)) buf_fill_round_rect(s_dma_buf, BIG_DIG_W, BIG_DIG_H, 2, 30, 7, 24, fg_be);  /* E */
    if (mask & (1U << 2)) buf_fill_round_rect(s_dma_buf, BIG_DIG_W, BIG_DIG_H, 33, 30, 7, 24, fg_be); /* C */

    disp_flush_bitmap(x, y, x + BIG_DIG_W, y + BIG_DIG_H, s_dma_buf);
}

static void disp_draw_big_colon(int x, int y, bool on, uint16_t fg_be, uint16_t bg_be)
{
    if (!s_panel_handle || !s_dma_buf) {
        return;
    }
    int total_px = BIG_COL_W * BIG_DIG_H;
    for (int i = 0; i < total_px; i++) {
        s_dma_buf[i] = bg_be;
    }
    if (on) {
        buf_fill_round_rect(s_dma_buf, BIG_COL_W, BIG_DIG_H, 5, 16, 8, 8, fg_be);
        buf_fill_round_rect(s_dma_buf, BIG_COL_W, BIG_DIG_H, 5, 36, 8, 8, fg_be);
    }
    disp_flush_bitmap(x, y, x + BIG_COL_W, y + BIG_DIG_H, s_dma_buf);
}

/* ============================================================================
 * Status Icons (Wi-Fi 24x18 & Night Moon 16x16)
 * ============================================================================ */
static void disp_draw_wifi_icon(int x, int y, bool connected, uint16_t bg_be)
{
    const int w = 24;
    const int h = 18;
    if (!s_panel_handle || !s_dma_buf) {
        return;
    }

    for (int i = 0; i < w * h; i++) {
        s_dma_buf[i] = bg_be;
    }

    uint16_t col = connected ? COL_CYAN : COL_DARK_GRAY;
    /* 4 ascending signal bars */
    buf_fill_round_rect(s_dma_buf, w, h, 2, 13, 4, 4, col);
    buf_fill_round_rect(s_dma_buf, w, h, 7, 9, 4, 8, col);
    buf_fill_round_rect(s_dma_buf, w, h, 12, 5, 4, 12, col);
    buf_fill_round_rect(s_dma_buf, w, h, 17, 1, 4, 16, col);

    if (!connected) {
        /* Red diagonal X overlay */
        for (int i = 0; i < 12; i++) {
            int px1 = 6 + i;
            int py1 = 3 + i;
            int px2 = 17 - i;
            s_dma_buf[py1 * w + px1] = COL_RED;
            s_dma_buf[py1 * w + px2] = COL_RED;
            if (py1 + 1 < h) {
                s_dma_buf[(py1 + 1) * w + px1] = COL_RED;
                s_dma_buf[(py1 + 1) * w + px2] = COL_RED;
            }
        }
    }

    disp_flush_bitmap(x, y, x + w, y + h, s_dma_buf);
}

static void disp_draw_night_icon(int x, int y, bool enabled, uint16_t bg_be)
{
    const int sz = 16;
    if (!s_panel_handle || !s_dma_buf) {
        return;
    }
    for (int i = 0; i < sz * sz; i++) {
        s_dma_buf[i] = bg_be;
    }
    if (enabled) {
        /* Crescent moon built from outer circle minus shifted inner circle */
        for (int py = 0; py < sz; py++) {
            for (int px = 0; px < sz; px++) {
                int dx1 = px - 7;
                int dy1 = py - 8;
                int dx2 = px - 10;
                int dy2 = py - 6;
                if ((dx1 * dx1 + dy1 * dy1 <= 36) && (dx2 * dx2 + dy2 * dy2 > 28)) {
                    s_dma_buf[py * sz + px] = COL_AMBER;
                }
            }
        }
    }
    disp_flush_bitmap(x, y, x + sz, y + sz, s_dma_buf);
}

/* ============================================================================
 * Screen 1: Provisioning QR Code (Black modules on pure White background)
 * ============================================================================ */
typedef struct {
    const char *prov_name;
} qr_draw_ctx_t;

static void qr_draw_cb(esp_qrcode_handle_t qrcode, void *user_data)
{
    const qr_draw_ctx_t *ctx = (const qr_draw_ctx_t *)user_data;
    int qr_size = esp_qrcode_get_size(qrcode);
    if (qr_size <= 0 || !s_panel_handle || !s_dma_buf) {
        return;
    }

    /* Keep bottom 36px for PROV_xxxx + caption, leave >= 3 modules quiet zone on all sides */
    int max_qr_area = 204;
    int mod_px = max_qr_area / (qr_size + 6);
    if (mod_px > 6) {
        mod_px = 6;
    }
    if (mod_px < 1) {
        mod_px = 1;
    }

    int qr_px_size = qr_size * mod_px;
    int x_off = (DISP_LCD_H_RES - qr_px_size) / 2;
    int y_off = (max_qr_area - qr_px_size) / 2;
    if (x_off < 0) x_off = 0;
    if (y_off < 0) y_off = 0;

    /* Render QR module row-by-row inside s_dma_buf (DISP_LCD_H_RES * mod_px <= 1440 <= 3840 px) */
    for (int qy = 0; qy < qr_size; qy++) {
        for (int py = 0; py < mod_px; py++) {
            uint16_t *row_ptr = &s_dma_buf[py * DISP_LCD_H_RES];
            for (int px = 0; px < DISP_LCD_H_RES; px++) {
                row_ptr[px] = COL_WHITE;
            }
            for (int qx = 0; qx < qr_size; qx++) {
                if (esp_qrcode_get_module(qrcode, qx, qy)) {
                    int start_px = x_off + qx * mod_px;
                    for (int sx = 0; sx < mod_px; sx++) {
                        int dst_x = start_px + sx;
                        if (dst_x >= 0 && dst_x < DISP_LCD_H_RES) {
                            row_ptr[dst_x] = COL_BLACK;
                        }
                    }
                }
            }
        }
        disp_flush_bitmap(0, y_off + qy * mod_px,
                          DISP_LCD_H_RES, y_off + (qy + 1) * mod_px, s_dma_buf);
    }

    const char *name = (ctx && ctx->prov_name && ctx->prov_name[0]) ? ctx->prov_name : "PROV_WUKONG";
    disp_draw_text_centered(206, name, COL_BLACK, COL_WHITE, 2);
    disp_draw_text_centered(226, "Scan RainMaker App", COL_DARK_GRAY, COL_WHITE, 1);
}

static void render_provisioning_screen(const char *payload, const char *prov_name)
{
    disp_fill_rect(0, 0, DISP_LCD_H_RES, DISP_LCD_V_RES, COL_WHITE);

    if (!payload || payload[0] == '\0') {
        disp_draw_text_centered(100, "Waiting QR...", COL_BLACK, COL_WHITE, 2);
        return;
    }

    qr_draw_ctx_t qr_ctx = {
        .prov_name = prov_name,
    };
    esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
    cfg.display_func_with_cb = qr_draw_cb;
    cfg.max_qrcode_version = 10;
    cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
    cfg.user_data = &qr_ctx;

    esp_err_t err = esp_qrcode_generate(&cfg, payload);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "QR code generation failed: %s", esp_err_to_name(err));
        disp_draw_text_centered(100, "QR ERROR", COL_RED, COL_WHITE, 2);
        if (prov_name && prov_name[0]) {
            disp_draw_text_centered(130, prov_name, COL_BLACK, COL_WHITE, 2);
        }
    }
}

/* ============================================================================
 * Screen 2: Connecting Screen
 * ============================================================================ */
static void render_connecting_full(const disp_ctx_t *snap)
{
    disp_fill_rect(0, 0, DISP_LCD_H_RES, DISP_LCD_V_RES, COL_BG_DARK);
    disp_fill_rect(0, 0, DISP_LCD_H_RES, 4, COL_CYAN);

    disp_draw_text_centered(24, "WUKONG LIGHT", COL_WHITE, COL_BG_DARK, 3);
    disp_draw_text_centered(56, "Smart Lighting", COL_CYAN, COL_BG_DARK, 1);

    disp_draw_rect_border(18, 78, 204, 108, 2, COL_CARD_BORDER);
    disp_fill_rect(20, 80, 200, 104, COL_CARD_BG);

    disp_draw_wifi_icon(108, 92, snap->wifi_connected, COL_CARD_BG);

    const char *status_line = snap->connect_msg[0] ? snap->connect_msg : "Connecting Wi-Fi...";
    disp_draw_text_centered(122, status_line, snap->prov_auth_failed ? COL_RED : COL_WHITE, COL_CARD_BG, 1);

    if (snap->wifi_ssid[0]) {
        char ssid_line[36];
        snprintf(ssid_line, sizeof(ssid_line), "SSID: %.24s", snap->wifi_ssid);
        disp_draw_text_centered(142, ssid_line, COL_GRAY, COL_CARD_BG, 1);
    }
}

static void render_connecting_dots(uint8_t step)
{
    int start_x = 96;
    int y = 166;
    for (int i = 0; i < 4; i++) {
        uint16_t c = ((step % 4) == (uint8_t)i) ? COL_CYAN : COL_DARK_GRAY;
        disp_fill_rect(start_x + i * 14, y, 8, 8, c);
    }
}

/* ============================================================================
 * Screen 3: Clock + Smart Light Dashboard (Partial Redraw)
 * ============================================================================ */
static void render_clock_header(const wukong_state_t *st, bool force)
{
    if (!force &&
        s_clock_cache.wifi_connected == st->wifi_connected &&
        s_clock_cache.rmaker_connected == st->rmaker_connected &&
        s_clock_cache.night_mode == st->night_mode) {
        return;
    }

    if (force) {
        disp_fill_rect(0, 0, DISP_LCD_H_RES, 34, COL_HEADER_BG);
        disp_fill_rect(0, 34, DISP_LCD_H_RES, 1, COL_CARD_BORDER);
        disp_draw_text(12, 10, "WUKONG", COL_CYAN, COL_HEADER_BG, 2);
    }

    if (force ||
        s_clock_cache.wifi_connected != st->wifi_connected ||
        s_clock_cache.rmaker_connected != st->rmaker_connected) {
        if (!st->rmaker_connected) {
            disp_fill_rect(96, 9, 68, 16, COL_DARK_GRAY);
            if (!st->wifi_connected) {
                disp_draw_text(109, 13, "OFFLINE", COL_AMBER, COL_DARK_GRAY, 1);
            } else {
                disp_draw_text(106, 13, "NO CLOUD", COL_AMBER, COL_DARK_GRAY, 1);
            }
        } else {
            disp_fill_rect(96, 9, 68, 16, COL_HEADER_BG);
        }
    }

    disp_draw_night_icon(176, 9, st->night_mode, COL_HEADER_BG);
    disp_draw_wifi_icon(204, 8, st->wifi_connected, COL_HEADER_BG);

    s_clock_cache.wifi_connected = st->wifi_connected;
    s_clock_cache.rmaker_connected = st->rmaker_connected;
    s_clock_cache.night_mode = st->night_mode;
}

static void render_clock_time_area(const struct tm *ti, bool time_valid,
                                   bool wifi_connected, bool rmaker_connected,
                                   bool colon_on, bool show_seconds, bool force)
{
    const int y_dig = 44;
    const int x_d0 = 19;
    const int x_d1 = 65;
    const int x_col = 111;
    const int x_d2 = 133;
    const int x_d3 = 179;

    bool sync_changed = force || (s_clock_cache.time_synced != time_valid);

    if (!time_valid) {
        if (sync_changed) {
            disp_draw_big_digit(x_d0, y_dig, BIG_DIG_DASH, COL_GRAY, COL_BG_DARK);
            disp_draw_big_digit(x_d1, y_dig, BIG_DIG_DASH, COL_GRAY, COL_BG_DARK);
            disp_draw_big_digit(x_d2, y_dig, BIG_DIG_DASH, COL_GRAY, COL_BG_DARK);
            disp_draw_big_digit(x_d3, y_dig, BIG_DIG_DASH, COL_GRAY, COL_BG_DARK);
        }
        if (sync_changed || s_clock_cache.colon_on != colon_on) {
            disp_draw_big_colon(x_col, y_dig, colon_on, COL_AMBER, COL_BG_DARK);
        }
        if (sync_changed ||
            s_clock_cache.time_wifi_connected != wifi_connected ||
            s_clock_cache.time_rmaker_connected != rmaker_connected) {
            disp_fill_rect(0, 114, DISP_LCD_H_RES, 18, COL_BG_DARK);
            const char *offline_msg = !wifi_connected ? "OFFLINE - No Cloud"
                                                      : (!rmaker_connected ? "NO CLOUD - Syncing"
                                                                           : "Syncing Time...");
            disp_draw_text_centered(116, offline_msg, COL_AMBER, COL_BG_DARK, 2);
        }

        s_clock_cache.time_synced = false;
        s_clock_cache.hour = -1;
        s_clock_cache.min = -1;
        s_clock_cache.sec = -1;
        s_clock_cache.colon_on = colon_on;
        s_clock_cache.show_seconds = show_seconds;
        s_clock_cache.time_wifi_connected = wifi_connected;
        s_clock_cache.time_rmaker_connected = rmaker_connected;
        return;
    }

    bool force_digits = force || sync_changed;
    int h_tens = ti->tm_hour / 10;
    int h_ones = ti->tm_hour % 10;
    int m_tens = ti->tm_min / 10;
    int m_ones = ti->tm_min % 10;

    if (force_digits || s_clock_cache.hour < 0 || (s_clock_cache.hour / 10) != h_tens) {
        disp_draw_big_digit(x_d0, y_dig, h_tens, COL_WHITE, COL_BG_DARK);
    }
    if (force_digits || s_clock_cache.hour < 0 || (s_clock_cache.hour % 10) != h_ones) {
        disp_draw_big_digit(x_d1, y_dig, h_ones, COL_WHITE, COL_BG_DARK);
    }
    if (force_digits || s_clock_cache.colon_on != colon_on) {
        disp_draw_big_colon(x_col, y_dig, colon_on, COL_CYAN, COL_BG_DARK);
    }
    if (force_digits || s_clock_cache.min < 0 || (s_clock_cache.min / 10) != m_tens) {
        disp_draw_big_digit(x_d2, y_dig, m_tens, COL_WHITE, COL_BG_DARK);
    }
    if (force_digits || s_clock_cache.min < 0 || (s_clock_cache.min % 10) != m_ones) {
        disp_draw_big_digit(x_d3, y_dig, m_ones, COL_WHITE, COL_BG_DARK);
    }

    int year = ti->tm_year + 1900;
    int mon = ti->tm_mon + 1;
    int day = ti->tm_mday;
    bool date_changed = force_digits ||
                        s_clock_cache.day != day ||
                        s_clock_cache.mon != mon ||
                        s_clock_cache.year != year ||
                        s_clock_cache.show_seconds != show_seconds;
    bool sec_changed = show_seconds && (force_digits || s_clock_cache.sec != ti->tm_sec || date_changed);

    if (date_changed) {
        disp_fill_rect(0, 114, DISP_LCD_H_RES, 18, COL_BG_DARK);
        char date_buf[40];
        snprintf(date_buf, sizeof(date_buf), "%02u/%02u/%04u",
                 (unsigned)(day % 100), (unsigned)(mon % 100), (unsigned)(year % 10000));
        if (show_seconds) {
            disp_draw_text(30, 116, date_buf, COL_GRAY, COL_BG_DARK, 2);
        } else {
            disp_draw_text_centered(116, date_buf, COL_GRAY, COL_BG_DARK, 2);
        }
    }

    if (sec_changed) {
        char sec_buf[16];
        snprintf(sec_buf, sizeof(sec_buf), ":%02u", (unsigned)(ti->tm_sec % 60));
        disp_draw_text(174, 116, sec_buf, COL_CYAN, COL_BG_DARK, 2);
    }

    s_clock_cache.time_synced = true;
    s_clock_cache.hour = ti->tm_hour;
    s_clock_cache.min = ti->tm_min;
    s_clock_cache.sec = ti->tm_sec;
    s_clock_cache.day = day;
    s_clock_cache.mon = mon;
    s_clock_cache.year = year;
    s_clock_cache.colon_on = colon_on;
    s_clock_cache.show_seconds = show_seconds;
    s_clock_cache.time_wifi_connected = wifi_connected;
    s_clock_cache.time_rmaker_connected = rmaker_connected;
}

static void render_clock_light_card(const wukong_state_t *st, bool force)
{
    bool changed = force ||
                   s_clock_cache.light_on != st->power ||
                   s_clock_cache.brightness != st->brightness ||
                   s_clock_cache.r != st->r ||
                   s_clock_cache.g != st->g ||
                   s_clock_cache.b != st->b ||
                   s_clock_cache.sleep_timer_rem_sec != st->sleep_timer_rem_sec ||
                   strcmp(s_clock_cache.scene_name, st->scene) != 0;
    if (!changed) {
        return;
    }

    if (force) {
        disp_draw_rect_border(10, 144, 220, 90, 2, COL_CARD_BORDER);
        disp_fill_rect(12, 146, 216, 86, COL_CARD_BG);
    }

    /* Power ON/OFF badge */
    uint16_t badge_col = st->power ? COL_GREEN_DARK : COL_DARK_GRAY;
    disp_fill_rect(18, 150, 48, 22, badge_col);
    disp_draw_text(st->power ? 30 : 24, 154, st->power ? "ON " : "OFF", COL_WHITE, badge_col, 2);

    /* Brightness percentage */
    char bri_buf[12];
    snprintf(bri_buf, sizeof(bri_buf), "%3u%%", (unsigned)st->brightness);
    disp_fill_rect(76, 150, 98, 22, COL_CARD_BG);
    disp_draw_text(76, 154, "BRI:", COL_GRAY, COL_CARD_BG, 2);
    disp_draw_text(124, 154, bri_buf, st->power ? COL_WHITE : COL_GRAY, COL_CARD_BG, 2);

    /* RGB Color Swatch */
    uint16_t swatch_col = st->power ? RGB565_BE(st->r, st->g, st->b) : COL_BG_DARK;
    disp_draw_rect_border(186, 150, 34, 22, 2, COL_WHITE);
    disp_fill_rect(188, 152, 30, 18, swatch_col);

    /* Brightness Bar */
    int bar_x = 18;
    int bar_y = 178;
    int bar_w = 202;
    int bar_h = 7;
    int fill_w = (st->power) ? (bar_w * (int)st->brightness) / 100 : 0;
    uint16_t bar_col = (st->r == 0 && st->g == 0 && st->b == 0) ? COL_CYAN : RGB565_BE(st->r, st->g, st->b);
    if (!st->power) {
        bar_col = COL_DARK_GRAY;
    }
    disp_fill_rect(bar_x, bar_y, bar_w, bar_h, COL_BG_DARK);
    if (fill_w > 0) {
        disp_fill_rect(bar_x, bar_y, fill_w, bar_h, bar_col);
    }

    /* Scene row */
    char scene_line[28];
    snprintf(scene_line, sizeof(scene_line), "SCN: %.12s", st->scene[0] ? st->scene : "Manual");
    disp_fill_rect(18, 190, 206, 16, COL_CARD_BG);
    disp_draw_text(18, 191, scene_line, COL_INDIGO, COL_CARD_BG, 2);

    /* Sleep Timer countdown row (shown when sleep_timer_rem_sec > 0) */
    if (force || s_clock_cache.sleep_timer_rem_sec != st->sleep_timer_rem_sec) {
        disp_fill_rect(18, 210, 206, 16, COL_CARD_BG);
        if (st->sleep_timer_rem_sec > 0) {
            uint32_t mm = st->sleep_timer_rem_sec / 60U;
            uint32_t ss = st->sleep_timer_rem_sec % 60U;
            char timer_line[24];
            snprintf(timer_line, sizeof(timer_line), "TIMER %02lu:%02lu",
                     (unsigned long)(mm % 1000UL), (unsigned long)ss);
            disp_draw_text(18, 211, timer_line, COL_AMBER, COL_CARD_BG, 2);
        }
    }

    s_clock_cache.light_on = st->power;
    s_clock_cache.brightness = st->brightness;
    s_clock_cache.r = st->r;
    s_clock_cache.g = st->g;
    s_clock_cache.b = st->b;
    s_clock_cache.sleep_timer_rem_sec = st->sleep_timer_rem_sec;
    strlcpy(s_clock_cache.scene_name, st->scene, sizeof(s_clock_cache.scene_name));
}

static void render_clock_screen(const wukong_state_t *st, bool show_seconds, bool colon_on, bool force_full)
{
    if (force_full) {
        disp_fill_rect(0, 0, DISP_LCD_H_RES, DISP_LCD_V_RES, COL_BG_DARK);
        memset(&s_clock_cache, 0, sizeof(s_clock_cache));
        s_clock_cache.hour = -1;
        s_clock_cache.min = -1;
        s_clock_cache.sec = -1;
    }

    time_t now = 0;
    struct tm timeinfo = {0};
    time(&now);
    localtime_r(&now, &timeinfo);
    bool time_valid = st->time_synced || (timeinfo.tm_year >= (2024 - 1900));

    render_clock_header(st, force_full);
    render_clock_time_area(&timeinfo, time_valid, st->wifi_connected, st->rmaker_connected,
                           colon_on, show_seconds, force_full);
    render_clock_light_card(st, force_full);
}

/* ============================================================================
 * Screen 4: OTA Progress / Status Screen
 * ============================================================================ */
static void render_ota_screen(const disp_ctx_t *snap, bool full_clear)
{
    if (full_clear) {
        disp_fill_rect(0, 0, DISP_LCD_H_RES, DISP_LCD_V_RES, COL_BG_DARK);
        disp_fill_rect(0, 0, DISP_LCD_H_RES, 36, COL_HEADER_BG);
        disp_fill_rect(0, 36, DISP_LCD_H_RES, 2, COL_AMBER);
        disp_draw_text_centered(11, "OTA UPDATE", COL_WHITE, COL_HEADER_BG, 2);
        disp_draw_rect_border(14, 54, 212, 166, 2, COL_CARD_BORDER);
    }

    disp_fill_rect(16, 56, 208, 162, COL_CARD_BG);

    const char *status_str = "PREPARING";
    uint16_t status_col = COL_AMBER;
    int bar_pct = (snap->ota_progress >= 0) ? snap->ota_progress : 15;

    switch (snap->ota_stage) {
        case OTA_UI_STARTING:
            status_str = "STARTING...";
            status_col = COL_CYAN;
            if (snap->ota_progress < 0) bar_pct = 15;
            break;
        case OTA_UI_IN_PROGRESS:
            status_str = "DOWNLOADING";
            status_col = COL_BLUE;
            if (snap->ota_progress < 0) bar_pct = 55;
            break;
        case OTA_UI_SUCCESSFUL:
            status_str = "SUCCESSFUL!";
            status_col = COL_GREEN_DARK;
            bar_pct = 100;
            break;
        case OTA_UI_REBOOT:
            status_str = "REBOOTING!";
            status_col = COL_WHITE;
            bar_pct = 100;
            break;
        case OTA_UI_FAILED:
            status_str = "OTA FAILED";
            status_col = COL_RED;
            bar_pct = 0;
            break;
        case OTA_UI_REJECTED:
            status_str = "REJECTED";
            status_col = COL_RED;
            bar_pct = 0;
            break;
        case OTA_UI_DELAYED:
            status_str = "DELAYED";
            status_col = COL_AMBER;
            break;
        default:
            break;
    }

    disp_fill_rect(36, 70, 168, 28, status_col);
    disp_draw_text_centered(77, status_str, COL_WHITE, status_col, 2);

    /* Wrap ota_detail up to 2 lines (max 30 chars per line at scale 1) */
    if (snap->ota_detail[0]) {
        char line1[32] = {0};
        char line2[32] = {0};
        strlcpy(line1, snap->ota_detail, sizeof(line1));
        if (strlen(snap->ota_detail) > 30) {
            strlcpy(line2, snap->ota_detail + 30, sizeof(line2));
        }
        disp_draw_text_centered(118, line1, COL_WHITE, COL_CARD_BG, 1);
        if (line2[0]) {
            disp_draw_text_centered(132, line2, COL_GRAY, COL_CARD_BG, 1);
        }
    } else {
        disp_draw_text_centered(122, "Do not power off device", COL_GRAY, COL_CARD_BG, 1);
    }

    /* Progress bar */
    int bx = 28;
    int by = 166;
    int bw = 184;
    int bh = 16;
    disp_draw_rect_border(bx, by, bw, bh, 2, COL_GRAY);
    disp_fill_rect(bx + 2, by + 2, bw - 4, bh - 4, COL_BG_DARK);
    if (bar_pct > 0) {
        if (bar_pct > 100) bar_pct = 100;
        int fw = ((bw - 4) * bar_pct) / 100;
        if (fw > 0) {
            disp_fill_rect(bx + 2, by + 2, fw, bh - 4, status_col);
        }
    }

    if (snap->ota_progress >= 0 && snap->ota_progress <100) {
        char pct_buf[16];
        snprintf(pct_buf, sizeof(pct_buf), "%d%%", snap->ota_progress);
        disp_draw_text_centered(192, pct_buf, COL_WHITE, COL_CARD_BG, 2);
    } else if (snap->ota_stage == OTA_UI_SUCCESSFUL || snap->ota_stage == OTA_UI_REBOOT) {
        disp_draw_text_centered(194, "Rebooting...", COL_GREEN, COL_CARD_BG, 1);
    }
}

/* ============================================================================
 * Display Background Task & Sleep-Aware Refresh Loop
 * ============================================================================ */
static bool disp_is_sys_time_valid(struct tm *out_ti)
{
    time_t now = 0;
    struct tm ti = {0};
    time(&now);
    localtime_r(&now, &ti);
    if (out_ti) {
        *out_ti = ti;
    }
    return (ti.tm_year >= (2024 - 1900));
}

static void display_task(void *arg)
{
    (void)arg;
    bool first_boot_draw = true;
    bool colon_on = true;
    bool ntp_synced_logged = false;
    int64_t last_sntp_retry_us = 0;

    while (1) {
        disp_ctx_t snap;
        wukong_state_t st;
        struct tm cur_ti = {0};
        bool low_power_clock = false;
        int64_t now_us = esp_timer_get_time();
        bool sys_time_valid = disp_is_sys_time_valid(&cur_ti);

        app_state_get_snapshot(&st);
        bool time_ok = st.time_synced || sys_time_valid;

        if (sys_time_valid) {
            if (!st.time_synced) {
                wukong_state_t *wst = app_state_lock();
                wst->time_synced = true;
                app_state_unlock();
                st.time_synced = true;
            }
            if (!ntp_synced_logged) {
                ESP_LOGI(TAG, "NTP synced: %04d-%02d-%02d %02d:%02d:%02d",
                         cur_ti.tm_year + 1900, cur_ti.tm_mon + 1, cur_ti.tm_mday,
                         cur_ti.tm_hour, cur_ti.tm_min, cur_ti.tm_sec);
                ntp_synced_logged = true;
            }
        }

        xSemaphoreTake(s_mutex, portMAX_DELAY);

        if (st.wifi_connected != s_disp.wifi_connected) {
            wukong_state_t *wst = app_state_lock();
            wst->wifi_connected = s_disp.wifi_connected;
            app_state_unlock();
            st.wifi_connected = s_disp.wifi_connected;
        }

        /* Retry esp_sntp_restart() every 15s if Wi-Fi is up but NTP is not synced yet */
        if (s_disp.wifi_connected && !time_ok) {
            if (last_sntp_retry_us == 0) {
                last_sntp_retry_us = now_us;
            } else if ((now_us - last_sntp_retry_us) >= 15000000LL) {
                last_sntp_retry_us = now_us;
                if (esp_sntp_enabled()) {
                    esp_sntp_restart();
                    ESP_LOGW(TAG, "NTP not synced after 15s, retrying esp_sntp_restart()...");
                }
            }
        } else {
            last_sntp_retry_us = 0;
        }

        /* Auto-transition CONNECTING -> CLOCK once Wi-Fi IP & SNTP time are valid */
        if (s_disp.state == DISP_STATE_CONNECTING && s_disp.wifi_connected && time_ok) {
            s_disp.state = DISP_STATE_CLOCK;
            s_disp.state_dirty = true;
        }

        /* Auto-recover from failed/rejected/delayed OTA after 5 seconds */
        if (s_disp.state == DISP_STATE_OTA &&
            (s_disp.ota_stage == OTA_UI_FAILED ||
             s_disp.ota_stage == OTA_UI_REJECTED ||
             s_disp.ota_stage == OTA_UI_DELAYED) &&
            s_disp.ota_end_us > 0 && now_us >= s_disp.ota_end_us) {
            s_disp.ota_end_us = 0;
            app_state_set_ota_running(false);
            s_disp.state = (s_disp.wifi_connected && time_ok) ? DISP_STATE_CLOCK : DISP_STATE_CONNECTING;
            s_disp.state_dirty = true;
        }

        bool wake_boost = (s_disp.wake_until_us > now_us);
        if (st.power && !st.night_mode) {
            s_disp.wake_until_us = 0;
            wake_boost = false;
        }

        low_power_clock = (s_disp.state == DISP_STATE_CLOCK) &&
                          (!st.power || st.night_mode) &&
                          !wake_boost;

        uint8_t target_bl = low_power_clock ? DISP_BACKLIGHT_SLEEP_PCT : DISP_BACKLIGHT_ACTIVE_PCT;
        disp_apply_backlight_cached(target_bl);

        snap = s_disp;
        bool do_full = s_disp.state_dirty || first_boot_draw;
        s_disp.state_dirty = false;
        s_disp.ota_dirty = false;
        if (snap.state == DISP_STATE_CONNECTING) {
            s_disp.anim_step++;
        }
        xSemaphoreGive(s_mutex);

        first_boot_draw = false;

        switch (snap.state) {
            case DISP_STATE_PROVISIONING:
                if (do_full) {
                    render_provisioning_screen(snap.has_qr_payload ? snap.qr_payload : NULL, snap.prov_name);
                }
                break;

            case DISP_STATE_CONNECTING:
                if (do_full) {
                    render_connecting_full(&snap);
                }
                render_connecting_dots(snap.anim_step);
                break;

            case DISP_STATE_CLOCK:
                st.rmaker_connected = st.rmaker_connected || snap.rmaker_connected;
                if (low_power_clock) {
                    colon_on = true;
                    render_clock_screen(&st, false, true, do_full);
                } else {
                    colon_on = !colon_on;
                    render_clock_screen(&st, true, colon_on, do_full);
                }
                break;

            case DISP_STATE_OTA:
                render_ota_screen(&snap, do_full);
                break;

            default:
                break;
        }

        /* Compute sleep duration so Light Sleep engages cleanly when idle */
        TickType_t wait_ticks;
        if (snap.state == DISP_STATE_PROVISIONING) {
            wait_ticks = pdMS_TO_TICKS(5000);
        } else if (snap.state == DISP_STATE_CONNECTING) {
            wait_ticks = (st.wifi_connected && !time_ok) ? pdMS_TO_TICKS(1000) : pdMS_TO_TICKS(500);
        } else if (snap.state == DISP_STATE_OTA) {
            wait_ticks = pdMS_TO_TICKS(1000);
        } else if (low_power_clock) {
            time_t t_now = 0;
            struct tm ti = {0};
            time(&t_now);
            localtime_r(&t_now, &ti);
            int sec_to_next_min = 60 - ti.tm_sec;
            if (sec_to_next_min <= 0 || sec_to_next_min > 60) {
                sec_to_next_min = 60;
            }
            wait_ticks = pdMS_TO_TICKS((uint32_t)sec_to_next_min * 1000U);
            if (wait_ticks < pdMS_TO_TICKS(1000)) {
                wait_ticks = pdMS_TO_TICKS(DISP_CLOCK_REFRESH_SLEEP_MS);
            }
        } else {
            uint32_t next_ms = DISP_CLOCK_REFRESH_ACTIVE_MS;
            if (wake_boost && (!st.power || st.night_mode)) {
                int64_t rem_ms = (snap.wake_until_us - esp_timer_get_time()) / 1000;
                if (rem_ms > 0 && rem_ms < (int64_t)next_ms) {
                    next_ms = (uint32_t)rem_ms + 20U;
                }
            }
            wait_ticks = pdMS_TO_TICKS(next_ms);
        }

        ulTaskNotifyTake(pdTRUE, wait_ticks);
    }
}

/* ============================================================================
 * ESP Event Handlers (Provisioning, Wi-Fi, IP, RainMaker OTA, Timezone)
 * ============================================================================ */
static int parse_ota_progress(const char *info)
{
    if (!info) {
        return -1;
    }
    const char *pct = strchr(info, '%');
    if (!pct || pct == info) {
        return -1;
    }
    const char *p = pct - 1;
    while (p > info && isdigit((unsigned char)*(p - 1))) {
        p--;
    }
    if (!isdigit((unsigned char)*p)) {
        return -1;
    }
    int val = atoi(p);
    if (val < 0) val = 0;
    if (val > 100) val = 100;
    return val;
}

static void disp_notify_task(void)
{
    if (s_disp_task) {
        xTaskNotifyGive(s_disp_task);
    }
}

static void disp_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (!s_mutex) {
        return;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    if (event_base == NETWORK_PROV_EVENT) {
        switch (event_id) {
            case NETWORK_PROV_WIFI_CRED_RECV: {
                wifi_sta_config_t *cfg = (wifi_sta_config_t *)event_data;
                if (cfg) {
                    strlcpy(s_disp.wifi_ssid, (const char *)cfg->ssid, sizeof(s_disp.wifi_ssid));
                }
                s_disp.prov_auth_failed = false;
                strlcpy(s_disp.connect_msg, "Connecting Wi-Fi...", sizeof(s_disp.connect_msg));
                if (s_disp.state != DISP_STATE_CLOCK && s_disp.state != DISP_STATE_OTA) {
                    s_disp.state = DISP_STATE_CONNECTING;
                    s_disp.state_dirty = true;
                }
                break;
            }
            case NETWORK_PROV_WIFI_CRED_FAIL:
                s_disp.prov_auth_failed = true;
                strlcpy(s_disp.connect_msg, "Wi-Fi Auth Failed!", sizeof(s_disp.connect_msg));
                if (s_disp.state != DISP_STATE_CLOCK && s_disp.state != DISP_STATE_OTA) {
                    s_disp.state = DISP_STATE_CONNECTING;
                    s_disp.state_dirty = true;
                }
                break;
            case NETWORK_PROV_WIFI_CRED_SUCCESS:
                s_disp.prov_auth_failed = false;
                s_disp.prov_active = false;
                strlcpy(s_disp.connect_msg, "Syncing NTP Time...", sizeof(s_disp.connect_msg));
                if (s_disp.state == DISP_STATE_CLOCK) {
                    s_disp.state_dirty = true;
                } else if (s_disp.state != DISP_STATE_OTA) {
                    s_disp.state = DISP_STATE_CONNECTING;
                    s_disp.state_dirty = true;
                }
                break;
            case NETWORK_PROV_END:
                s_disp.prov_active = false;
                break;
            default:
                break;
        }
    } else if (event_base == WIFI_EVENT) {
        if (event_id == WIFI_EVENT_STA_START) {
            wifi_config_t conf = {0};
            if (esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK && conf.sta.ssid[0] != '\0') {
                strlcpy(s_disp.wifi_ssid, (const char *)conf.sta.ssid, sizeof(s_disp.wifi_ssid));
            }
            s_disp.wifi_connected = false;
            if (s_disp.state != DISP_STATE_PROVISIONING &&
                s_disp.state != DISP_STATE_CLOCK &&
                s_disp.state != DISP_STATE_OTA) {
                strlcpy(s_disp.connect_msg, "Connecting Wi-Fi...", sizeof(s_disp.connect_msg));
                s_disp.state = DISP_STATE_CONNECTING;
                s_disp.state_dirty = true;
            }
        } else if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
            s_disp.wifi_connected = false;
            wukong_state_t *wst = app_state_lock();
            wst->wifi_connected = false;
            if (disp_is_sys_time_valid(NULL)) {
                wst->time_synced = true;
            }
            app_state_unlock();
            if (s_disp.state == DISP_STATE_CONNECTING) {
                strlcpy(s_disp.connect_msg, "Reconnecting Wi-Fi...", sizeof(s_disp.connect_msg));
                s_disp.state_dirty = true;
            }
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        s_disp.wifi_connected = true;
        s_disp.prov_auth_failed = false;
        wukong_state_t *wst = app_state_lock();
        wst->wifi_connected = true;
        if (disp_is_sys_time_valid(NULL)) {
            wst->time_synced = true;
        }
        bool time_ok = wst->time_synced;
        app_state_unlock();
        if (s_disp.state != DISP_STATE_OTA) {
            if (s_disp.state == DISP_STATE_CLOCK) {
                s_disp.state_dirty = true;
            } else if (time_ok) {
                s_disp.state = DISP_STATE_CLOCK;
                s_disp.state_dirty = true;
            } else {
                strlcpy(s_disp.connect_msg, "Syncing NTP Time...", sizeof(s_disp.connect_msg));
                s_disp.state = DISP_STATE_CONNECTING;
                s_disp.state_dirty = true;
            }
        }
    } else if (event_base == RMAKER_OTA_EVENT) {
        const char *info = (const char *)event_data;
        bool prev_ota = (s_disp.state == DISP_STATE_OTA);
        s_disp.state = DISP_STATE_OTA;
        s_disp.wake_until_us = esp_timer_get_time() + 30000000LL;
        app_state_set_ota_running(true);
        if (!prev_ota) {
            s_disp.state_dirty = true;
        }
        s_disp.ota_dirty = true;

        if (info && info[0]) {
            strlcpy(s_disp.ota_detail, info, sizeof(s_disp.ota_detail));
        } else {
            s_disp.ota_detail[0] = '\0';
        }
        int parsed_pct = parse_ota_progress(info);
        if (parsed_pct >= 0) {
            s_disp.ota_progress = parsed_pct;
        }

        switch (event_id) {
            case RMAKER_OTA_EVENT_STARTING:
                s_disp.ota_stage = OTA_UI_STARTING;
                s_disp.ota_progress = -1;
                s_disp.ota_end_us = 0;
                break;
            case RMAKER_OTA_EVENT_IN_PROGRESS:
                s_disp.ota_stage = OTA_UI_IN_PROGRESS;
                s_disp.ota_end_us = 0;
                break;
            case RMAKER_OTA_EVENT_SUCCESSFUL:
                s_disp.ota_stage = OTA_UI_SUCCESSFUL;
                s_disp.ota_progress = 100;
                s_disp.ota_end_us = 0;
                s_disp.state = DISP_STATE_CONNECTING;
                break;
            case RMAKER_OTA_EVENT_REQ_FOR_REBOOT:
                s_disp.ota_stage = OTA_UI_REBOOT;
                s_disp.ota_progress = 100;
                s_disp.ota_end_us = 0;
                s_disp.state = DISP_STATE_CONNECTING;
                break;
            case RMAKER_OTA_EVENT_FAILED:
                s_disp.ota_stage = OTA_UI_FAILED;
                s_disp.ota_end_us = esp_timer_get_time() + 5000000LL;
                app_state_set_ota_running(false);
                break;
            case RMAKER_OTA_EVENT_REJECTED:
                s_disp.ota_stage = OTA_UI_REJECTED;
                s_disp.ota_end_us = esp_timer_get_time() + 5000000LL;
                app_state_set_ota_running(false);
                break;
            case RMAKER_OTA_EVENT_DELAYED:
                s_disp.ota_stage = OTA_UI_DELAYED;
                s_disp.ota_end_us = esp_timer_get_time() + 5000000LL;
                app_state_set_ota_running(false);
                break;
            default:
                break;
        }
    } else if (event_base == RMAKER_COMMON_EVENT) {
        if (event_id == RMAKER_MQTT_EVENT_CONNECTED) {
            s_disp.rmaker_connected = true;
            s_disp.prov_active = false;
            if (s_disp.state != DISP_STATE_OTA && s_disp.state != DISP_STATE_CLOCK) {
                s_disp.state = DISP_STATE_CLOCK;
                s_disp.state_dirty = true;
            }
        } else if (event_id == RMAKER_MQTT_EVENT_DISCONNECTED) {
            s_disp.rmaker_connected = false;
        } else if (event_id == RMAKER_EVENT_TZ_CHANGED || event_id == RMAKER_EVENT_TZ_POSIX_CHANGED) {
            if (s_disp.state == DISP_STATE_CLOCK) {
                s_disp.state_dirty = true;
            }
        }
    }

    xSemaphoreGive(s_mutex);
    disp_notify_task();
}

/* ============================================================================
 * Public API Implementation
 * ============================================================================ */
esp_err_t app_display_init(void)
{
    if (s_disp_task != NULL) {
        return ESP_OK;
    }

    s_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_mutex != NULL, ESP_ERR_NO_MEM, TAG, "mutex alloc failed");

    s_trans_done_sem = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s_trans_done_sem != NULL, ESP_ERR_NO_MEM, TAG, "trans_done_sem alloc failed");

    s_dma_buf = heap_caps_malloc(DISP_DMA_BUF_PIXELS * sizeof(uint16_t), MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(s_dma_buf != NULL, ESP_ERR_NO_MEM, TAG, "DMA buffer alloc failed");

    /* 1. Initialize SPI2_HOST */
    spi_bus_config_t buscfg = {
        .sclk_io_num = DISP_PIN_SCLK,
        .mosi_io_num = DISP_PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = DISP_DMA_BUF_PIXELS * sizeof(uint16_t) + 8,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(DISP_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO),
                        TAG, "SPI bus init failed");

    /* 2. Attach ST7789 Panel IO */
    esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = DISP_PIN_CS,
        .dc_gpio_num = DISP_PIN_DC,
        .spi_mode = DISP_SPI_MODE,
        .pclk_hz = DISP_SPI_CLK_HZ,
        .trans_queue_depth = 10,
        .on_color_trans_done = disp_on_color_trans_done,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)DISP_SPI_HOST, &io_config, &s_io_handle),
                        TAG, "panel io spi failed");

    /* 3. Create & Initialize ST7789 Panel */
    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = DISP_PIN_RST,
        .rgb_ele_order = (DISP_LCD_COLOR_BGR) ? LCD_RGB_ELEMENT_ORDER_BGR : LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(s_io_handle, &panel_config, &s_panel_handle),
                        TAG, "new panel st7789 failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel_handle), TAG, "panel reset failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel_handle), TAG, "panel init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(s_panel_handle, DISP_LCD_INVERT_COLOR != 0),
                        TAG, "panel invert color failed");
#if DISP_ROTATE_180
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel_handle, true, true), TAG, "panel mirror failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel_handle, 0, 80), TAG, "panel set gap failed");
#else
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel_handle, false, false), TAG, "panel mirror failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel_handle, 0, 0), TAG, "panel set gap failed");
#endif
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel_handle, true),
                        TAG, "panel disp on failed");

    /* 4. Initialize LEDC Backlight */
    ESP_RETURN_ON_ERROR(disp_backlight_init(), TAG, "backlight init failed");
    disp_apply_backlight_cached(DISP_BACKLIGHT_ACTIVE_PCT);

    /* 5. Subscribe to Provisioning, Wi-Fi, IP, RainMaker Common/MQTT, OTA & Timezone Events */
    ESP_ERROR_CHECK(esp_event_handler_register(NETWORK_PROV_EVENT, ESP_EVENT_ANY_ID, &disp_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &disp_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &disp_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(RMAKER_OTA_EVENT, ESP_EVENT_ANY_ID, &disp_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(RMAKER_COMMON_EVENT, ESP_EVENT_ANY_ID, &disp_event_handler, NULL));

    /* 6. Start Display Render Task */
    BaseType_t ok = xTaskCreate(display_task, "display_task", DISP_TASK_STACK_SIZE, NULL,
                                DISP_TASK_PRIORITY, &s_disp_task);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "display_task create failed");

    ESP_LOGI(TAG, "ST7789 240x240 initialized (SCLK=%d MOSI=%d DC=%d RST=%d CS=%d BLK=%d)",
             DISP_PIN_SCLK, DISP_PIN_MOSI, DISP_PIN_DC, DISP_PIN_RST, DISP_PIN_CS, DISP_PIN_BLK);
    return ESP_OK;
}

void app_display_set_state(display_state_t state)
{
    if (!s_mutex) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_disp.state != state) {
        s_disp.state = state;
        s_disp.state_dirty = true;
    }
    xSemaphoreGive(s_mutex);
    disp_notify_task();
}

display_state_t app_display_get_state(void)
{
    if (!s_mutex) return DISP_STATE_CONNECTING;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    display_state_t st = s_disp.state;
    xSemaphoreGive(s_mutex);
    return st;
}

void app_display_prov_qr_cb(const char *payload, const char *service_name, const char *pop, const char *transport)
{
    (void)pop;
    (void)transport;
    if (!s_mutex || !payload) return;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    strlcpy(s_disp.qr_payload, payload, sizeof(s_disp.qr_payload));
    if (service_name) {
        strlcpy(s_disp.prov_name, service_name, sizeof(s_disp.prov_name));
    } else {
        s_disp.prov_name[0] = '\0';
    }
    s_disp.has_qr_payload = true;
    s_disp.prov_active = true;
    s_disp.rmaker_connected = false;
    s_disp.state = DISP_STATE_PROVISIONING;
    s_disp.state_dirty = true;
    xSemaphoreGive(s_mutex);

    disp_notify_task();
}

void app_display_notify(void)
{
    disp_notify_task();
}

void app_display_on_user_activity(void)
{
    if (!s_mutex) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_disp.wake_until_us = esp_timer_get_time() + ((int64_t)DISP_WAKE_BOOST_MS * 1000LL);
    xSemaphoreGive(s_mutex);

    disp_notify_task();
}

void app_display_toggle_qr_clock(void)
{
    if (!s_mutex) {
        return;
    }

    bool notify = false;
    wukong_state_t st;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    app_state_get_snapshot(&st);

    bool cloud_connected = st.rmaker_connected || s_disp.rmaker_connected || app_rmaker_is_mqtt_ready();
    if (st.ota_running || s_disp.state == DISP_STATE_OTA) {
        ESP_LOGI(TAG,"st.ota running %d and s_disp.state %d",st.ota_running, s_disp.state);
        ESP_LOGI(TAG, "Reset button single click ignored: OTA update in progress");
    } else if (cloud_connected) {
        ESP_LOGI(TAG, "Reset button single click ignored: already connected to RainMaker Cloud");
    } else if (s_disp.state == DISP_STATE_PROVISIONING) {
        s_disp.state = DISP_STATE_CLOCK;
        s_disp.state_dirty = true;
        s_disp.wake_until_us = esp_timer_get_time() + ((int64_t)DISP_WAKE_BOOST_MS * 1000LL);
        notify = true;
        ESP_LOGI(TAG, "Reset button single click: Display switched QR -> CLOCK (BLE provisioning active)");
    } else if (s_disp.state == DISP_STATE_CLOCK) {
        if (s_disp.has_qr_payload && s_disp.qr_payload[0] != '\0' && s_disp.prov_active) {
            s_disp.state = DISP_STATE_PROVISIONING;
            s_disp.state_dirty = true;
            s_disp.wake_until_us = esp_timer_get_time() + ((int64_t)DISP_WAKE_BOOST_MS * 1000LL);
            notify = true;
            ESP_LOGI(TAG, "Reset button single click: Display switched CLOCK -> QR");
        } else {
            ESP_LOGI(TAG, "Reset button single click ignored: no active QR payload, staying on CLOCK");
        }
    } else if (s_disp.state == DISP_STATE_CONNECTING) {
        s_disp.state = DISP_STATE_CLOCK;
        s_disp.state_dirty = true;
        s_disp.wake_until_us = esp_timer_get_time() + ((int64_t)DISP_WAKE_BOOST_MS * 1000LL);
        notify = true;
        ESP_LOGI(TAG, "Reset button single click: Display switched CONNECTING -> CLOCK (offline)");
    }

    xSemaphoreGive(s_mutex);

    if (notify) {
        disp_notify_task();
    }
}
