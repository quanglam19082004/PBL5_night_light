#include <math.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "button_gpio.h"
#include "esp_diagnostics.h"
#include "esp_insights.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "iot_button.h"
#include "led_strip.h"
#include "light_driver.h"
#include <esp_rmaker_utils.h>

#include DEVELOPMENT_BOARD
#include "app_display.h"
#include "app_priv.h"
#include "app_state.h"

#define REBOOT_DELAY                2
#define TAG                         "app_driver"

#define LIGHT_CTRL_TASK_STACK       4096
#define LIGHT_CTRL_TASK_PRIO        5
#define LIGHT_ANIM_PERIOD_MS        40
#define SLEEP_TIMER_FADEOUT_MS      30000LL
#define BREATHING_PERIOD_US         4000000.0f
#define RAINBOW_DEG_PER_SEC         15.0f

#define RESET_WIFI_HOLD_MS          3000
#define RESET_FACTORY_HOLD_MS       8000
#define RESET_INSIGHTS_FLUSH_MS     5000
#define RESET_TASK_STACK            4096

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    const char *name;
} rgb_color_t;

static const rgb_color_t s_color_palette[] = {
    {255, 255, 255, "White"},
    {255, 0,   0,   "Red"},
    {0,   255, 0,   "Green"},
    {0,   0,   255, "Blue"},
    {255, 255, 0,   "Yellow"},
    {0,   255, 255, "Cyan"},
    {255, 0,   255, "Magenta"},
};

#define COLOR_COUNT (sizeof(s_color_palette) / sizeof(s_color_palette[0]))

static int s_color_idx = 0;
static bool s_dim_up = false;
static TickType_t s_last_dim_tick = 0;
static bool s_off_error_logged = false;
static volatile bool s_reset_wifi_armed = false;
static volatile bool s_reset_in_progress = false;

/* ============================================================================
 * Color Space & WS2812 Gamma Helpers (called only inside light_ctrl_task)
 * ============================================================================ */
static void hsv_to_rgb(uint16_t h, uint8_t s, uint8_t v, uint8_t *r, uint8_t *g, uint8_t *b)
{
    h %= 360;
    if (s > 100) s = 100;
    if (v > 100) v = 100;

    uint32_t rgb_max = (uint32_t)v * 255U / 100U;
    uint32_t rgb_min = rgb_max * (100U - s) / 100U;

    uint32_t i = h / 60U;
    uint32_t diff = h % 60U;
    uint32_t rgb_adj = (rgb_max - rgb_min) * diff / 60U;

    switch (i) {
        case 0:
            *r = (uint8_t)rgb_max;
            *g = (uint8_t)(rgb_min + rgb_adj);
            *b = (uint8_t)rgb_min;
            break;
        case 1:
            *r = (uint8_t)(rgb_max - rgb_adj);
            *g = (uint8_t)rgb_max;
            *b = (uint8_t)rgb_min;
            break;
        case 2:
            *r = (uint8_t)rgb_min;
            *g = (uint8_t)rgb_max;
            *b = (uint8_t)(rgb_min + rgb_adj);
            break;
        case 3:
            *r = (uint8_t)rgb_min;
            *g = (uint8_t)(rgb_max - rgb_adj);
            *b = (uint8_t)rgb_max;
            break;
        case 4:
            *r = (uint8_t)(rgb_min + rgb_adj);
            *g = (uint8_t)rgb_min;
            *b = (uint8_t)rgb_max;
            break;
        default:
            *r = (uint8_t)rgb_max;
            *g = (uint8_t)rgb_min;
            *b = (uint8_t)(rgb_max - rgb_adj);
            break;
    }
}

static void rgb_to_hs(uint8_t r, uint8_t g, uint8_t b, uint16_t *out_h, uint8_t *out_s)
{
    uint8_t max_c = r;
    if (g > max_c) max_c = g;
    if (b > max_c) max_c = b;

    uint8_t min_c = r;
    if (g < min_c) min_c = g;
    if (b < min_c) min_c = b;

    uint8_t delta = max_c - min_c;
    if (max_c == 0 || delta == 0) {
        *out_h = 0;
        *out_s = 0;
        return;
    }

    *out_s = (uint8_t)(((uint32_t)delta * 100U) / max_c);

    int32_t hue = 0;
    if (max_c == r) {
        hue = (60 * ((int32_t)g - (int32_t)b)) / delta;
        if (hue < 0) hue += 360;
    } else if (max_c == g) {
        hue = 120 + (60 * ((int32_t)b - (int32_t)r)) / delta;
    } else {
        hue = 240 + (60 * ((int32_t)r - (int32_t)g)) / delta;
    }
    *out_h = (uint16_t)(hue % 360);
}

