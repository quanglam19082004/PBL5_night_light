#include <string.h>

#include "esp_check.h"
#include "esp_log.h"

#include "app_priv.h"
#include "app_state.h"

static const char *TAG = "app_state";

SemaphoreHandle_t xStateMutex = NULL;
QueueHandle_t xLightCmdQueue = NULL;
EventGroupHandle_t xSysEventGroup = NULL;

static wukong_state_t s_wukong_state = {
    .power = DEFAULT_POWER,
    .brightness = DEFAULT_BRIGHTNESS,
    .hue = DEFAULT_HUE,
    .saturation = DEFAULT_SATURATION,
    .r = 255,
    .g = 255,
    .b = 255,
    .scene = "Manual",
    .scene_id = SCENE_MANUAL,
    .sleep_timer_min = 0,
    .sleep_timer_rem_sec = 0,
    .night_mode = false,
    .wifi_connected = false,
    .time_synced = false,
    .ota_running = false,
    .rmaker_connected = false,
};

static const char *const s_scene_names[] = {
    [SCENE_MANUAL]     = "Manual",
    [SCENE_WARM_SLEEP] = "Warm Sleep",
    [SCENE_BREATHING]  = "Breathing",
    [SCENE_RAINBOW]    = "Rainbow",
    [SCENE_READING]    = "Reading",
};

void app_state_sync_event_bits_locked(const wukong_state_t *st)
{
    if (!xSysEventGroup || !st) {
        return;
    }

    EventBits_t set_bits = 0;
    EventBits_t clear_bits = 0;

    if (st->wifi_connected) {
        set_bits |= BIT_WIFI_CONNECTED;
    } else {
        clear_bits |= BIT_WIFI_CONNECTED;
    }

    if (st->time_synced) {
        set_bits |= BIT_TIME_SYNCED;
    } else {
        clear_bits |= BIT_TIME_SYNCED;
    }

    if (st->power) {
        set_bits |= BIT_LIGHT_ON;
    } else {
        clear_bits |= BIT_LIGHT_ON;
    }

    if (st->night_mode) {
        set_bits |= BIT_NIGHT_MODE;
    } else {
        clear_bits |= BIT_NIGHT_MODE;
    }

    if (st->ota_running) {
        set_bits |= BIT_OTA_RUNNING;
    } else {
        clear_bits |= BIT_OTA_RUNNING;
    }

    if (st->rmaker_connected) {
        set_bits |= BIT_RMAKER_CONNECTED;
    } else {
        clear_bits |= BIT_RMAKER_CONNECTED;
    }

    if (clear_bits) {
        xEventGroupClearBits(xSysEventGroup, clear_bits);
    }
    if (set_bits) {
        xEventGroupSetBits(xSysEventGroup, set_bits);
    }
}

esp_err_t app_state_init(void)
{
    if (xStateMutex && xLightCmdQueue && xSysEventGroup) {
        return ESP_OK;
    }

    xStateMutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(xStateMutex != NULL, ESP_ERR_NO_MEM, TAG, "xStateMutex alloc failed");

    xSysEventGroup = xEventGroupCreate();
    ESP_RETURN_ON_FALSE(xSysEventGroup != NULL, ESP_ERR_NO_MEM, TAG, "xSysEventGroup alloc failed");

    xLightCmdQueue = xQueueCreate(16, sizeof(light_cmd_t));
    ESP_RETURN_ON_FALSE(xLightCmdQueue != NULL, ESP_ERR_NO_MEM, TAG, "xLightCmdQueue alloc failed");

    xSemaphoreTake(xStateMutex, portMAX_DELAY);
    app_state_sync_event_bits_locked(&s_wukong_state);
    xSemaphoreGive(xStateMutex);

    return ESP_OK;
}

void app_state_get_snapshot(wukong_state_t *out)
{
    if (!out) {
        return;
    }
    if (!xStateMutex) {
        *out = s_wukong_state;
        return;
    }
    xSemaphoreTake(xStateMutex, portMAX_DELAY);
    *out = s_wukong_state;
    xSemaphoreGive(xStateMutex);
}

wukong_state_t *app_state_lock(void)
{
    if (xStateMutex) {
        xSemaphoreTake(xStateMutex, portMAX_DELAY);
    }
    return &s_wukong_state;
}

void app_state_unlock(void)
{
    app_state_sync_event_bits_locked(&s_wukong_state);
    if (xStateMutex) {
        xSemaphoreGive(xStateMutex);
    }
}

esp_err_t app_state_send_cmd(const light_cmd_t *cmd, TickType_t ticks_to_wait)
{
    if (!cmd || !xLightCmdQueue) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xQueueSend(xLightCmdQueue, cmd, ticks_to_wait) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

void app_state_set_network(bool wifi_connected, bool time_synced)
{
    wukong_state_t *st = app_state_lock();
    st->wifi_connected = wifi_connected;
    st->time_synced = time_synced;
    app_state_unlock();
}

void app_state_set_ota_running(bool ota_running)
{
    wukong_state_t *st = app_state_lock();
    st->ota_running = ota_running;
    app_state_unlock();
}

void app_state_set_rmaker_connected(bool connected)
{
    wukong_state_t *st = app_state_lock();
    st->rmaker_connected = connected;
    app_state_unlock();
}

bool app_state_scene_from_str(const char *str, wukong_scene_t *out_scene)
{
    if (!str || !out_scene) {
        return false;
    }
    for (size_t i = 0; i < (sizeof(s_scene_names) / sizeof(s_scene_names[0])); i++) {
        if (strcmp(str, s_scene_names[i]) == 0) {
            *out_scene = (wukong_scene_t)i;
            return true;
        }
    }
    return false;
}

const char *app_state_scene_to_str(wukong_scene_t scene)
{
    if ((size_t)scene < (sizeof(s_scene_names) / sizeof(s_scene_names[0]))) {
        return s_scene_names[scene];
    }
    return "Manual";
}
