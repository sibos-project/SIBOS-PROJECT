#ifndef QEMU_SPLASH_BOOT_HPP_
#define QEMU_SPLASH_BOOT_HPP_

#pragma once

#include <stdint.h>
#include "esp_err.h"

/**
 * @brief Prepare the QEMU RGB framebuffer for the standalone splash test.
 *
 * This minimal backend does not initialize LVGL or any application services.
 */
esp_err_t qemu_splash_boot_init(uint16_t width, uint16_t height);

/**
 * @brief Render the native QEMU framebuffer boot splash.
 *
 * Must be called after qemu_splash_boot_init().
 */
esp_err_t qemu_splash_boot_render(const char *firmware_version);

#endif /* QEMU_SPLASH_BOOT_HPP_ */