/* Quadratic gamma curve and single WS2812 output call to avoid RMT conflicts */
static void apply_ws2812_gamma(bool power, uint8_t eff_bri, uint8_t r, uint8_t g, uint8_t b, bool log_tx)
{
    esp_err_t err;
    uint8_t out_r = 0;
    uint8_t out_g = 0;
    uint8_t out_b = 0;

    if (!power || eff_bri == 0) {
        err = light_driver_set_color(0, 0, 0);
    } else {
        uint32_t gamma_scale = (uint32_t)eff_bri * (uint32_t)eff_bri; /* 1..10000 */
        out_r = (uint8_t)(((uint32_t)r * gamma_scale) / 10000U);
        out_g = (uint8_t)(((uint32_t)g * gamma_scale) / 10000U);
        out_b = (uint8_t)(((uint32_t)b * gamma_scale) / 10000U);

        if (r > 0 && out_r == 0) out_r = 1;
        if (g > 0 && out_g == 0) out_g = 1;
        if (b > 0 && out_b == 0) out_b = 1;

        err = light_driver_set_color(out_r, out_g, out_b);
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "WS2812 update failed on GPIO=%d: %s", WS2812_LED_GPIO, esp_err_to_name(err));
    } else if (log_tx) {
        ESP_LOGI(TAG, "WS2812 TX GPIO=%d power=%d bri=%u%% rgb=(%u,%u,%u) err=%s",
                 WS2812_LED_GPIO, power ? 1 : 0, eff_bri, out_r, out_g, out_b, esp_err_to_name(err));
    }
}

static void sync_pm_lock(bool power_on, bool ota_running)
{
    if (power_on || ota_running) {
        app_pm_lock_acquire();
    } else {
        app_pm_lock_release();
    }
}

/* ============================================================================
 * Button 1 (Control Button R13-507, GPIO 1) & Button 2 (Reset, GPIO 3) Callbacks
 * ============================================================================ */
static void ctrl_btn_single_click_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;
    light_cmd_t cmd = {
        .type = LIGHT_CMD_TOGGLE_POWER,
        .src = CMD_SRC_LOCAL,
    };
    app_state_send_cmd(&cmd, 0);
}

static void ctrl_btn_double_click_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;
    light_cmd_t cmd = {
        .type = LIGHT_CMD_NEXT_COLOR_PRESET,
        .src = CMD_SRC_LOCAL,
    };
    app_state_send_cmd(&cmd, 0);
}

static void ctrl_btn_long_press_start_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;
    s_last_dim_tick = 0;
    s_off_error_logged = false;

    light_cmd_t cmd = {
        .type = LIGHT_CMD_USER_ACTIVITY,
        .src = CMD_SRC_LOCAL,
    };
    app_state_send_cmd(&cmd, 0);
}

static void ctrl_btn_long_press_hold_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;
    TickType_t now = xTaskGetTickCount();

    if (!app_driver_get_state()) {
        if (!s_off_error_logged) {
            s_off_error_logged = true;
            ESP_DIAG_LOGE(TAG, "Operation denied: Cannot dim brightness while Light is OFF!");
        }
        return;
    }

    if (now - s_last_dim_tick < pdMS_TO_TICKS(250)) {
        return;
    }
    s_last_dim_tick = now;

    light_cmd_t cmd = {
        .type = LIGHT_CMD_DIM_STEP,
        .src = CMD_SRC_LOCAL,
    };
    app_state_send_cmd(&cmd, 0);
}

static void wifi_reset_task(void *arg)
{
    (void)arg;
    ESP_DIAG_LOGW(TAG, "Wi-Fi reset triggered (3s hold): clearing Wi-Fi credentials");
    esp_rmaker_wifi_reset(0, REBOOT_DELAY);
    vTaskDelete(NULL);
}

static void factory_reset_task(void *arg)
{
    (void)arg;
    ESP_DIAG_LOGE(TAG, "Factory reset triggered");
    esp_err_t ins_err = esp_insights_send_data();
    ESP_LOGW(TAG, "Flushing ESP Insights (err=%s), waiting %d ms before factory reset...",
             esp_err_to_name(ins_err), RESET_INSIGHTS_FLUSH_MS);
    vTaskDelay(pdMS_TO_TICKS(RESET_INSIGHTS_FLUSH_MS));
    esp_rmaker_factory_reset(0, REBOOT_DELAY);
    vTaskDelete(NULL);
}

static void reset_btn_single_click_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;
    if (s_reset_in_progress) {
        return;
    }
    light_cmd_t cmd = {
        .type = LIGHT_CMD_TOGGLE_QR_CLOCK,
        .src = CMD_SRC_LOCAL,
    };
    app_state_send_cmd(&cmd, 0);
}

