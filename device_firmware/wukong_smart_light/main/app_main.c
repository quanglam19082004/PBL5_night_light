/* ESP32-C3 Wukong Smart Light
   ESP-IDF v6.1 + ESP RainMaker + OTA + Light Sleep + ESP Insights + ST7789
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "nvs_flash.h"

#include "lwip/sockets.h"
#include "lwip/err.h"
#include "lwip/sys.h"

#include "esp_rmaker_core.h"
#include "esp_rmaker_standard_params.h"
#include "esp_rmaker_standard_types.h"
#include "esp_rmaker_standard_devices.h"
#include "esp_rmaker_ota.h"
#include "esp_rmaker_schedule.h"
#include "esp_rmaker_time_sync.h"
#include <esp_diagnostics.h>

#include "app_wifi.h"
#include "app_storage.h"
#include "app_priv.h"
#include "app_insights.h"
#include "app_display.h"
#include "app_state.h"

static const char *TAG = "wukong_light";

esp_rmaker_device_t *light_device = NULL;

static esp_rmaker_param_t *s_param_power = NULL;
static esp_rmaker_param_t *s_param_bri = NULL;
static esp_rmaker_param_t *s_param_hue = NULL;
static esp_rmaker_param_t *s_param_sat = NULL;
static esp_rmaker_param_t *s_param_scene = NULL;
static esp_rmaker_param_t *s_param_timer = NULL;
static esp_rmaker_param_t *s_param_night_mode = NULL;
static volatile bool s_rmaker_started = false;
static char s_sntp_server[] = "time.google.com";

extern const char ota_server_cert[] asm("_binary_server_crt_start");

static void wukong_sntp_sync_cb(struct timeval *tv)
{
    (void)tv;
    wukong_state_t *st = app_state_lock();
    st->time_synced = true;
    app_state_unlock();

    time_t now = 0;
    struct tm timeinfo = {0};
    time(&now);
    localtime_r(&now, &timeinfo);
    ESP_LOGI(TAG, "SNTP time synced: %04d-%02d-%02d %02d:%02d:%02d",
             timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
             timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);

    app_display_notify();
}

static void ip_got_event_handler(void *arg, esp_event_base_t event_base,
                                 int32_t event_id, void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_id;
    (void)event_data;
    if (esp_sntp_enabled()) {
        esp_sntp_restart();
        ESP_LOGI(TAG, "Got IP -> triggered esp_sntp_restart() for immediate NTP sync");
    }
}

static void rmaker_local_ctrl_event_handler(void *arg, esp_event_base_t event_base,
                                            int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base != RMAKER_EVENT) {
        return;
    }
    switch (event_id) {
        case RMAKER_EVENT_LOCAL_CTRL_STARTED: {
            const char *serv_name = (const char *)event_data;
            ESP_LOGI(TAG, "RainMaker Local Control started (mDNS: %s)", serv_name ? serv_name : "unknown");
            ESP_DIAG_EVENT(TAG, "Local Control enabled: %s", serv_name ? serv_name : "unknown");
            break;
        }
        case RMAKER_EVENT_LOCAL_CTRL_STOPPED:
            ESP_DIAG_LOGE(TAG, "Local Control stopped");
            break;
        case RMAKER_EVENT_STARTED:
#ifdef CONFIG_ESP_RMAKER_LOCAL_CTRL_FEATURE_ENABLE
            if (!esp_rmaker_local_ctrl_service_started()) {
                ESP_DIAG_LOGE(TAG, "Local Control failed to start");
            }
#endif
            break;
        default:
            break;
    }
}

void app_rmaker_report_state(bool report_power, bool report_bri,
                             bool report_hue, bool report_sat,
                             bool report_scene, bool report_timer,
                             bool report_night_mode)
{
    if (!s_rmaker_started) {
        return;
    }

    wukong_state_t st;
    app_state_get_snapshot(&st);

    bool any_updated = false;
    if (report_power && s_param_power) {
        esp_rmaker_param_update(s_param_power, esp_rmaker_bool(st.power));
        any_updated = true;
    }
    if (report_bri && s_param_bri) {
        esp_rmaker_param_update(s_param_bri, esp_rmaker_int(st.brightness));
        any_updated = true;
    }
    if (report_hue && s_param_hue) {
        esp_rmaker_param_update(s_param_hue, esp_rmaker_int(st.hue));
        any_updated = true;
    }
    if (report_sat && s_param_sat) {
        esp_rmaker_param_update(s_param_sat, esp_rmaker_int(st.saturation));
        any_updated = true;
    }
    if (report_scene && s_param_scene) {
        esp_rmaker_param_update(s_param_scene, esp_rmaker_str(st.scene));
        any_updated = true;
    }
    if (report_timer && s_param_timer) {
        esp_rmaker_param_update(s_param_timer, esp_rmaker_int(st.sleep_timer_min));
        any_updated = true;
    }
    if (report_night_mode && s_param_night_mode) {
        esp_rmaker_param_update(s_param_night_mode, esp_rmaker_bool(st.night_mode));
        any_updated = true;
    }

    if (any_updated) {
        esp_rmaker_report_updated_params();
    }
}

/* Callback to handle commands received from the RainMaker cloud:
 * Validates input, enqueues light_cmd_t into xLightCmdQueue, and returns immediately.
 */
