/*
   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "esp_diagnostics_metrics.h"

#include "app_priv.h"

static const char *TAG = "app-pm";
static bool g_pm_lock_desired = false;
static bool s_metrics_registered = false;

static void pm_report_metric(int32_t lock_state)
{
#if CONFIG_DIAG_ENABLE_METRICS
    if (!s_metrics_registered) {
        return;
    }
#ifdef CONFIG_ESP_INSIGHTS_META_VERSION_10
    esp_diag_metrics_add_int("Power_Lock_State", lock_state);
#else
    esp_diag_metrics_report_int("pm", "Power_Lock_State", lock_state);
#endif
#else
    (void)lock_state;
#endif
}

void app_pm_metrics_init(void)
{
#if CONFIG_DIAG_ENABLE_METRICS
    if (s_metrics_registered) {
        return;
    }
    esp_err_t err = esp_diag_metrics_register("pm", "Power_Lock_State",
                                              "Power Lock State", "wukong.pm",
                                              ESP_DIAG_DATA_TYPE_INT);
    if (err == ESP_OK) {
        s_metrics_registered = true;
        pm_report_metric(g_pm_lock_desired ? 1 : 0);
        ESP_LOGI(TAG, "Registered Insights metric Power_Lock_State (init=%d)", g_pm_lock_desired ? 1 : 0);
    } else {
        ESP_LOGW(TAG, "Failed to register Power_Lock_State metric: %s", esp_err_to_name(err));
    }
#endif
}

bool app_pm_is_locked(void)
{
    return g_pm_lock_desired;
}

#if CONFIG_PM_ENABLE

#define LIGHT_EXAMPLE_MAX_CPU_FREQ_MHZ (80)
#define LIGHT_EXAMPLE_MIN_CPU_FREQ_MHZ (10)

static bool g_pm_lock_acquired = false;
static esp_pm_lock_handle_t g_pm_apb_lock = NULL;

#if CONFIG_PM_PROFILING
#define PM_STATS_DUMP_PERIOD_US (30ULL * 1000ULL * 1000ULL)

static esp_timer_handle_t s_pm_stats_timer = NULL;

static void pm_stats_dump_cb(void *arg)
{
    (void)arg;
    printf("\n================ [POWER PROFILING STATS] ================\n");
    esp_pm_dump_locks(stdout);
    printf("=========================================================\n");
    fflush(stdout);
}
#endif

esp_err_t app_pm_init(void)
{
#if CONFIG_IDF_TARGET_ESP32
    esp_pm_config_esp32_t pm_config = {
#elif CONFIG_IDF_TARGET_ESP32S2
    esp_pm_config_esp32s2_t pm_config = {
#else
    esp_pm_config_t pm_config = {
#endif
        .max_freq_mhz = LIGHT_EXAMPLE_MAX_CPU_FREQ_MHZ,
        .min_freq_mhz = LIGHT_EXAMPLE_MIN_CPU_FREQ_MHZ,
#if CONFIG_FREERTOS_USE_TICKLESS_IDLE
        .light_sleep_enable = true
#endif
    };
    ESP_ERROR_CHECK(esp_pm_configure(&pm_config));

    if (g_pm_apb_lock == NULL) {
        if (esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, "l_apb", &g_pm_apb_lock) != ESP_OK) {
            ESP_LOGE(TAG, "esp pm lock l_apb create failed");
            return ESP_FAIL;
        }
    }

    if (g_pm_lock_desired && !g_pm_lock_acquired) {
        ESP_ERROR_CHECK(esp_pm_lock_acquire(g_pm_apb_lock));
        g_pm_lock_acquired = true;
        pm_report_metric(1);
    } else if (!g_pm_lock_desired && g_pm_lock_acquired) {
        ESP_ERROR_CHECK(esp_pm_lock_release(g_pm_apb_lock));
        g_pm_lock_acquired = false;
        pm_report_metric(0);
    }

#if CONFIG_PM_PROFILING
    if (s_pm_stats_timer == NULL) {
        const esp_timer_create_args_t stats_timer_args = {
            .callback = pm_stats_dump_cb,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "pm_stats_dump",
            .skip_unhandled_events = true,
        };
        esp_err_t timer_err = esp_timer_create(&stats_timer_args, &s_pm_stats_timer);
        if (timer_err == ESP_OK) {
            timer_err = esp_timer_start_periodic(s_pm_stats_timer, PM_STATS_DUMP_PERIOD_US);
        }
        if (timer_err != ESP_OK) {
            ESP_LOGW(TAG, "Failed to start pm_stats_dump timer: %s", esp_err_to_name(timer_err));
        } else {
            ESP_LOGI(TAG, "Power profiling timer 'pm_stats_dump' started (period=30s)");
        }
    }
#endif

    return ESP_OK;
}

esp_err_t app_pm_lock_acquire(void)
{
    if (g_pm_lock_desired && (g_pm_apb_lock == NULL || g_pm_lock_acquired)) {
        return ESP_OK;
    }
    g_pm_lock_desired = true;
    if (g_pm_apb_lock != NULL && !g_pm_lock_acquired) {
        ESP_ERROR_CHECK(esp_pm_lock_acquire(g_pm_apb_lock));
        g_pm_lock_acquired = true;
    }
    pm_report_metric(1);
    return ESP_OK;
}

esp_err_t app_pm_lock_release(void)
{
    if (!g_pm_lock_desired && !g_pm_lock_acquired) {
        return ESP_OK;
    }
    g_pm_lock_desired = false;
    if (g_pm_apb_lock != NULL && g_pm_lock_acquired) {
        ESP_ERROR_CHECK(esp_pm_lock_release(g_pm_apb_lock));
        g_pm_lock_acquired = false;
    }
    pm_report_metric(0);
    return ESP_OK;
}

#else

esp_err_t app_pm_init(void)
{
    return ESP_OK;
}

esp_err_t app_pm_lock_acquire(void)
{
    if (!g_pm_lock_desired) {
        g_pm_lock_desired = true;
        pm_report_metric(1);
    }
    return ESP_OK;
}

esp_err_t app_pm_lock_release(void)
{
    if (g_pm_lock_desired) {
        g_pm_lock_desired = false;
        pm_report_metric(0);
    }
    return ESP_OK;
}

#endif // CONFIG_PM_ENABLE
