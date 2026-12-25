#include "core0_task.h"
#include "core1_task.h"

#include "device_data.h"
#include "device_monitor.h"
#include "telemetry_logger.h"
#include "control_manager.h"
#include "console/terminal_command.h"
#include "device_tests/terminal_tests.h"
#include "wifi_manager.h"
#include "web_server.h"
#include "project_config.h"
#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
#include "sd_card.h"
#endif
#include "boot_splash.h"
#if SIBOS_CFG_WEB_SERVER_ENABLE
#include "web_ota.h"
#endif
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <time.h>
#include <string.h>

static const char *TAG = "core0_task";
#define CORE1_STARTUP_DELAY_MS 2000U

#if SIBOS_CFG_STORAGE_TELEMETRY_ENABLE
#define CORE0_TELEMETRY_AGGREGATION_INTERVAL_MS 10000U
_Static_assert((CORE0_TELEMETRY_AGGREGATION_INTERVAL_MS %
                SIBOS_CFG_DEVICES_POLL_INTERVAL_MS) == 0U,
               "Telemetry aggregation interval must be a multiple of sensor polling interval");
#define CORE0_TELEMETRY_SAMPLES_PER_WINDOW \
    (CORE0_TELEMETRY_AGGREGATION_INTERVAL_MS / SIBOS_CFG_DEVICES_POLL_INTERVAL_MS)

typedef struct {
    device_data_snapshot_t latest;
    uint32_t sample_count;
    int64_t first_sampled_at_us;

    double ina_bus_sum;
    double ina_shunt_sum;
    double ina_current_sum;
    double ina_power_sum;
    uint32_t ina_count;

    double p004_voltage_sum;
    double p004_current_sum;
    double p004_power_sum;
    double p004_frequency_sum;
    double p004_factor_sum;
    uint32_t p004_count;
    uint32_t p004_latest_energy_wh;
    bool p004_responded;
    bool p004_alarm_seen;

    double p017_voltage_sum;
    double p017_current_sum;
    double p017_power_sum;
    uint32_t p017_count;
    uint32_t p017_latest_energy_wh;
    bool p017_responded;
    bool p017_high_alarm_seen;
    bool p017_low_alarm_seen;

    double rtc_temperature_sum;
    uint32_t rtc_temperature_count;
    double mcu_temperature_sum;
    uint32_t mcu_temperature_count;
    double ds18b20_temperature_sum;
    uint32_t ds18b20_temperature_count;
} core0_telemetry_window_t;

static uint32_t s_telemetry_record_sequence;

static void core0_telemetry_window_add(
    core0_telemetry_window_t *window,
    const device_data_snapshot_t *sample)
{
    if (window == NULL || sample == NULL) return;
    if (window->sample_count == 0U) {
        window->first_sampled_at_us = sample->sampled_at_us;
    }
    window->latest = *sample;
    window->sample_count++;

    if (sample->ina226_valid) {
        window->ina_bus_sum += sample->ina226.bus_voltage_v;
        window->ina_shunt_sum += sample->ina226.shunt_voltage_v;
        window->ina_current_sum += sample->ina226.current_a;
        window->ina_power_sum += sample->ina226.power_w;
        window->ina_count++;
    }

    window->p004_responded |= sample->pzem004t_responding;
    if (sample->pzem004t_valid) {
        window->p004_voltage_sum += sample->pzem004t.voltage_v;
        window->p004_current_sum += sample->pzem004t.current_a;
        window->p004_power_sum += sample->pzem004t.active_power_w;
        window->p004_frequency_sum += sample->pzem004t.frequency_hz;
        window->p004_factor_sum += sample->pzem004t.power_factor;
        window->p004_latest_energy_wh = sample->pzem004t.energy_wh;
        window->p004_alarm_seen |= sample->pzem004t.alarm;
        window->p004_count++;
    }

    window->p017_responded |= sample->pzem017_responding;
    if (sample->pzem017_valid) {
        window->p017_voltage_sum += sample->pzem017.voltage_v;
        window->p017_current_sum += sample->pzem017.current_a;
        window->p017_power_sum += sample->pzem017.power_w;
        window->p017_latest_energy_wh = sample->pzem017.energy_wh;
        window->p017_high_alarm_seen |= sample->pzem017.high_voltage_alarm;
        window->p017_low_alarm_seen |= sample->pzem017.low_voltage_alarm;
        window->p017_count++;
    }

    if (sample->rtc_temperature_valid) {
        window->rtc_temperature_sum += sample->rtc_temperature_c;
        window->rtc_temperature_count++;
    }
    if (sample->mcu_temperature_valid) {
        window->mcu_temperature_sum += sample->mcu_temperature_c;
        window->mcu_temperature_count++;
    }
    if (sample->ds18b20_temperature_valid) {
        window->ds18b20_temperature_sum += sample->ds18b20_temperature_c;
        window->ds18b20_temperature_count++;
    }
}