static esp_err_t write_cb(const esp_rmaker_device_t *device, const esp_rmaker_param_t *param,
            const esp_rmaker_param_val_t val, void *priv_data, esp_rmaker_write_ctx_t *ctx)
{
    (void)priv_data;
    if (ctx) {
        ESP_LOGI(TAG, "Received write request via : %s", esp_rmaker_device_cb_src_to_str(ctx->src));
    }
    const char *device_name = esp_rmaker_device_get_name(device);
    const char *param_name = esp_rmaker_param_get_name(param);

    light_cmd_t cmd = {
        .src = CMD_SRC_CLOUD,
    };

    if (strcmp(param_name, ESP_RMAKER_DEF_POWER_NAME) == 0) {
        ESP_LOGI(TAG, "Received value = %s for %s - %s",
                val.val.b ? "true" : "false", device_name, param_name);
        cmd.type = LIGHT_CMD_SET_POWER;
        cmd.payload.b_val = val.val.b;
    } else if (strcmp(param_name, ESP_RMAKER_DEF_BRIGHTNESS_NAME) == 0) {
        ESP_LOGI(TAG, "Received value = %d for %s - %s",
                val.val.i, device_name, param_name);
        cmd.type = LIGHT_CMD_SET_BRIGHTNESS;
        cmd.payload.i_val = val.val.i;
    } else if (strcmp(param_name, ESP_RMAKER_DEF_HUE_NAME) == 0) {
        ESP_LOGI(TAG, "Received value = %d for %s - %s",
                val.val.i, device_name, param_name);
        cmd.type = LIGHT_CMD_SET_HUE;
        cmd.payload.i_val = val.val.i;
    } else if (strcmp(param_name, ESP_RMAKER_DEF_SATURATION_NAME) == 0) {
        ESP_LOGI(TAG, "Received value = %d for %s - %s",
                val.val.i, device_name, param_name);
        cmd.type = LIGHT_CMD_SET_SATURATION;
        cmd.payload.i_val = val.val.i;
    } else if (strcmp(param_name, "Scene") == 0) {
        wukong_scene_t sc;
        if (!val.val.s || !app_state_scene_from_str(val.val.s, &sc)) {
            ESP_DIAG_LOGW(TAG, "Invalid Scene received: %s", val.val.s ? val.val.s : "NULL");
            return ESP_OK;
        }
        ESP_LOGI(TAG, "Received value = %s for %s - %s", val.val.s, device_name, param_name);
        cmd.type = LIGHT_CMD_SET_SCENE;
        strlcpy(cmd.payload.str_val, val.val.s, sizeof(cmd.payload.str_val));
    } else if (strcmp(param_name, "Sleep Timer") == 0) {
        int32_t mins = val.val.i;
        if (mins < 0 || mins > 120) {
            ESP_DIAG_LOGW(TAG, "Sleep Timer out of range (%ld). Clamping to 0..120.", (long)mins);
            if (mins < 0) mins = 0;
            if (mins > 120) mins = 120;
        } else {
            ESP_LOGI(TAG, "Received value = %ld for %s - %s", (long)mins, device_name, param_name);
        }
        cmd.type = LIGHT_CMD_SET_SLEEP_TIMER;
        cmd.payload.i_val = mins;
    } else if (strcmp(param_name, "Screen Night Mode") == 0) {
        ESP_LOGI(TAG, "Received value = %s for %s - %s",
                val.val.b ? "true" : "false", device_name, param_name);
        cmd.type = LIGHT_CMD_SET_NIGHT_MODE;
        cmd.payload.b_val = val.val.b;
    } else {
        return ESP_OK;
    }

    if (app_state_send_cmd(&cmd, 0) != ESP_OK) {
        ESP_DIAG_LOGW(TAG, "xLightCmdQueue full, dropped command for %s", param_name);
    }
    return ESP_OK;
}

