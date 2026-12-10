/*
   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/
#pragma once

#include <esp_err.h>

/** Types of Proof of Possession */
typedef enum {
    /** Use MAC address to generate PoP */
    POP_TYPE_MAC,
    /** Use random stream generated and stored in fctry partition during claiming process as PoP */
    POP_TYPE_RANDOM
} app_wifi_pop_type_t;

/**
 * @brief Callback invoked when provisioning QR code payload is generated
 *
 * @param payload       JSON QR payload string
 * @param service_name  BLE/SoftAP device provisioning name (e.g., PROV_xxxxxx)
 * @param pop           Proof-of-Possession string
 * @param transport     Provisioning transport string ("ble" or "softap")
 */
typedef void (*app_wifi_qr_cb_t)(const char *payload, const char *service_name, const char *pop, const char *transport);

/**
 * @brief Register a callback to receive the provisioning QR payload
 *
 * @param cb Callback function (NULL to unregister)
 */
void app_wifi_register_qr_cb(app_wifi_qr_cb_t cb);

/**
 * @brief
 *
 */
void app_wifi_init();

/**
 * @brief
 *
 * @param pop_type
 * @return esp_err_t
 */
esp_err_t app_wifi_start(app_wifi_pop_type_t pop_type);