static void reset_btn_press_down_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;
    if (!s_reset_in_progress) {
        s_reset_wifi_armed = false;
        light_cmd_t cmd = {
            .type = LIGHT_CMD_USER_ACTIVITY,
            .src = CMD_SRC_LOCAL,
        };
        app_state_send_cmd(&cmd, 0);
    }
}

static void reset_btn_long_press_3s_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;
    if (!s_reset_in_progress) {
        s_reset_wifi_armed = true;
        ESP_LOGW(TAG, "Reset button held 3s: release for Wi-Fi Reset, or hold to 8s for Factory Reset");
    }
}

static void reset_btn_long_press_8s_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;
    if (s_reset_in_progress) {
        return;
    }
    s_reset_in_progress = true;
    s_reset_wifi_armed = false;
    if (xTaskCreate(factory_reset_task, "factory_rst", RESET_TASK_STACK, NULL, 5, NULL) != pdPASS) {
        ESP_DIAG_LOGE(TAG, "Factory reset triggered");
        esp_insights_send_data();
        esp_rmaker_factory_reset(5, REBOOT_DELAY);
    }
}

static void reset_btn_press_up_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;
    if (s_reset_wifi_armed && !s_reset_in_progress) {
        s_reset_in_progress = true;
        s_reset_wifi_armed = false;
        if (xTaskCreate(wifi_reset_task, "wifi_rst", RESET_TASK_STACK, NULL, 5, NULL) != pdPASS) {
            ESP_DIAG_LOGW(TAG, "Wi-Fi reset triggered (3s hold)");
            esp_rmaker_wifi_reset(0, REBOOT_DELAY);
        }
    }
}

/* ============================================================================
 * Light Control Task (Queue Consumer, Animations, Sleep Timer, Cloud Sync)
 * ============================================================================ */