static bool core0_telemetry_window_finish(
    const core0_telemetry_window_t *window,
    device_data_snapshot_t *aggregated)
{
    if (window == NULL || aggregated == NULL || window->sample_count == 0U) {
        return false;
    }

    *aggregated = window->latest;
    aggregated->sequence = ++s_telemetry_record_sequence;

    aggregated->ina226_valid = window->ina_count > 0U;
    if (aggregated->ina226_valid) {
        aggregated->ina226.bus_voltage_v = (float)(window->ina_bus_sum / window->ina_count);
        aggregated->ina226.shunt_voltage_v = (float)(window->ina_shunt_sum / window->ina_count);
        aggregated->ina226.current_a = (float)(window->ina_current_sum / window->ina_count);
        aggregated->ina226.power_w = (float)(window->ina_power_sum / window->ina_count);
    }

    aggregated->pzem004t_valid = window->p004_count > 0U;
    aggregated->pzem004t_responding = window->p004_responded;
    if (aggregated->pzem004t_valid) {
        aggregated->pzem004t.voltage_v = (float)(window->p004_voltage_sum / window->p004_count);
        aggregated->pzem004t.current_a = (float)(window->p004_current_sum / window->p004_count);
        aggregated->pzem004t.active_power_w = (float)(window->p004_power_sum / window->p004_count);
        aggregated->pzem004t.frequency_hz = (float)(window->p004_frequency_sum / window->p004_count);
        aggregated->pzem004t.power_factor = (float)(window->p004_factor_sum / window->p004_count);
        aggregated->pzem004t.energy_wh = window->p004_latest_energy_wh;
        aggregated->pzem004t.alarm = window->p004_alarm_seen;
    }

    aggregated->pzem017_valid = window->p017_count > 0U;
    aggregated->pzem017_responding = window->p017_responded;
    if (aggregated->pzem017_valid) {
        aggregated->pzem017.voltage_v = (float)(window->p017_voltage_sum / window->p017_count);
        aggregated->pzem017.current_a = (float)(window->p017_current_sum / window->p017_count);
        aggregated->pzem017.power_w = (float)(window->p017_power_sum / window->p017_count);
        aggregated->pzem017.energy_wh = window->p017_latest_energy_wh;
        aggregated->pzem017.high_voltage_alarm = window->p017_high_alarm_seen;
        aggregated->pzem017.low_voltage_alarm = window->p017_low_alarm_seen;
    }

    aggregated->rtc_temperature_valid = window->rtc_temperature_count > 0U;
    if (aggregated->rtc_temperature_valid) {
        aggregated->rtc_temperature_c =
            (float)(window->rtc_temperature_sum / window->rtc_temperature_count);
    }
    aggregated->mcu_temperature_valid = window->mcu_temperature_count > 0U;
    if (aggregated->mcu_temperature_valid) {
        aggregated->mcu_temperature_c =
            (float)(window->mcu_temperature_sum / window->mcu_temperature_count);
    }
    aggregated->ds18b20_temperature_valid = window->ds18b20_temperature_count > 0U;
    if (aggregated->ds18b20_temperature_valid) {
        aggregated->ds18b20_temperature_c =
            (float)(window->ds18b20_temperature_sum / window->ds18b20_temperature_count);
    }

    /* Timestamp, lifecycle/error state, cumulative counters and system stats
     * intentionally remain those of the final source sample in the window. */
    return true;
}
#endif /* SIBOS_CFG_STORAGE_TELEMETRY_ENABLE */

