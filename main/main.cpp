#include "project_config.h"

#if SIBOS_CFG_LGFX_SPLASH_BOOT_TEST_MODE

#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_log.h"

#if CONFIG_DISPLAY_PORT_BACKEND_QEMU
#include "qemu_splash_boot.hpp"
#else
#include "lgfx_splash_boot.hpp"
#endif

static const char *TAG = "main";

extern "C" void app_main(void)
{
    const esp_app_desc_t *app_desc = esp_app_get_description();
    const char *firmware_version =
        app_desc != nullptr ? app_desc->version : nullptr;

#if CONFIG_DISPLAY_PORT_BACKEND_QEMU
    ESP_LOGI(TAG, "Starting standalone QEMU framebuffer boot-splash test");
    const esp_err_t init_error = qemu_splash_boot_init(
        CONFIG_DISPLAY_PORT_H_RES, CONFIG_DISPLAY_PORT_V_RES);
    if (init_error != ESP_OK) {
        ESP_LOGE(TAG, "QEMU splash framebuffer initialization failed: %s",
                 esp_err_to_name(init_error));
        return;
    }
    const esp_err_t render_error = qemu_splash_boot_render(firmware_version);
    if (render_error != ESP_OK) {
        ESP_LOGE(TAG, "QEMU splash rendering failed: %s",
                 esp_err_to_name(render_error));
        return;
    }
#else
    ESP_LOGI(TAG, "Starting standalone LovyanGFX boot-splash test");
    lgfx_splash_boot_init();
    lgfx_splash_boot_render(firmware_version);
#endif

    ESP_LOGI(TAG,
             "Boot splash is active; LVGL and all application services are skipped");
}

#else

#include "core0_task.h"
#include "core1_task.h"
#include "boot_splash.h"

#include "esp_app_desc.h"
#include "esp_log.h"
#if SIBOS_CFG_WEB_SERVER_ENABLE
#include "web_ota.h"
#endif
#include "storage_manager.h"
#if SIBOS_CFG_STORAGE_DIAGNOSTIC_SD_EARLY_MOUNT
#include "esp_heap_caps.h"
#endif
#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
#include "sd_card.h"
#endif
#include "sys_mon.h"
#include "console/terminal_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "main";

#if SIBOS_CFG_STORAGE_DIAGNOSTIC_SD_EARLY_MOUNT
static void log_sd_early_diag_heap(const char *stage)
{
    const uint32_t dma_caps = MALLOC_CAP_DMA;
    const uint32_t internal_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG,
             "SD EARLY DIAG %s: DMA free=%u largest=%u minimum=%u; "
             "internal free=%u largest=%u",
             stage,
             (unsigned)heap_caps_get_free_size(dma_caps),
             (unsigned)heap_caps_get_largest_free_block(dma_caps),
             (unsigned)heap_caps_get_minimum_free_size(dma_caps),
             (unsigned)heap_caps_get_free_size(internal_caps),
             (unsigned)heap_caps_get_largest_free_block(internal_caps));
}

static void enable_sd_early_diag_logs(void)
{
    /* These component logs expose the exact command that times out. */
    esp_log_level_set("sdmmc_init", ESP_LOG_DEBUG);
    esp_log_level_set("sdmmc_cmd", ESP_LOG_VERBOSE);
    esp_log_level_set("sdspi_host", ESP_LOG_VERBOSE);
    esp_log_level_set("sdmmc_req", ESP_LOG_DEBUG);
    esp_log_level_set("vfs_fat_sdmmc", ESP_LOG_DEBUG);
}
#endif

extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "Starting lvgl_wifi");

    const esp_app_desc_t *app_desc = esp_app_get_description();
    const char *firmware_version =
        app_desc != nullptr ? app_desc->version : nullptr;
    const esp_err_t splash_error = boot_splash_init(firmware_version);
    if (splash_error != ESP_OK) {
        ESP_LOGW(TAG, "Native boot splash initialization failed: %s",
                 esp_err_to_name(splash_error));
    }

#if SIBOS_CFG_DISPLAY_ONLY_TEST_ENABLE
    ESP_LOGW(TAG, "DISPLAY-ONLY TEST: skipping storage, log capture and optional services");
#else
    /* Start application log capture before initializing shared services. */
    boot_splash_update("PREPARING SYSTEM", 8U);
    (void)terminal_log_capture_init();

#if SIBOS_CFG_WEB_SERVER_ENABLE
    /* Detect the first boot of a new OTA image before startup services run. */
    const esp_err_t ota_monitor_error = web_ota_startup_monitor_start();
    if (ota_monitor_error != ESP_OK && ota_monitor_error != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "OTA startup validation monitor did not start: %s",
                 esp_err_to_name(ota_monitor_error));
    }