static void light_ctrl_task(void *arg)
{
    (void)arg;

    int64_t anim_start_us = esp_timer_get_time();
    int64_t timer_end_us = 0;
    int64_t last_rainbow_ui_us = 0;
    uint32_t last_reported_rem_sec = 0;
    float rainbow_hue = 0.0f;
    int64_t last_anim_step_us = anim_start_us;

    /* Apply initial state to WS2812 and PM lock */
    wukong_state_t *init_st = app_state_lock();
    bool init_pwr = init_st->power;
    bool init_ota = init_st->ota_running;
    uint8_t init_bri = init_st->brightness;
    uint8_t init_r = init_st->r;
    uint8_t init_g = init_st->g;
    uint8_t init_b = init_st->b;
    app_state_unlock();

    if (init_pwr || init_ota) {
        sync_pm_lock(init_pwr, init_ota);
    }
    apply_ws2812_gamma(init_pwr, init_bri, init_r, init_g, init_b, true);
    if (!init_pwr && !init_ota) {
        sync_pm_lock(false, false);
    }
    app_display_notify();

    while (1) {
        wukong_state_t snap;
        app_state_get_snapshot(&snap);

        int64_t now_us = esp_timer_get_time();
        bool anim_active = snap.power && (snap.scene_id == SCENE_BREATHING || snap.scene_id == SCENE_RAINBOW);
        bool fadeout_active = snap.power && (timer_end_us > 0) && ((timer_end_us - now_us) <= SLEEP_TIMER_FADEOUT_MS * 1000LL);

        TickType_t wait_ticks;
        if (anim_active || fadeout_active) {
            wait_ticks = pdMS_TO_TICKS(LIGHT_ANIM_PERIOD_MS);
        } else if (timer_end_us > 0) {
            wait_ticks = pdMS_TO_TICKS(1000);
        } else {
            wait_ticks = portMAX_DELAY;
        }

        light_cmd_t cmd;
        if (xQueueReceive(xLightCmdQueue, &cmd, wait_ticks) == pdTRUE) {
            do {
                bool rep_pwr = false, rep_bri = false, rep_hue = false, rep_sat = false;
                bool rep_scene = false, rep_timer = false, rep_night = false;
                bool need_ws_update = false;
                bool toggle_qr_clock = false;
                bool local_act = (cmd.src == CMD_SRC_LOCAL);

                wukong_state_t *st = app_state_lock();

                switch (cmd.type) {
                    case LIGHT_CMD_SET_POWER: {
                        bool new_pwr = cmd.payload.b_val;
                        if (st->power != new_pwr) {
                            st->power = new_pwr;
                            ESP_DIAG_EVENT(TAG, "%s", new_pwr ? "Light ON" : "Light OFF");
                            if (!new_pwr && timer_end_us > 0) {
                                timer_end_us = 0;
                                st->sleep_timer_min = 0;
                                st->sleep_timer_rem_sec = 0;
                                last_reported_rem_sec = 0;
                                rep_timer = true;
                            }
                            if (new_pwr) {
                                anim_start_us = esp_timer_get_time();
                                last_anim_step_us = anim_start_us;
                            }
                            need_ws_update = true;
                            rep_pwr = true;
                        } else if (cmd.src == CMD_SRC_CLOUD) {
                            rep_pwr = true;
                        }
                        break;
                    }

                    case LIGHT_CMD_TOGGLE_POWER: {
                        st->power = !st->power;
                        ESP_DIAG_EVENT(TAG, "%s", st->power ? "Light ON" : "Light OFF");
                        if (!st->power && timer_end_us > 0) {
                            timer_end_us = 0;
                            st->sleep_timer_min = 0;
                            st->sleep_timer_rem_sec = 0;
                            last_reported_rem_sec = 0;
                            rep_timer = true;
                        }
                        if (st->power) {
                            anim_start_us = esp_timer_get_time();
                            last_anim_step_us = anim_start_us;
                        }
                        need_ws_update = true;
                        rep_pwr = true;
                        break;
                    }

                    case LIGHT_CMD_SET_BRIGHTNESS: {
                        int32_t bri = cmd.payload.i_val;
                        if (bri < 1) bri = 1;
                        if (bri > 100) bri = 100;
                        st->brightness = (uint8_t)bri;
                        ESP_DIAG_EVENT(TAG, "Set Brightness: %d%%", st->brightness);
                        if (st->scene_id != SCENE_MANUAL) {
                            st->scene_id = SCENE_MANUAL;
                            strlcpy(st->scene, app_state_scene_to_str(SCENE_MANUAL), sizeof(st->scene));
                            rep_scene = true;
                        }
                        need_ws_update = true;
                        rep_bri = true;
                        break;
                    }

                    case LIGHT_CMD_DIM_STEP: {
                        if (!st->power) {
                            break;
                        }
                        if (s_dim_up) {
                            if (st->brightness + 10 >= 100) {
                                st->brightness = 100;
                                s_dim_up = false;
                                ESP_DIAG_LOGW(TAG, "Brightness max limit reached (100%%). Reversing direction.");
                            } else {
                                st->brightness += 10;
                            }
                        } else {
                            if (st->brightness <= 15) {
                                st->brightness = 10;
                                s_dim_up = true;
                                ESP_DIAG_LOGW(TAG, "Brightness min limit reached (10%%). Reversing direction.");
                            } else {
                                st->brightness -= 10;
                            }
                        }
                        ESP_DIAG_EVENT(TAG, "Long Press Hold -> Dimming Brightness: %d%%", st->brightness);
                        if (st->scene_id != SCENE_MANUAL) {
                            st->scene_id = SCENE_MANUAL;
                            strlcpy(st->scene, app_state_scene_to_str(SCENE_MANUAL), sizeof(st->scene));
                            rep_scene = true;
                        }
                        need_ws_update = true;
                        rep_bri = true;
                        break;
                    }

                    case LIGHT_CMD_SET_HUE: {
                        int32_t h = cmd.payload.i_val;
                        if (h < 0) h = 0;
                        if (h > 360) {
                            ESP_DIAG_LOGW(TAG, "Invalid Hue value received (%ld). Capping to 360.", (long)h);
                            h = 360;
                        }
                        st->hue = (uint16_t)h;
                        hsv_to_rgb(st->hue, st->saturation, 100, &st->r, &st->g, &st->b);
                        ESP_DIAG_EVENT(TAG, "Set Hue: %u -> RGB(%u, %u, %u)",
                                       st->hue, st->r, st->g, st->b);
                        if (st->scene_id != SCENE_MANUAL) {
                            st->scene_id = SCENE_MANUAL;
                            strlcpy(st->scene, app_state_scene_to_str(SCENE_MANUAL), sizeof(st->scene));
                            rep_scene = true;
                        }
                        need_ws_update = true;
                        rep_hue = true;
                        break;
                    }

                    case LIGHT_CMD_SET_SATURATION: {
                        int32_t sat = cmd.payload.i_val;
                        if (sat < 0) sat = 0;
                        if (sat > 100) sat = 100;
                        st->saturation = (uint8_t)sat;
                        hsv_to_rgb(st->hue, st->saturation, 100, &st->r, &st->g, &st->b);
                        ESP_DIAG_EVENT(TAG, "Set Saturation: %u%% -> RGB(%u, %u, %u)",
                                       st->saturation, st->r, st->g, st->b);
                        if (st->scene_id != SCENE_MANUAL) {
                            st->scene_id = SCENE_MANUAL;
                            strlcpy(st->scene, app_state_scene_to_str(SCENE_MANUAL), sizeof(st->scene));
                            rep_scene = true;
                        }
                        need_ws_update = true;
                        rep_sat = true;
                        break;
                    }

                    case LIGHT_CMD_SET_RGB: {
                        st->r = cmd.payload.rgb.r;
                        st->g = cmd.payload.rgb.g;
                        st->b = cmd.payload.rgb.b;
                        rgb_to_hs(st->r, st->g, st->b, &st->hue, &st->saturation);
                        ESP_DIAG_EVENT(TAG, "Set RGB: (%u, %u, %u)", st->r, st->g, st->b);
                        if (st->scene_id != SCENE_MANUAL) {
                            st->scene_id = SCENE_MANUAL;
                            strlcpy(st->scene, app_state_scene_to_str(SCENE_MANUAL), sizeof(st->scene));
                            rep_scene = true;
                        }
                        need_ws_update = true;
                        rep_hue = true;
                        rep_sat = true;
                        break;
                    }

                    case LIGHT_CMD_NEXT_COLOR_PRESET: {
                        if (!st->power) {
                            st->power = true;
                            rep_pwr = true;
                        }
                        s_color_idx = (s_color_idx + 1) % COLOR_COUNT;
                        st->r = s_color_palette[s_color_idx].r;
                        st->g = s_color_palette[s_color_idx].g;
                        st->b = s_color_palette[s_color_idx].b;
                        rgb_to_hs(st->r, st->g, st->b, &st->hue, &st->saturation);
                        ESP_DIAG_EVENT(TAG, "Double Click -> Change color to: %s", s_color_palette[s_color_idx].name);
                        if (st->scene_id != SCENE_MANUAL) {
                            st->scene_id = SCENE_MANUAL;
                            strlcpy(st->scene, app_state_scene_to_str(SCENE_MANUAL), sizeof(st->scene));
                            rep_scene = true;
                        }
                        need_ws_update = true;
                        rep_hue = true;
                        rep_sat = true;
                        break;
                    }

                    case LIGHT_CMD_SET_SCENE: {
                        wukong_scene_t new_scene;
                        if (!app_state_scene_from_str(cmd.payload.str_val, &new_scene)) {
                            ESP_DIAG_LOGW(TAG, "Invalid Scene requested: '%s'", cmd.payload.str_val);
                            break;
                        }
                        st->scene_id = new_scene;
                        strlcpy(st->scene, app_state_scene_to_str(new_scene), sizeof(st->scene));
                        ESP_DIAG_EVENT(TAG, "Scene changed to: %s", st->scene);

                        switch (new_scene) {
                            case SCENE_MANUAL:
                                break;
                            case SCENE_WARM_SLEEP:
                                if (!st->power) { st->power = true; rep_pwr = true; }
                                st->r = 255;
                                st->g = 140;
                                st->b = 40;
                                st->brightness = 35;
                                rgb_to_hs(st->r, st->g, st->b, &st->hue, &st->saturation);
                                rep_bri = true;
                                rep_hue = true;
                                rep_sat = true;
                                break;
                            case SCENE_READING:
                                if (!st->power) { st->power = true; rep_pwr = true; }
                                st->r = 255;
                                st->g = 225;
                                st->b = 180;
                                st->brightness = 85;
                                rgb_to_hs(st->r, st->g, st->b, &st->hue, &st->saturation);
                                rep_bri = true;
                                rep_hue = true;
                                rep_sat = true;
                                break;
                            case SCENE_BREATHING:
                                if (!st->power) { st->power = true; rep_pwr = true; }
                                anim_start_us = esp_timer_get_time();
                                break;
                            case SCENE_RAINBOW:
                                if (!st->power) { st->power = true; rep_pwr = true; }
                                rainbow_hue = (float)st->hue;
                                last_anim_step_us = esp_timer_get_time();
                                st->saturation = 90;
                                rep_sat = true;
                                break;
                        }
                        need_ws_update = true;
                        rep_scene = true;
                        break;
                    }

                    case LIGHT_CMD_SET_SLEEP_TIMER: {
                        int32_t mins = cmd.payload.i_val;
                        if (mins < 0 || mins > 120) {
                            ESP_DIAG_LOGW(TAG, "Sleep Timer out of range (%ld), clamping to 0..120", (long)mins);
                            if (mins < 0) mins = 0;
                            if (mins > 120) mins = 120;
                            rep_timer = true;
                        }
                        st->sleep_timer_min = (uint16_t)mins;
                        if (mins == 0) {
                            timer_end_us = 0;
                            st->sleep_timer_rem_sec = 0;
                            last_reported_rem_sec = 0;
                            ESP_DIAG_EVENT(TAG, "Sleep Timer cancelled");
                        } else {
                            int64_t t_now = esp_timer_get_time();
                            timer_end_us = t_now + (int64_t)mins * 60LL * 1000000LL;
                            st->sleep_timer_rem_sec = (uint32_t)mins * 60U;
                            last_reported_rem_sec = st->sleep_timer_rem_sec;
                            ESP_DIAG_EVENT(TAG, "Sleep Timer set to %ld min", (long)mins);
                        }
                        need_ws_update = true;
                        rep_timer = true;
                        break;
                    }

                    case LIGHT_CMD_SET_NIGHT_MODE: {
                        bool nm = cmd.payload.b_val;
                        if (st->night_mode != nm) {
                            st->night_mode = nm;
                            ESP_DIAG_EVENT(TAG, "Screen Night Mode %s", nm ? "ON" : "OFF");
                        }
                        rep_night = true;
                        break;
                    }

                    case LIGHT_CMD_USER_ACTIVITY:
                        break;

                    case LIGHT_CMD_TOGGLE_QR_CLOCK:
                        toggle_qr_clock = true;
                        break;
                }

                bool cur_power = st->power;
                bool cur_ota = st->ota_running;
                uint8_t cur_bri = st->brightness;
                uint8_t cur_r = st->r;
                uint8_t cur_g = st->g;
                uint8_t cur_b = st->b;
                app_state_unlock();

                if (cur_power || cur_ota) {
                    sync_pm_lock(cur_power, cur_ota);
                }

                if (need_ws_update) {
                    apply_ws2812_gamma(cur_power, cur_bri, cur_r, cur_g, cur_b, true);
                }

                if (!cur_power && !cur_ota) {
                    sync_pm_lock(false, false);
                }

                if (rep_pwr || rep_bri || rep_hue || rep_sat || rep_scene || rep_timer || rep_night) {
                    app_rmaker_report_state(rep_pwr, rep_bri, rep_hue, rep_sat, rep_scene, rep_timer, rep_night);
                }
                if (rep_scene || rep_pwr || rep_bri || rep_timer || rep_night) {
                    app_insights_vars_sync(rep_scene, rep_pwr, rep_bri, rep_timer, rep_night);
                }

                if (toggle_qr_clock) {
                    app_display_toggle_qr_clock();
                } else if (local_act) {
                    app_display_on_user_activity();
                } else {
                    app_display_notify();
                }
            } while (xQueueReceive(xLightCmdQueue, &cmd, 0) == pdTRUE);
        }

        /* Periodic processing: Sleep Timer countdown, fade-out & non-blocking animations */
        now_us = esp_timer_get_time();
        wukong_state_t *st = app_state_lock();
        bool pwr = st->power;
        uint8_t base_bri = st->brightness;
        wukong_scene_t scene_id = st->scene_id;
        bool timer_expired = false;
        bool notify_disp = false;
        uint8_t eff_bri = base_bri;
        bool update_ws = false;

        if (timer_end_us > 0) {
            if (!pwr) {
                timer_end_us = 0;
                st->sleep_timer_min = 0;
                st->sleep_timer_rem_sec = 0;
                last_reported_rem_sec = 0;
            } else {
                int64_t rem_us = timer_end_us - now_us;
                if (rem_us <= 0) {
                    timer_end_us = 0;
                    st->power = false;
                    st->sleep_timer_min = 0;
                    st->sleep_timer_rem_sec = 0;
                    last_reported_rem_sec = 0;
                    pwr = false;
                    eff_bri = 0;
                    timer_expired = true;
                    update_ws = true;
                } else {
                    uint32_t rem_sec = (uint32_t)((rem_us + 999999LL) / 1000000LL);
                    st->sleep_timer_rem_sec = rem_sec;
                    if (rem_sec != last_reported_rem_sec) {
                        last_reported_rem_sec = rem_sec;
                        notify_disp = true;
                    }
                    int64_t rem_ms = rem_us / 1000LL;
                    if (rem_ms <= SLEEP_TIMER_FADEOUT_MS) {
                        eff_bri = (uint8_t)(((int64_t)base_bri * rem_ms) / SLEEP_TIMER_FADEOUT_MS);
                        update_ws = true;
                    }
                }
            }
        }

        if (pwr && !timer_expired) {
            if (scene_id == SCENE_BREATHING) {
                float phase = fmodf((float)(now_us - anim_start_us), BREATHING_PERIOD_US) / BREATHING_PERIOD_US;
                float s_val = 0.5f * (1.0f - cosf(2.0f * (float)M_PI * phase)); /* 0.0 -> 1.0 -> 0.0 */
                float factor = 0.15f + 0.85f * s_val;
                uint8_t breath_bri = (uint8_t)lroundf((float)eff_bri * factor);
                if (eff_bri > 0 && breath_bri < 2) {
                    breath_bri = 2;
                }
                eff_bri = breath_bri;
                update_ws = true;
            } else if (scene_id == SCENE_RAINBOW) {
                float dt_s = (float)(now_us - last_anim_step_us) / 1000000.0f;
                last_anim_step_us = now_us;
                if (dt_s > 0.0f && dt_s < 1.0f) {
                    rainbow_hue = fmodf(rainbow_hue + RAINBOW_DEG_PER_SEC * dt_s, 360.0f);
                }
                st->hue = (uint16_t)rainbow_hue;
                st->saturation = 90;
                hsv_to_rgb(st->hue, st->saturation, 100, &st->r, &st->g, &st->b);
                update_ws = true;
                if (now_us - last_rainbow_ui_us >= 500000LL) {
                    last_rainbow_ui_us = now_us;
                    notify_disp = true;
                }
            }
        }

        bool cur_ota = st->ota_running;
        uint8_t out_r = st->r;
        uint8_t out_g = st->g;
        uint8_t out_b = st->b;
        app_state_unlock();

        if (timer_expired) {
            apply_ws2812_gamma(false, 0, out_r, out_g, out_b, true);
            sync_pm_lock(false, cur_ota);
            ESP_DIAG_EVENT(TAG, "Sleep Timer finished -> Light OFF");
            app_rmaker_report_state(true, false, false, false, false, true, false);
            app_insights_vars_sync(false, true, false, true, false);
            app_display_notify();
        } else {
            if (update_ws) {
                apply_ws2812_gamma(pwr, eff_bri, out_r, out_g, out_b, false);
            }
            if (notify_disp) {
                app_display_notify();
            }
        }
    }
}