#if (defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_ONLY) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_ONLY) || \
    (defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_ONLY) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_ONLY) || \
    (defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_DELAYED) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_DELAYED)
static void log_diagnostic_internal_heap(const char *stage)
{
    const uint32_t internal_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const uint32_t psram_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG,
             "DIAG HEAP %s: internal_free=%u internal_largest=%u internal_min=%u "
             "psram_free=%u psram_largest=%u psram_min=%u",
             stage,
             (unsigned)heap_caps_get_free_size(internal_caps),
             (unsigned)heap_caps_get_largest_free_block(internal_caps),
             (unsigned)heap_caps_get_minimum_free_size(internal_caps),
             (unsigned)heap_caps_get_free_size(psram_caps),
             (unsigned)heap_caps_get_largest_free_block(psram_caps),
             (unsigned)heap_caps_get_minimum_free_size(psram_caps));
}
#endif

#if !SIBOS_CFG_DISPLAY_ONLY_TEST_ENABLE
/*
 * The Wi-Fi manager starts AP+STA asynchronously. A fixed delay from
 * wifi_manager_init() is not enough: station association and DHCP can still
 * be in progress when the display/LVGL task starts. In AP+STA mode, let the
 * radio settle first so the AP does not have to absorb another heavy startup
 * workload while its shared channel is changing.
 *
 * The wait is bounded. A missing/unavailable STA must never prevent the UI
 * from starting; the recovery AP remains available in that case.
 */
#define CORE1_WIFI_MIN_SETTLE_MS       2500U
#define CORE1_WIFI_READY_TIMEOUT_MS    8000U
#define CORE1_WIFI_CONNECTED_GRACE_MS   500U
#define CORE1_WIFI_STATUS_POLL_MS       100U

static void wait_for_wifi_startup_before_ui(void)
{
    const TickType_t start_tick = xTaskGetTickCount();
    const int64_t wait_started_us = esp_timer_get_time();
    int64_t last_progress_update_us = wait_started_us;
    uint8_t last_reported_progress = 60U;
    boot_splash_update("WAITING FOR WIFI", last_reported_progress);
    const TickType_t min_settle_ticks =
        pdMS_TO_TICKS(CORE1_WIFI_MIN_SETTLE_MS);
    const TickType_t timeout_ticks =
        pdMS_TO_TICKS(CORE1_WIFI_READY_TIMEOUT_MS);
    const TickType_t poll_ticks =
        pdMS_TO_TICKS(CORE1_WIFI_STATUS_POLL_MS);

    wifi_manager_status_t status = {0};
    bool status_valid = false;
    bool timed_out = false;

    while (true) {
        status_valid = (wifi_manager_get_status(&status) == ESP_OK);
        const TickType_t elapsed_ticks = xTaskGetTickCount() - start_tick;
        const int64_t now_us = esp_timer_get_time();
        const int64_t elapsed_us = now_us - wait_started_us;
        const int64_t timeout_us =
            (int64_t)CORE1_WIFI_READY_TIMEOUT_MS * 1000LL;
        uint8_t progress = 60U;
        if (elapsed_us >= timeout_us) {
            progress = 72U;
        } else if (elapsed_us > 0) {
            progress = (uint8_t)(60LL + (elapsed_us * 12LL) / timeout_us);
        }
        if (progress != last_reported_progress &&
            (now_us - last_progress_update_us >= 200000LL || progress == 72U)) {
            boot_splash_update("WAITING FOR WIFI", progress);
            last_reported_progress = progress;
            last_progress_update_us = now_us;
        }

        const bool station_ready =
            status_valid && status.state == WIFI_MANAGER_STATE_CONNECTED;
        const bool no_station_pending =
            status_valid &&
            status.state == WIFI_MANAGER_STATE_DISCONNECTED &&
            status.ap_active && status.ssid[0] == '\0';
        const bool radio_unavailable =
            status_valid &&
            (status.state == WIFI_MANAGER_STATE_DISABLED ||
             status.state == WIFI_MANAGER_STATE_FAILED);

        if (elapsed_ticks >= min_settle_ticks &&
            (station_ready || no_station_pending || radio_unavailable)) {
            break;
        }

        if (elapsed_ticks >= timeout_ticks) {
            timed_out = true;
            break;
        }

        vTaskDelay(poll_ticks > 0 ? poll_ticks : 1);
    }

    if (status_valid && status.state == WIFI_MANAGER_STATE_CONNECTED) {
        /* Allow the AP+STA channel and DHCP state to remain stable briefly. */
        vTaskDelay(pdMS_TO_TICKS(CORE1_WIFI_CONNECTED_GRACE_MS));
        boot_splash_update("WIFI CONNECTED", 75U);
        ESP_LOGI(TAG,
                 "Wi-Fi is ready (STA=%s, IP=%s); starting display/UI",
                 status.ssid, status.ip_address);
    } else if (timed_out) {
        boot_splash_update("WIFI TIMEOUT - CONTINUING", 75U);
        ESP_LOGW(TAG,
                 "Wi-Fi startup wait reached %u ms (state=%d, AP=%s, STA=%s); "
                 "starting display/UI while station retries continue",
                 (unsigned)CORE1_WIFI_READY_TIMEOUT_MS,
                 status_valid ? (int)status.state : -1,
                 status_valid && status.ap_active ? "active" : "unavailable",
                 status_valid && status.ssid[0] != '\0' ? status.ssid : "none");
    } else {
        boot_splash_update("RECOVERY AP READY", 75U);
        ESP_LOGI(TAG,
                 "Recovery AP has settled (STA is not required); starting display/UI");
    }
}
#endif /* !SIBOS_CFG_DISPLAY_ONLY_TEST_ENABLE */

