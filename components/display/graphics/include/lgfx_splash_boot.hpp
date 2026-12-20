#ifndef LGFX_SPLASH_BOOT_HPP_
#define LGFX_SPLASH_BOOT_HPP_

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/**
 * @brief Initialize the physical LovyanGFX panel and its backlight.
 *
 * This entry point is independent of LVGL, so it can be used by the
 * standalone boot-splash test as well as by the normal LVGL display port.
 */
void lgfx_splash_boot_init(void);

/**
 * @brief Draw the native LovyanGFX boot splash directly to the panel.
 *
 * Must be called after lgfx_splash_boot_init().
 *
 * @param firmware_version Optional application version string.
 */
void lgfx_splash_boot_render(const char *firmware_version);

/** Update the native splash without requiring LVGL to be initialized. */
void lgfx_splash_boot_update(const char *status, uint8_t progress_percent);

/**
 * @brief Control the physical LCD backlight.
 *
 * Exposed for the LVGL display port's inactivity power-save handling.
 */
esp_err_t lgfx_splash_boot_set_backlight(bool enabled);

#endif /* LGFX_SPLASH_BOOT_HPP_ */