/* ============================================================================
 * Public Driver Init & Compatibility Wrappers
 * ============================================================================ */
void app_driver_init(void)
{
    app_state_init();

    /* Button 1: Physical Control Button R13-507 (GPIO 1, Active LOW, internal pull-up, Power Save) */
    const button_config_t ctrl_btn_cfg = {
        .long_press_time = 1000,
        .short_press_time = 200,
    };
    const button_gpio_config_t ctrl_gpio_cfg = {
        .gpio_num = CTRL_BTN_GPIO,
        .active_level = CTRL_BTN_ACTIVE_LEVEL,
        .enable_power_save = true,
        .disable_pull = false,
    };
    button_handle_t ctrl_btn = NULL;
    ESP_ERROR_CHECK(iot_button_new_gpio_device(&ctrl_btn_cfg, &ctrl_gpio_cfg, &ctrl_btn));
    ESP_ERROR_CHECK(iot_button_register_cb(ctrl_btn, BUTTON_SINGLE_CLICK, NULL, ctrl_btn_single_click_cb, NULL));
    ESP_ERROR_CHECK(iot_button_register_cb(ctrl_btn, BUTTON_DOUBLE_CLICK, NULL, ctrl_btn_double_click_cb, NULL));
    ESP_ERROR_CHECK(iot_button_register_cb(ctrl_btn, BUTTON_LONG_PRESS_START, NULL, ctrl_btn_long_press_start_cb, NULL));
    ESP_ERROR_CHECK(iot_button_register_cb(ctrl_btn, BUTTON_LONG_PRESS_HOLD, NULL, ctrl_btn_long_press_hold_cb, NULL));
    ESP_LOGI(TAG, "Control Button init on GPIO=%d (Active LOW, pull-up, Power Save)", CTRL_BTN_GPIO);

    /* Button 2: Physical Reset Button (GPIO 3, Active LOW, internal pull-up, Power Save) */
    const button_config_t reset_btn_cfg = {
        .long_press_time = RESET_WIFI_HOLD_MS,
        .short_press_time = 180,
    };
    const button_gpio_config_t reset_gpio_cfg = {
        .gpio_num = RESET_BTN_GPIO,
        .active_level = RESET_BTN_ACTIVE_LEVEL,
        .enable_power_save = true,
        .disable_pull = false,
    };
    button_handle_t reset_btn = NULL;
    ESP_ERROR_CHECK(iot_button_new_gpio_device(&reset_btn_cfg, &reset_gpio_cfg, &reset_btn));
    button_event_args_t reset_3s_args = { .long_press.press_time = RESET_WIFI_HOLD_MS };
    button_event_args_t reset_8s_args = { .long_press.press_time = RESET_FACTORY_HOLD_MS };
    ESP_ERROR_CHECK(iot_button_register_cb(reset_btn, BUTTON_SINGLE_CLICK, NULL, reset_btn_single_click_cb, NULL));
    ESP_ERROR_CHECK(iot_button_register_cb(reset_btn, BUTTON_PRESS_DOWN, NULL, reset_btn_press_down_cb, NULL));
    ESP_ERROR_CHECK(iot_button_register_cb(reset_btn, BUTTON_LONG_PRESS_START, &reset_3s_args, reset_btn_long_press_3s_cb, NULL));
    ESP_ERROR_CHECK(iot_button_register_cb(reset_btn, BUTTON_LONG_PRESS_START, &reset_8s_args, reset_btn_long_press_8s_cb, NULL));
    ESP_ERROR_CHECK(iot_button_register_cb(reset_btn, BUTTON_PRESS_UP, NULL, reset_btn_press_up_cb, NULL));
    ESP_LOGI(TAG, "Reset Button init on GPIO=%d (Active LOW, pull-up, Power Save: 1x QR/Clock, 3s Wi-Fi, 8s Factory)",
             RESET_BTN_GPIO);

    ESP_ERROR_CHECK(esp_sleep_enable_gpio_wakeup());

    light_driver_config_t driver_config = {
        .gpio_pin = WS2812_LED_GPIO,
        .max_leds = WS2812_LED_COUNT,
    };
    esp_err_t ws_err = light_driver_init(&driver_config);
    ESP_LOGI(TAG, "WS2812 init on GPIO=%d, led_num=%d, err=%s",
             WS2812_LED_GPIO, WS2812_LED_COUNT, esp_err_to_name(ws_err));
    ESP_ERROR_CHECK(ws_err);

    /* Boot self-test BEFORE app_display_init(): 300ms blue at 20% brightness */
    ESP_ERROR_CHECK(light_driver_set_state(true));
    ESP_ERROR_CHECK(light_driver_set_brightness(100));
    ws_err = light_driver_set_color(0, 0, 51);
    ESP_LOGI(TAG, "WS2812 boot self-test (GPIO=%d, Blue 20%%, 300ms) before display init: err=%s",
             WS2812_LED_GPIO, esp_err_to_name(ws_err));
    vTaskDelay(pdMS_TO_TICKS(300));
    (void)light_driver_set_color(0, 0, 0);
    vTaskDelay(pdMS_TO_TICKS(100));

    xTaskCreate(light_ctrl_task, "light_ctrl_task", LIGHT_CTRL_TASK_STACK, NULL,
                LIGHT_CTRL_TASK_PRIO, NULL);
}

