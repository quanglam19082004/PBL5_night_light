#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Hardware Configuration (ST7789 240x240 SPI TFT + LEDC PWM Backlight)
 * ============================================================================ */
#define DISP_SPI_HOST               SPI2_HOST

#define DISP_PIN_SCLK               7
#define DISP_PIN_MOSI               6
#define DISP_PIN_RST                5
#define DISP_PIN_DC                 4
#define DISP_PIN_CS                 18       /* Set to -1 if module has no CS pin */
#define DISP_PIN_BLK                19       /* LEDC PWM backlight control */

#define DISP_LCD_H_RES              240
#define DISP_LCD_V_RES              240
#define DISP_SPI_CLK_HZ             (20 * 1000 * 1000)
#define DISP_LCD_INVERT_COLOR       1       /* 1 for typical 1.3" IPS ST7789, 0 otherwise */
#define DISP_LCD_COLOR_BGR          0       /* 0 = RGB (default), 1 = BGR (toggle if yellow/orange turns blue) */
#define DISP_ROTATE_180             0       /* 1 to rotate 180 deg (bottom pins), applies mirror(true,true) + y_gap=80 */
#define DISP_SPI_MODE               ((DISP_PIN_CS) < 0 ? 3 : 0)

/* LEDC Backlight PWM Configuration */
#define DISP_BL_LEDC_TIMER          LEDC_TIMER_0
#define DISP_BL_LEDC_CHANNEL        LEDC_CHANNEL_0
#define DISP_BL_LEDC_FREQ_HZ        5000
#define DISP_BL_LEDC_RES            LEDC_TIMER_10_BIT

#define DISP_BACKLIGHT_ACTIVE_PCT   90
#define DISP_BACKLIGHT_SLEEP_PCT    10
#define DISP_WAKE_BOOST_MS          10000

/* Clock Refresh Intervals (ms) */
#define DISP_CLOCK_REFRESH_ACTIVE_MS 1000
#define DISP_CLOCK_REFRESH_SLEEP_MS  60000

/* ============================================================================
 * Display State Machine
 * ============================================================================ */
typedef enum {
    DISP_STATE_PROVISIONING = 0,
    DISP_STATE_CONNECTING,
    DISP_STATE_CLOCK,
    DISP_STATE_OTA,
} display_state_t;

#define DISP_STATE_QR               DISP_STATE_PROVISIONING

/**
 * @brief Initialize ST7789 SPI display, LEDC backlight, event handlers, and render task.
 */
esp_err_t app_display_init(void);

/**
 * @brief Transition display state machine to a new state.
 */
void app_display_set_state(display_state_t state);

/**
 * @brief Get current display state.
 */
display_state_t app_display_get_state(void);

/**
 * @brief Set backlight brightness via LEDC PWM (0 - 100%).
 */
void app_display_set_backlight(uint8_t percent);

/**
 * @brief Provisioning QR callback compatible with app_wifi_register_qr_cb().
 */
void app_display_prov_qr_cb(const char *payload, const char *service_name, const char *pop, const char *transport);

/**
 * @brief Wake display_task via Task Notification to redraw from shared wukong_state_t.
 */
void app_display_notify(void);

/**
 * @brief Notify display of user activity (e.g. button press): wakes backlight and refreshes now.
 */
void app_display_on_user_activity(void);

/**
 * @brief Toggle between Provisioning QR screen and Offline Clock screen on Reset single click.
 *        Active only when NOT connected to ESP RainMaker Cloud (ignored once connected or during OTA).
 */
void app_display_toggle_qr_clock(void);

#ifdef __cplusplus
}
#endif
