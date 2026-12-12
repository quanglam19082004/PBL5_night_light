#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "led_strip.h"
#include "light_driver.h"

static const char *TAG = "light_ws2812";

static led_strip_handle_t led_strip = NULL;
static gpio_num_t g_gpio_pin = GPIO_NUM_NC;
static uint32_t g_num_leds = 0;
static SemaphoreHandle_t s_strip_mutex = NULL;

static bool g_is_on = false;
static uint8_t g_red = 255, g_green = 255, g_blue = 255; // Màu mặc định (Trắng)
static uint8_t g_brightness = 100; // 0 - 100%

// Hàm nội bộ để tính toán và cập nhật dải LED
static esp_err_t update_led_strip(void)
{
    if (!led_strip) {
        ESP_LOGE(TAG, "update_led_strip called before light_driver_init (led_strip=NULL)");
        return ESP_ERR_INVALID_STATE;
    }

    if (s_strip_mutex) {
        xSemaphoreTake(s_strip_mutex, portMAX_DELAY);
    }

    esp_err_t err = ESP_OK;
    if (!g_is_on || g_brightness == 0) {
        err = led_strip_clear(led_strip);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "led_strip_clear failed on GPIO=%d: %s",
                     (int)g_gpio_pin, esp_err_to_name(err));
        }
        goto exit;
    }

    // Nội suy độ sáng (Scale từ 0-100% sang dải 0-255 của PWM số)
    uint8_t r_out = (uint8_t)(((uint32_t)g_red * (uint32_t)g_brightness) / 100U);
    uint8_t g_out = (uint8_t)(((uint32_t)g_green * (uint32_t)g_brightness) / 100U);
    uint8_t b_out = (uint8_t)(((uint32_t)g_blue * (uint32_t)g_brightness) / 100U);

    for (uint32_t i = 0; i < g_num_leds; i++) {
        err = led_strip_set_pixel(led_strip, i, r_out, g_out, b_out);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "led_strip_set_pixel(%lu) failed on GPIO=%d: %s",
                     (unsigned long)i, (int)g_gpio_pin, esp_err_to_name(err));
            goto exit;
        }
    }

    err = led_strip_refresh(led_strip);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "led_strip_refresh failed on GPIO=%d: %s",
                 (int)g_gpio_pin, esp_err_to_name(err));
    }

exit:
    if (s_strip_mutex) {
        xSemaphoreGive(s_strip_mutex);
    }
    return err;
}

esp_err_t light_driver_init(const light_driver_config_t *config)
{
    if (!config) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_strip_mutex) {
        s_strip_mutex = xSemaphoreCreateMutex();
        if (!s_strip_mutex) {
            ESP_LOGE(TAG, "Failed to create strip mutex");
            return ESP_ERR_NO_MEM;
        }
    }

    g_gpio_pin = config->gpio_pin;
    g_num_leds = config->max_leds;

    gpio_reset_pin(config->gpio_pin);
    gpio_set_pull_mode(config->gpio_pin, GPIO_FLOATING);

    // Cấu hình ngoại vi RMT cho WS2812 (Chuẩn IDF v6, XTAL 40MHz ổn định khi bật DFS/Light Sleep)
    led_strip_config_t strip_config = {
        .strip_gpio_num = config->gpio_pin,
        .max_leds = config->max_leds,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB, // Chuẩn màu của WS2812 là GRB
        .led_model = LED_MODEL_WS2812,
        .flags.invert_out = false,
    };

    led_strip_rmt_config_t rmt_config = {
        .clk_src = RMT_CLK_SRC_XTAL,
        .resolution_hz = 10 * 1000 * 1000, // 10MHz resolution (40MHz XTAL / 4)
        .flags.with_dma = false,
    };

    esp_err_t err = led_strip_new_rmt_device(&strip_config, &rmt_config, &led_strip);
    ESP_LOGI(TAG, "WS2812 init on GPIO=%d, led_num=%lu, clk_src=XTAL(10MHz), err=%s",
             (int)config->gpio_pin, (unsigned long)config->max_leds, esp_err_to_name(err));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "led_strip_new_rmt_device failed on GPIO=%d: %s",
                 (int)config->gpio_pin, esp_err_to_name(err));
        return err;
    }

    err = led_strip_clear(led_strip);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Initial led_strip_clear failed on GPIO=%d: %s",
                 (int)config->gpio_pin, esp_err_to_name(err));
    }
    return err;
}

esp_err_t light_driver_set_state(bool state)
{
    g_is_on = state;
    return update_led_strip();
}

esp_err_t light_driver_set_color(uint8_t r, uint8_t g, uint8_t b)
{
    g_red = r;
    g_green = g;
    g_blue = b;
    return update_led_strip();
}

esp_err_t light_driver_set_brightness(uint8_t brightness_pct)
{
    if (brightness_pct > 100) brightness_pct = 100;
    g_brightness = brightness_pct;
    return update_led_strip();
}