int app_driver_set_state(bool state)
{
    light_cmd_t cmd = {
        .type = LIGHT_CMD_SET_POWER,
        .src = CMD_SRC_LOCAL,
        .payload.b_val = state,
    };
    app_state_send_cmd(&cmd, pdMS_TO_TICKS(50));
    return ESP_OK;
}

bool app_driver_get_state(void)
{
    wukong_state_t st;
    app_state_get_snapshot(&st);
    return st.power;
}

uint8_t app_driver_get_brightness(void)
{
    wukong_state_t st;
    app_state_get_snapshot(&st);
    return st.brightness;
}

void app_driver_get_rgb(uint8_t *r, uint8_t *g, uint8_t *b)
{
    wukong_state_t st;
    app_state_get_snapshot(&st);
    if (r) *r = st.r;
    if (g) *g = st.g;
    if (b) *b = st.b;
}

void app_driver_set_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    light_cmd_t cmd = {
        .type = LIGHT_CMD_SET_RGB,
        .src = CMD_SRC_LOCAL,
        .payload.rgb = { .r = r, .g = g, .b = b },
    };
    app_state_send_cmd(&cmd, pdMS_TO_TICKS(50));
}

esp_err_t app_light_set_power(bool power)
{
    light_cmd_t cmd = {
        .type = LIGHT_CMD_SET_POWER,
        .src = CMD_SRC_CLOUD,
        .payload.b_val = power,
    };
    return app_state_send_cmd(&cmd, pdMS_TO_TICKS(50));
}

