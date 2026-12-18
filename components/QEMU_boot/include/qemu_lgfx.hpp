#ifndef QEMU_LGFX_HPP_
#define QEMU_LGFX_HPP_

#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "esp_lcd_panel_ops.h"

/*
 * Reuse LovyanGFX's software renderer for the QEMU framebuffer.
 * This is an LGFX_Sprite, not a physical panel or SPI display.
 */
#ifndef LGFX_USE_V1
#define LGFX_USE_V1
#endif
#include <LovyanGFX.hpp>

extern LGFX_Sprite qemu;

/**
 * @brief Attach the existing QEMU framebuffer to the LovyanGFX sprite.
 *
 * The QEMU framebuffer remains owned by esp_lcd_qemu_rgb. LGFX_Sprite only
 * draws into that memory; it does not allocate or take ownership of it.
 */
esp_err_t qemu_lgfx_attach_framebuffer(void *framebuffer,
                                       uint16_t width,
                                       uint16_t height);

/**
 * @brief Present the framebuffer through the QEMU RGB panel.
 *
 * The equivalent physical LovyanGFX operation is lcd.endWrite().
 */
esp_err_t qemu_lgfx_present(esp_lcd_panel_handle_t panel);

#endif /* QEMU_LGFX_HPP_ */