#endif

    /* Initialize shared internal-flash/SD infrastructure before any storage users. */
    boot_splash_update("PREPARING STORAGE", 12U);
    const esp_err_t storage_init_error = storage_manager_init();
    if (storage_init_error != ESP_OK) {
        ESP_LOGE(TAG, "Storage manager initialization failed: %s",
                 esp_err_to_name(storage_init_error));
    }
    boot_splash_update(
        storage_init_error == ESP_OK ? "STORAGE READY" : "STORAGE DEGRADED",
        20U);
#if SIBOS_CFG_WEB_SERVER_ENABLE
    web_ota_startup_report_storage_ready(
        storage_init_error == ESP_OK && storage_manager_flash_is_mounted());
#endif

#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
    /* Reserve the SD sector bounce buffer in DMA-capable PSRAM, preserving internal DMA RAM for Wi-Fi. */
    boot_splash_update("PREPARING SD CARD", 22U);
    const esp_err_t sd_dma_prepare_error = sd_card_prepare();
    if (sd_dma_prepare_error != ESP_OK) {
        ESP_LOGE(TAG, "Early SD DMA buffer reservation failed: %s",
                 esp_err_to_name(sd_dma_prepare_error));
    }
#if !SIBOS_CFG_STORAGE_DIAGNOSTIC_SD_EARLY_MOUNT
    /*
     * Mount while internal DMA RAM is still plentiful, before Wi-Fi/HTTP/LVGL
     * allocate their runtime buffers and task stacks. This is a normal mount
     * attempt: failures retain the storage manager's ordinary retry schedule.
     */
    if (storage_init_error == ESP_OK && sd_dma_prepare_error == ESP_OK) {
        const esp_err_t sd_boot_mount_error = storage_manager_sd_ensure_mounted();
        if (sd_boot_mount_error == ESP_OK) {
            ESP_LOGI(TAG, "SD card mounted during pre-network startup");
        } else {
            ESP_LOGW(TAG,
                     "Pre-network SD mount was unavailable (%s); normal retries remain enabled",
                     esp_err_to_name(sd_boot_mount_error));
        }
    }
#endif
#endif

#if SIBOS_CFG_STORAGE_DIAGNOSTIC_SD_EARLY_MOUNT
    enable_sd_early_diag_logs();
    log_sd_early_diag_heap("before mount (Wi-Fi/HTTP/LVGL/device monitor not started)");
    const esp_err_t sd_early_mount_error = storage_manager_sd_early_mount();
    ESP_LOGI(TAG, "SD EARLY DIAG RESULT: %s; mounted=%s",
             esp_err_to_name(sd_early_mount_error),
             storage_manager_sd_is_mounted() ? "yes" : "no");
    log_sd_early_diag_heap("after early mount attempt");
#endif /* SIBOS_CFG_STORAGE_DIAGNOSTIC_SD_EARLY_MOUNT */
#endif /* !SIBOS_CFG_DISPLAY_ONLY_TEST_ENABLE */

#if SIBOS_CFG_DISPLAY_ONLY_TEST_ENABLE
    boot_splash_update("STARTING DISPLAY TASK", 28U);
    ESP_LOGI(TAG, "Starting display-only Core 1 task immediately (no service settling delay)");
    xTaskCreatePinnedToCore(core0_task, "core0_task", SYS_MON_CORE0_TASK_STACK_SIZE_BYTES, NULL, 5, NULL, 0);
#elif defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_ONLY) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_ONLY
    ESP_LOGW(TAG, "Starting diagnostic: Core 0 Wi-Fi manager + HTTP server only");
    xTaskCreatePinnedToCore(core0_task, "core0_task", SYS_MON_CORE0_TASK_STACK_SIZE_BYTES, NULL, 5, NULL, 0);
#elif defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_ONLY) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_ONLY
    ESP_LOGW(TAG, "Starting diagnostic: production Wi-Fi + HTTP; Core 1 UI starts after network initialization");
    /* core0_task creates Core 1 after Wi-Fi/HTTP startup and the settling delay. */
    xTaskCreatePinnedToCore(core0_task, "core0_task", SYS_MON_CORE0_TASK_STACK_SIZE_BYTES, NULL, 5, NULL, 0);
#elif defined(SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_DELAYED) && SIBOS_CFG_WIFI_MANAGER_DIAGNOSTIC_WIFI_WEB_UI_DELAYED
    ESP_LOGW(TAG, "Starting diagnostic: production Wi-Fi + HTTP first; LVGL/Core 1 starts afterward");
    xTaskCreatePinnedToCore(core0_task, "core0_task", SYS_MON_CORE0_TASK_STACK_SIZE_BYTES, NULL, 5, NULL, 0);
#else
    boot_splash_update("STARTING CORE 0 SERVICES", 28U);
    /*
     * Core 0 initializes Wi-Fi and HTTP before creating the display task.
     * This keeps radio/network startup from overlapping LVGL/display startup.
     */
    xTaskCreatePinnedToCore(core0_task, "core0_task", SYS_MON_CORE0_TASK_STACK_SIZE_BYTES, NULL, 5, NULL, 0);
#endif
}

#endif /* SIBOS_CFG_LGFX_SPLASH_BOOT_TEST_MODE */