static void pm_delayed_start_task(void *arg)
{
    (void)arg;
    /* Cho CPU thức đủ 2 phút để xử lý xong Bluetooth, Wi-Fi và Insights */
    vTaskDelay(pdMS_TO_TICKS(120000));

    ESP_LOGI(TAG, "Starting Power Management...");
    app_pm_init();

    vTaskDelete(NULL);
}

void app_main(void)
{
    int i = 0;
    esp_err_t err = ESP_OK;
    ESP_LOGI(TAG, "Wukong Smart Light starting...");

    /* 1. NVS Flash initialization */
    ESP_LOGI(TAG, "NVS Flash initialization");
    app_storage_init();

    /* 2. FreeRTOS shared state, mutex, queue & event group */
    ESP_ERROR_CHECK(app_state_init());

    /* 3. Application driver initialization (WS2812, Touch/Reset buttons & light_ctrl_task) */
    ESP_LOGI(TAG, "Application driver initialization");
    app_driver_init();

    /* 4. Initialize Wi-Fi before esp_rmaker_init() */
    app_wifi_init();

    /* 5. Initialize ST7789 TFT display & register provisioning QR callback */
    ESP_LOGI(TAG, "Display initialization");
    if (app_display_init() == ESP_OK) {
        app_wifi_register_qr_cb(app_display_prov_qr_cb);
        app_display_notify();
    }

    /* 5b. Register IP_EVENT_STA_GOT_IP & Local Control RMAKER_EVENT handlers BEFORE RainMaker services init */
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &ip_got_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(RMAKER_EVENT, ESP_EVENT_ANY_ID, &rmaker_local_ctrl_event_handler, NULL));

    esp_rmaker_time_config_t time_cfg = {
        .sntp_server_name = s_sntp_server,
        .sync_time_cb = wukong_sntp_sync_cb,
    };
    ESP_ERROR_CHECK(esp_rmaker_time_sync_init(&time_cfg));
#if CONFIG_LWIP_SNTP_MAX_SERVERS > 1
    esp_sntp_setservername(1, "pool.ntp.org");