void core0_task(void *arg)
{
    (void)arg;
    boot_splash_update("PREPARING RUNTIME", 30U);
    ESP_LOGI(TAG, "Core 0 task started");

    /*
     * The first esp_ota_get_running_partition() call resolves the running
     * image through the ESP-MMU and lazily allocates its libc mutex. Prime
     * that cache here, before LVGL creates its widget tree on Core 1 and
     * consumes internal heap needed by FreeRTOS mutex allocation.
     */
    const esp_partition_t *running_partition = esp_ota_get_running_partition();
    const esp_partition_t *update_partition =
        esp_ota_get_next_update_partition(running_partition);
    ESP_LOGI(TAG, "OTA partition metadata primed: running=%s update=%s",
             running_partition != NULL ? running_partition->label : "unknown",
             update_partition != NULL ? update_partition->label : "unavailable");

#if SIBOS_CFG_DISPLAY_ONLY_TEST_ENABLE
    /* Display-only path: no storage, GPIO control, sensors, Wi-Fi, HTTP,
     * telemetry or terminal initialization. Only software data + display. */
    (void)time(NULL);
    esp_err_t display_data_error = device_data_init(8);
    if (display_data_error != ESP_OK && display_data_error != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "Display-only device-data queue unavailable: %s",
                 esp_err_to_name(display_data_error));
    }
    const BaseType_t display_task_result =
        xTaskCreatePinnedToCore(core1_task, "core1_task",
                                SYS_MON_CORE1_TASK_STACK_SIZE_BYTES, NULL, 8, NULL, 1);
    if (display_task_result == pdPASS) {
        ESP_LOGI(TAG, "Display-only Core 1 task created immediately; optional services remain disabled");
    } else {
        ESP_LOGE(TAG, "Could not create display-only Core 1 task");
    }
    vTaskDelete(NULL);
    return;
#else
#if defined(CONFIG_SIBOS_DISPLAY_STARTUP_EARLY) && CONFIG_SIBOS_DISPLAY_STARTUP_EARLY
    /*
     * ESP-IDF lazily allocates the libc timekeeping mutex on the first time()
     * call. The RTC editor uses time() while constructing the initial UI;
     * prime the mutex now, before LVGL's widget tree consumes internal RAM.
     * This keeps early-display startup from hitting a late mutex-allocation
     * failure on the memory-constrained virtual profile.
     */
    (void)time(NULL);
    ESP_LOGI(TAG, "Libc timekeeping initialized before early display startup");
