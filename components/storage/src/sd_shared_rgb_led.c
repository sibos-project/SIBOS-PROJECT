#include "sd_card.h"
#include "board_config.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "storage_manager.h"

#define LED_AFTER_POLL_DELAY_MS 1000U
#define LED_LOCK_TIMEOUT_MS 5000U

static const char *TAG = "sd_shared_rgb_led";
static TaskHandle_t s_task_handle;

_Static_assert(BOARD_ONBOARD_RGB_LED_GPIO == BOARD_SD_CARD_CS,
               "Shared RGB LED and SD CS must share GPIO");

static esp_err_t restore_sd_chip_select_gpio(void)
{
    esp_err_t err = gpio_reset_pin(BOARD_SD_CARD_CS);
    if (err != ESP_OK) return err;
    err = gpio_set_level(BOARD_SD_CARD_CS, 1);
    if (err != ESP_OK) return err;
    err = gpio_set_direction(BOARD_SD_CARD_CS, GPIO_MODE_OUTPUT);
    if (err != ESP_OK) return err;
    return gpio_set_level(BOARD_SD_CARD_CS, 1);
}

static esp_err_t blank_shared_rgb_led_once(int64_t poll_notified_us)
{
    const int64_t attempt_started_us = esp_timer_get_time();
    esp_err_t err = storage_manager_sd_io_lock(pdMS_TO_TICKS(LED_LOCK_TIMEOUT_MS));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "LED blank skipped: SD mutex wait timed out after %lld us",
                 (long long)(esp_timer_get_time() - attempt_started_us));
        return err;
    }

    const int64_t lock_acquired_us = esp_timer_get_time();
    led_strip_handle_t strip = NULL;
    bool gpio_claimed = false;
    const int64_t gpio_claim_started_us = esp_timer_get_time();

    err = gpio_reset_pin(BOARD_SD_CARD_CS);
    if (err == ESP_OK) gpio_claimed = true;
    if (err == ESP_OK) {
        const led_strip_config_t strip_config = {
            .strip_gpio_num = BOARD_ONBOARD_RGB_LED_GPIO,
            .max_leds = 1,
            .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
            .led_model = LED_MODEL_WS2812,
            .flags = { .invert_out = false },
        };
        const led_strip_rmt_config_t rmt_config = {
            .clk_src = RMT_CLK_SRC_DEFAULT,
            .resolution_hz = 10 * 1000 * 1000,
            .flags = { .with_dma = false },
        };
        err = led_strip_new_rmt_device(&strip_config, &rmt_config, &strip);
        if (err == ESP_OK) {
            gpio_claimed = true;
            err = led_strip_clear(strip);
        }
    }

    if (strip != NULL) {
        const esp_err_t del_err = led_strip_del(strip);
        if (err == ESP_OK) err = del_err;
    }

    if (gpio_claimed) {
        const esp_err_t restore_err = restore_sd_chip_select_gpio();
        if (err == ESP_OK) err = restore_err;
    }

    const int64_t gpio_restored_us = esp_timer_get_time();
    storage_manager_sd_io_unlock();
    const int64_t completed_us = esp_timer_get_time();

    ESP_LOGI(TAG,
             "LED blank result=%s poll_to_start=%lld us mutex_wait=%lld us GPIO48_owned=%lld us total=%lld us",
             esp_err_to_name(err),
             (long long)(gpio_claim_started_us - poll_notified_us),
             (long long)(lock_acquired_us - attempt_started_us),
             (long long)(gpio_restored_us - gpio_claim_started_us),
             (long long)(completed_us - attempt_started_us));
    return err;
}

static void sd_shared_rgb_led_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const int64_t poll_notified_us = esp_timer_get_time();
        vTaskDelay(pdMS_TO_TICKS(LED_AFTER_POLL_DELAY_MS));
        const esp_err_t err = blank_shared_rgb_led_once(poll_notified_us);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "WS2812 blanking failed: %s", esp_err_to_name(err));
        }
    }
}

esp_err_t sd_shared_rgb_led_start(void)
{
    if (s_task_handle != NULL) return ESP_OK;
    BaseType_t result = xTaskCreate(sd_shared_rgb_led_task, "sd_rgb_led", 4096, NULL,
                                    tskIDLE_PRIORITY + 1, &s_task_handle);
    return result == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void sd_shared_rgb_led_notify_poll_complete(void)
{
    if (s_task_handle == NULL) return;
    (void)xTaskNotifyGive(s_task_handle);
}