#endif
    setenv("TZ", "<+07>-7", 1);
    tzset();

    /* 6. Initialize the ESP RainMaker Agent */
    esp_rmaker_config_t rainmaker_cfg = {
        .enable_time_sync = true,
    };
    esp_rmaker_node_t *node = esp_rmaker_node_init(&rainmaker_cfg, "Wukong Light", "Lightbulb");
    if (!node) {
        ESP_LOGE(TAG, "Could not initialise node. Aborting!!!");
        vTaskDelay(pdMS_TO_TICKS(5000));
        abort();
    }

    /* Create Wukong Light device and register exact Android App parameters */
    light_device = esp_rmaker_lightbulb_device_create("Wukong Light", NULL, DEFAULT_POWER);
    esp_rmaker_device_add_cb(light_device, write_cb, NULL);

    s_param_power = esp_rmaker_device_get_param_by_name(light_device, ESP_RMAKER_DEF_POWER_NAME);

    s_param_bri = esp_rmaker_brightness_param_create(ESP_RMAKER_DEF_BRIGHTNESS_NAME, DEFAULT_BRIGHTNESS);
    esp_rmaker_device_add_param(light_device, s_param_bri);

    s_param_hue = esp_rmaker_hue_param_create(ESP_RMAKER_DEF_HUE_NAME, DEFAULT_HUE);
    esp_rmaker_device_add_param(light_device, s_param_hue);

    s_param_sat = esp_rmaker_saturation_param_create(ESP_RMAKER_DEF_SATURATION_NAME, DEFAULT_SATURATION);
    esp_rmaker_device_add_param(light_device, s_param_sat);

    static const char *s_scene_list[] = {"Manual", "Warm Sleep", "Breathing", "Rainbow", "Reading"};
    s_param_scene = esp_rmaker_param_create("Scene", NULL, esp_rmaker_str("Manual"),
            PROP_FLAG_READ | PROP_FLAG_WRITE | PROP_FLAG_PERSIST);
    if (s_param_scene) {
        esp_rmaker_param_add_ui_type(s_param_scene, ESP_RMAKER_UI_DROPDOWN);
        esp_rmaker_param_add_valid_str_list(s_param_scene, s_scene_list,
                                            sizeof(s_scene_list) / sizeof(s_scene_list[0]));
        esp_rmaker_device_add_param(light_device, s_param_scene);
    }

    s_param_timer = esp_rmaker_param_create("Sleep Timer", NULL, esp_rmaker_int(0),
            PROP_FLAG_READ | PROP_FLAG_WRITE);
    if (s_param_timer) {
        esp_rmaker_param_add_ui_type(s_param_timer, ESP_RMAKER_UI_SLIDER);
        esp_rmaker_param_add_bounds(s_param_timer, esp_rmaker_int(0), esp_rmaker_int(120), esp_rmaker_int(5));
        esp_rmaker_device_add_param(light_device, s_param_timer);
    }

    s_param_night_mode = esp_rmaker_param_create("Screen Night Mode", NULL, esp_rmaker_bool(false),
            PROP_FLAG_READ | PROP_FLAG_WRITE | PROP_FLAG_PERSIST);
    if (s_param_night_mode) {
        esp_rmaker_param_add_ui_type(s_param_night_mode, ESP_RMAKER_UI_TOGGLE);
        esp_rmaker_device_add_param(light_device, s_param_night_mode);
    }

    esp_rmaker_node_add_device(node, light_device);

    /* Enable OTA */
    esp_rmaker_ota_config_t ota_config = {
        .server_cert = ota_server_cert,
    };
    esp_rmaker_ota_enable(&ota_config, OTA_USING_PARAMS);

    /* Enable timezone service and set default Vietnam timezone (Asia/Ho_Chi_Minh / ICT-7) */
    esp_rmaker_timezone_service_enable();
    char *cur_tz = esp_rmaker_time_get_timezone();
    if (!cur_tz || strcmp(cur_tz, "Asia/Shanghai") == 0) {
        if (esp_rmaker_time_set_timezone("Asia/Ho_Chi_Minh") != ESP_OK) {
            esp_rmaker_time_set_timezone_posix("ICT-7");
        }
    }
    if (cur_tz) {
        free(cur_tz);
    }

    /* Enable scheduling. */
    esp_rmaker_schedule_enable();

    /* Enable Insights & register Power_Lock_State metric */
    app_insights_enable();
    app_pm_metrics_init();

    /* Start the ESP RainMaker Agent */
    esp_rmaker_start();
    s_rmaker_started = true;

    /* Start Wi-Fi or Provisioning */
    err = app_wifi_start(POP_TYPE_MAC);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start Wifi. Aborting!!!");
        vTaskDelay(pdMS_TO_TICKS(5000));
        abort();
    }

    xTaskCreate(pm_delayed_start_task, "pm_task", 2048, NULL, 5, NULL);
    while (1) {
        ESP_LOGI(TAG, "[%02d] Wukong Light alive", i++);
        vTaskDelay(pdMS_TO_TICKS(60000));
    }
}