#endif

    boot_splash_update("INITIALIZING DEVICE DATA", 32U);
    esp_err_t err = device_data_init(8);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Device data initialization failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    /*
     * The board-control manager owns BOARD_OPTO_AND_LED, the hardware switch,
     * and the active buzzer. Install its IRAM GPIO ISR service before the
     * INA226 driver registers any other per-pin GPIO interrupt handler.
     */
    boot_splash_update("INITIALIZING BOARD CONTROL", 35U);
    err = control_manager_init();
    if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGE(TAG, "Board control initialization failed: %s",
                 esp_err_to_name(err));
    }

    /*
     * A service-free QEMU profile does not need Wi-Fi/peripheral startup to
     * finish before the UI can run. Start Core 1 now so the virtual panel is
     * brought up as soon as the shared device-data queue is available.
     * Keep the effective feature checks as a guard for macro-mode builds.
     */
    bool core1_started_early = false;
#if defined(CONFIG_SIBOS_DISPLAY_STARTUP_EARLY) && CONFIG_SIBOS_DISPLAY_STARTUP_EARLY
    if (!SIBOS_CFG_WIFI_MANAGER_ENABLE && !SIBOS_CFG_DEVICES_ENABLE) {
        boot_splash_update("STARTING LVGL", 78U);
        const BaseType_t core1_result =
            xTaskCreatePinnedToCore(core1_task, "core1_task", SYS_MON_CORE1_TASK_STACK_SIZE_BYTES, NULL, 8, NULL, 1);
        if (core1_result == pdPASS) {
            core1_started_early = true;
            ESP_LOGI(TAG, "Core 1 display/UI task created immediately (optional services are disabled)");
        } else {
            ESP_LOGE(TAG, "Could not create early Core 1 display/UI task; falling back to normal startup order");
        }
    }
#endif

    /* Wi-Fi owns its own event task; initialize it on Core 0, not LVGL Core 1. */
#if (defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_ONLY) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_ONLY) || \
    (defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_ONLY) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_ONLY) || \
    (defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_DELAYED) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_DELAYED)
    log_diagnostic_internal_heap("before_wifi_manager");
#endif
    if (!core1_started_early) {
        boot_splash_update("STARTING WIFI", 40U);
    }
    err = wifi_manager_init();
#if SIBOS_CFG_WEB_SERVER_ENABLE
    bool ota_core0_services_ready = (err == ESP_OK);
#endif
#if (defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_ONLY) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_ONLY) || \
    (defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_ONLY) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_ONLY) || \
    (defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_DELAYED) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_DELAYED)
    log_diagnostic_internal_heap("after_wifi_manager");
#endif
    if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "Wi-Fi station is unavailable: %s", esp_err_to_name(err));
    }
    if (!core1_started_early) {
        boot_splash_update("WIFI MANAGER READY", 48U);
        boot_splash_update("STARTING WEB SERVER", 52U);
    }

    /* The HTTP service follows the STA address and starts after DHCP succeeds. */
    err = web_server_init();
    if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "Web server did not initialize: %s", esp_err_to_name(err));
    }
    if (!core1_started_early) {
        boot_splash_update("WEB SERVER INITIALIZED", 58U);
    }
#if SIBOS_CFG_WEB_SERVER_ENABLE
    ota_core0_services_ready = ota_core0_services_ready && (err == ESP_OK);
    web_ota_startup_report_core0_ready(ota_core0_services_ready);
#endif

#if defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_ONLY) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_ONLY
    log_diagnostic_internal_heap("after_web_server");
    ESP_LOGW(TAG, "Wi-Fi + production HTTP diagnostic active; UI, terminal, and sensor workloads are intentionally disabled");
#if SIBOS_CFG_WEB_SERVER_ENABLE
    web_ota_startup_report_ui_ready(false);