esp_err_t app_light_set_brightness(uint16_t brightness)
{
    light_cmd_t cmd = {
        .type = LIGHT_CMD_SET_BRIGHTNESS,
        .src = CMD_SRC_CLOUD,
        .payload.i_val = (int32_t)brightness,
    };
    return app_state_send_cmd(&cmd, pdMS_TO_TICKS(50));
}

esp_err_t app_light_set_hue(uint16_t hue)
{
    light_cmd_t cmd = {
        .type = LIGHT_CMD_SET_HUE,
        .src = CMD_SRC_CLOUD,
        .payload.i_val = (int32_t)hue,
    };
    return app_state_send_cmd(&cmd, pdMS_TO_TICKS(50));
}

esp_err_t app_light_set_saturation(uint16_t saturation)
{
    light_cmd_t cmd = {
        .type = LIGHT_CMD_SET_SATURATION,
        .src = CMD_SRC_CLOUD,
        .payload.i_val = (int32_t)saturation,
    };
    return app_state_send_cmd(&cmd, pdMS_TO_TICKS(50));
}

esp_err_t app_light_set(uint32_t hue, uint32_t saturation, uint32_t brightness)
{
    app_light_set_hue((uint16_t)hue);
    app_light_set_saturation((uint16_t)saturation);
    return app_light_set_brightness((uint16_t)brightness);
}
