// Copyright 2020 Espressif Systems (Shanghai) Co. Ltd.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#ifndef __APP_PRIVATE_H__
#define __APP_PRIVATE_H__

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_log.h"

#define DEFAULT_POWER       true
#define DEFAULT_HUE         0
#define DEFAULT_SATURATION  100
#define DEFAULT_BRIGHTNESS  25

#ifndef WS2812_LED_GPIO
#define WS2812_LED_GPIO             10
#endif
#ifndef WS2812_LED_COUNT
#define WS2812_LED_COUNT            8
#endif
#ifndef TOUCH_BTN_GPIO
#define TOUCH_BTN_GPIO              1
#endif
#ifndef TOUCH_BTN_ACTIVE_LEVEL
#define TOUCH_BTN_ACTIVE_LEVEL      1
#endif
#ifndef RESET_BTN_GPIO
#define RESET_BTN_GPIO              3
#endif
#ifndef RESET_BTN_ACTIVE_LEVEL
#define RESET_BTN_ACTIVE_LEVEL      0
#endif

#ifndef ESP_DIAG_LOGW
#define ESP_DIAG_LOGW(tag, format, ...) \
    esp_log_write(ESP_LOG_WARN, tag, "W (%lu) %s: " format "\n", esp_log_timestamp(), tag, ##__VA_ARGS__)
#endif

#ifndef ESP_DIAG_LOGE
#define ESP_DIAG_LOGE(tag, format, ...) \
    esp_log_write(ESP_LOG_ERROR, tag, "E (%lu) %s: " format "\n", esp_log_timestamp(), tag, ##__VA_ARGS__)
#endif

void app_driver_init(void);
int app_driver_set_state(bool state);
bool app_driver_get_state(void);
uint8_t app_driver_get_brightness(void);
void app_driver_get_rgb(uint8_t *r, uint8_t *g, uint8_t *b);
void app_driver_set_rgb(uint8_t r, uint8_t g, uint8_t b);

esp_err_t app_light_set(uint32_t hue, uint32_t saturation, uint32_t brightness);
esp_err_t app_light_set_power(bool power);
esp_err_t app_light_set_brightness(uint16_t brightness);
esp_err_t app_light_set_hue(uint16_t hue);
esp_err_t app_light_set_saturation(uint16_t saturation);

esp_err_t app_pm_init(void);
esp_err_t app_pm_lock_acquire(void);
esp_err_t app_pm_lock_release(void);
bool app_pm_is_locked(void);
void app_pm_metrics_init(void);

/**
 * @brief Report updated parameter values back to ESP RainMaker Cloud.
 */
void app_rmaker_report_state(bool report_power, bool report_bri,
                             bool report_hue, bool report_sat,
                             bool report_scene, bool report_timer,
                             bool report_night_mode);

/**
 * @brief Query whether RainMaker MQTT and params reporting are initialized and connected.
 */
bool app_rmaker_is_mqtt_ready(void);

/**
 * @brief Register and update custom Wukong variables on ESP Insights Variables tab.
 */
void app_insights_vars_init(void);
void app_insights_vars_sync(bool upd_scene, bool upd_power, bool upd_bri,
                            bool upd_timer, bool upd_night_mode);

#endif /**< __APP_PRIVATE_H__ */
