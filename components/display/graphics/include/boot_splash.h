#ifndef BOOT_SPLASH_H
#define BOOT_SPLASH_H

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the native display and show the pre-LVGL boot splash.
 *
 * Call before starting application services so the splash remains visible
 * while storage, Wi-Fi and the web server are initialized.
 */
esp_err_t boot_splash_init(const char *firmware_version);

/**
 * @brief Update the native splash status and monotonically increasing
 *        progress percentage. This API does not depend on LVGL.
 */
void boot_splash_update(const char *status, uint8_t progress_percent);

#ifdef __cplusplus
}
#endif

#endif /* BOOT_SPLASH_H */