#endif
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
#elif defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_ONLY) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_ONLY
    log_diagnostic_internal_heap("after_web_server");
    ESP_LOGW(TAG, "Wi-Fi + production HTTP + LVGL/Core 1 diagnostic active; terminal and sensor workloads are intentionally disabled");
    ESP_LOGI(TAG, "Waiting %u ms before starting the display/UI task",
             (unsigned)CORE1_STARTUP_DELAY_MS);
    boot_splash_update("WAITING FOR NETWORK SETTLE", 62U);
    vTaskDelay(pdMS_TO_TICKS(CORE1_STARTUP_DELAY_MS));
    boot_splash_update("STARTING LVGL", 78U);
    log_diagnostic_internal_heap("before_core1_start");
    const BaseType_t core1_result =
        xTaskCreatePinnedToCore(core1_task, "core1_task", SYS_MON_CORE1_TASK_STACK_SIZE_BYTES, NULL, 8, NULL, 1);
    if (core1_result != pdPASS) {
        ESP_LOGE(TAG, "Could not create diagnostic Core 1 task");
    } else {
        ESP_LOGI(TAG, "Diagnostic Core 1 task created; terminal and sensor workloads remain disabled");
        log_diagnostic_internal_heap("after_core1_task_create");
        for (unsigned sample = 0; sample < 45U; ++sample) {
            log_diagnostic_internal_heap("periodic_after_core1");
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        ESP_LOGI(TAG, "UI-only diagnostic heap sampling complete; continuing idle");
    }
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
#elif defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_DELAYED) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_DELAYED
    log_diagnostic_internal_heap("after_web_server");
    ESP_LOGW(TAG, "Waiting %u ms before starting Core 1 so AP+STA and HTTP can settle",
             (unsigned)CORE1_STARTUP_DELAY_MS);
    boot_splash_update("WAITING FOR NETWORK SETTLE", 62U);
    vTaskDelay(pdMS_TO_TICKS(CORE1_STARTUP_DELAY_MS));
    boot_splash_update("STARTING LVGL", 78U);
    log_diagnostic_internal_heap("before_core1_start");
    const BaseType_t core1_result =
        xTaskCreatePinnedToCore(core1_task, "core1_task", SYS_MON_CORE1_TASK_STACK_SIZE_BYTES, NULL, 8, NULL, 1);
    if (core1_result != pdPASS) {
        ESP_LOGE(TAG, "Could not create diagnostic Core 1 task");
    } else {
        ESP_LOGI(TAG, "Diagnostic Core 1 task created after Wi-Fi + HTTP startup");
    }
    for (unsigned sample = 0; sample < 45U; ++sample) {
        log_diagnostic_internal_heap("periodic_after_core1");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(TAG, "Timed diagnostic heap sampling complete; continuing idle");
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
#else
    if (!core1_started_early) {
        /*
         * Physical-board startup order: bring up AP+STA and HTTP, then wait
         * for the station to obtain an IP (or a bounded timeout) before LVGL.
         */
        wait_for_wifi_startup_before_ui();
        boot_splash_update("STARTING LVGL", 78U);

        const BaseType_t core1_result =
            xTaskCreatePinnedToCore(core1_task, "core1_task", SYS_MON_CORE1_TASK_STACK_SIZE_BYTES, NULL, 8, NULL, 1);
        if (core1_result != pdPASS) {
            ESP_LOGE(TAG, "Could not create Core 1 display/UI task");
#if SIBOS_CFG_WEB_SERVER_ENABLE
            web_ota_startup_report_ui_ready(false);
#endif
        } else {
            ESP_LOGI(TAG, "Core 1 display/UI task created after Wi-Fi + HTTP startup");
        }
    } else {
        ESP_LOGI(TAG, "Continuing Core 0 service startup; display/UI is already running on Core 1");
    }
#endif

#if defined(SIBOS_CFG_TERMINAL_COMMAND_ENABLE) && SIBOS_CFG_TERMINAL_COMMAND_ENABLE
    err = terminal_command_start();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB Serial/JTAG command console did not start: %s",
                 esp_err_to_name(err));
    }
#endif

#if defined(SIBOS_CFG_TERMINAL_TESTS_AUTO_START) && SIBOS_CFG_TERMINAL_TESTS_AUTO_START
    /*
     * Standalone terminal tests own their device drivers in this mode.
     * They do not run beside device_monitor, preventing duplicate driver
     * initialization. The selected devices are attempted independently.
     */
    err = terminal_tests_start_enabled();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "One or more terminal tests did not initialize: %s",
                 esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "Terminal device tests running (poll=%lu ms)",
             (unsigned long)terminal_tests_poll_interval_ms());

    while (true) {
        err = terminal_tests_poll_enabled();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "One or more terminal test reads failed: %s",
                     esp_err_to_name(err));
        }
        vTaskDelay(pdMS_TO_TICKS(terminal_tests_poll_interval_ms()));
    }

