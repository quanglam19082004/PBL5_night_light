#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * System Event Group Bits (xSysEventGroup)
 * ============================================================================ */
#define BIT_WIFI_CONNECTED      (1U << 0)
#define BIT_TIME_SYNCED         (1U << 1)
#define BIT_LIGHT_ON            (1U << 2)
#define BIT_NIGHT_MODE          (1U << 3)
#define BIT_OTA_RUNNING         (1U << 4)
#define BIT_RMAKER_CONNECTED    (1U << 5)

/* ============================================================================
 * Scene Definitions (Must match RainMaker Android App Wukong strings exactly)
 * ============================================================================ */
typedef enum {
    SCENE_MANUAL = 0,
    SCENE_WARM_SLEEP,
    SCENE_BREATHING,
    SCENE_RAINBOW,
    SCENE_READING,
} wukong_scene_t;

/* ============================================================================
 * Shared System State (Protected by xStateMutex)
 * ============================================================================ */
typedef struct {
    bool power;
    uint8_t brightness;
    uint16_t hue;
    uint8_t saturation;
    uint8_t r;
    uint8_t g;
    uint8_t b;
    char scene[24];
    wukong_scene_t scene_id;
    uint16_t sleep_timer_min;
    uint32_t sleep_timer_rem_sec;
    bool night_mode;
    bool wifi_connected;
    bool time_synced;
    bool ota_running;
    bool rmaker_connected;
} wukong_state_t;

/* ============================================================================
 * Command Queue Definitions (xLightCmdQueue)
 * ============================================================================ */
typedef enum {
    LIGHT_CMD_SET_POWER = 0,
    LIGHT_CMD_TOGGLE_POWER,
    LIGHT_CMD_SET_BRIGHTNESS,
    LIGHT_CMD_DIM_STEP,
    LIGHT_CMD_SET_HUE,
    LIGHT_CMD_SET_SATURATION,
    LIGHT_CMD_SET_RGB,
    LIGHT_CMD_NEXT_COLOR_PRESET,
    LIGHT_CMD_SET_SCENE,
    LIGHT_CMD_SET_SLEEP_TIMER,
    LIGHT_CMD_SET_NIGHT_MODE,
    LIGHT_CMD_USER_ACTIVITY,
    LIGHT_CMD_TOGGLE_QR_CLOCK,
} light_cmd_type_t;

typedef enum {
    CMD_SRC_LOCAL = 0,
    CMD_SRC_CLOUD,
} light_cmd_src_t;

typedef struct {
    light_cmd_type_t type;
    light_cmd_src_t src;
    union {
        bool b_val;
        int32_t i_val;
        struct {
            uint8_t r;
            uint8_t g;
            uint8_t b;
        } rgb;
        char str_val[24];
    } payload;
} light_cmd_t;

extern SemaphoreHandle_t xStateMutex;
extern QueueHandle_t xLightCmdQueue;
extern EventGroupHandle_t xSysEventGroup;

/**
 * @brief Initialize shared state mutex, command queue, and system event group.
 */
esp_err_t app_state_init(void);

/**
 * @brief Copy a thread-safe snapshot of wukong_state_t.
 */
void app_state_get_snapshot(wukong_state_t *out);

/**
 * @brief Lock xStateMutex and return mutable pointer to wukong_state_t.
 *        Caller MUST call app_state_unlock() when done.
 */
wukong_state_t *app_state_lock(void);

/**
 * @brief Sync xSysEventGroup bits from current state and unlock xStateMutex.
 */
void app_state_unlock(void);

/**
 * @brief Sync xSysEventGroup bits while caller already holds xStateMutex.
 */
void app_state_sync_event_bits_locked(const wukong_state_t *st);

/**
 * @brief Push a command into xLightCmdQueue.
 */
esp_err_t app_state_send_cmd(const light_cmd_t *cmd, TickType_t ticks_to_wait);

/**
 * @brief Update Wi-Fi / NTP sync state flags and event group bits.
 */
void app_state_set_network(bool wifi_connected, bool time_synced);

/**
 * @brief Update OTA running state flag and event group bit.
 */
void app_state_set_ota_running(bool ota_running);

/**
 * @brief Update RainMaker MQTT cloud connection state flag and event group bit.
 */
void app_state_set_rmaker_connected(bool connected);

/**
 * @brief Parse exact scene name string into wukong_scene_t.
 */
bool app_state_scene_from_str(const char *str, wukong_scene_t *out_scene);

/**
 * @brief Convert wukong_scene_t to exact RainMaker scene string.
 */
const char *app_state_scene_to_str(wukong_scene_t scene);

#ifdef __cplusplus
}
#endif