#elif (defined(SIBOS_CFG_DEVICES_MONITOR_ENABLE) && SIBOS_CFG_DEVICES_MONITOR_ENABLE) || \
      (defined(SIBOS_CFG_QEMU_DUMMY_SENSORS_ENABLE) && SIBOS_CFG_QEMU_DUMMY_SENSORS_ENABLE)
    device_monitor_config_t config = device_monitor_default_config();
    err = device_monitor_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Device monitor configuration failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Independent device monitoring started (poll=%lu ms)",
             (unsigned long)config.poll_interval_ms);

#if SIBOS_CFG_STORAGE_TELEMETRY_ENABLE
    const esp_err_t telemetry_error = telemetry_logger_start();
    if (telemetry_error == ESP_OK) {
        ESP_LOGI(TAG, "SD telemetry logging enabled");
    } else {
        ESP_LOGW(TAG, "SD telemetry logging did not start: %s",
                 esp_err_to_name(telemetry_error));
    }
#endif

    /* Poll on an absolute 2-second cadence. The live UI still receives each
     * source snapshot; the SD logger receives a 10-second aggregate of five
     * polls so its CSV history stays at the slower reporting cadence. */
    TickType_t last_poll_wake = xTaskGetTickCount();
    const TickType_t poll_period_ticks = pdMS_TO_TICKS(config.poll_interval_ms);
#if SIBOS_CFG_STORAGE_TELEMETRY_ENABLE
    core0_telemetry_window_t telemetry_window = {0};
#endif

    while (true) {
#if SIBOS_CFG_STORAGE_TELEMETRY_ENABLE
        if (telemetry_window.sample_count >= CORE0_TELEMETRY_SAMPLES_PER_WINDOW) {
            device_data_snapshot_t aggregated_snapshot;
            const uint32_t source_samples = telemetry_window.sample_count;
            const int64_t span_us = telemetry_window.latest.sampled_at_us -
                                    telemetry_window.first_sampled_at_us;
            if (core0_telemetry_window_finish(&telemetry_window, &aggregated_snapshot)) {
                const esp_err_t submit_error = telemetry_logger_submit(&aggregated_snapshot);
                ESP_LOGI(TAG,
                         "10-second telemetry aggregate: polls=%u span=%lld ms record=%lu result=%s",
                         (unsigned)source_samples, (long long)(span_us / 1000LL),
                         (unsigned long)aggregated_snapshot.sequence,
                         esp_err_to_name(submit_error));
            }
            memset(&telemetry_window, 0, sizeof(telemetry_window));
        }
#endif

        const int64_t poll_started_us = esp_timer_get_time();
        err = device_monitor_poll_once();
        const int64_t poll_completed_us = esp_timer_get_time();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Device snapshot publish failed: %s", esp_err_to_name(err));
        }
#if SIBOS_CFG_STORAGE_TELEMETRY_ENABLE
        else {
            device_data_snapshot_t source_snapshot;
            if (device_data_get_snapshot(&source_snapshot, 0) == ESP_OK) {
                core0_telemetry_window_add(&telemetry_window, &source_snapshot);
            }
        }
#endif
#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
        /* The LED task waits one second after this event, then safely takes
         * GPIO48 under the SD mutex, clears the WS2812, and restores SD CS. */
        sd_shared_rgb_led_notify_poll_complete();
#endif
        ESP_LOGI(TAG, "Sensor poll completed: duration=%lld us",
                 (long long)(poll_completed_us - poll_started_us));
        vTaskDelayUntil(&last_poll_wake, poll_period_ticks);
    }

#else
    ESP_LOGI(TAG, "Device monitor and automatic terminal tests are disabled");
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
#endif /* normal startup path */
#endif /* !SIBOS_CFG_DISPLAY_ONLY_TEST_ENABLE */
}
