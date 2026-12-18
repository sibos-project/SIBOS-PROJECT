#include "qemu_lgfx.hpp"
#include "project_config.h"

#include "esp_log.h"
#include "esp_lcd_qemu_rgb.h"

static const char *TAG = "qemu_lgfx";

LGFX_Sprite qemu;

esp_err_t qemu_lgfx_attach_framebuffer(void *framebuffer,
                                       uint16_t width,
                                       uint16_t height)
{
    if (framebuffer == nullptr || width == 0U || height == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    if (qemu.getBuffer() != nullptr) {
        qemu.deleteSprite();
    }

    /*
     * Match the QEMU panel's native memory layout. In particular, ordinary
     * LovyanGFX RGB565 is byte-swapped for bus output; QEMU needs native RGB565.
     */
#if SIBOS_CFG_DISPLAY_PORT_COLOR_FORMAT_HIGH
    qemu.setColorDepth(lgfx::color_depth_t::argb8888_4Byte);
#else
    qemu.setColorDepth(lgfx::color_depth_t::rgb565_nonswapped);
#endif

    qemu.setBuffer(framebuffer, width, height);
    qemu.setRotation(0);

    if (qemu.getBuffer() != framebuffer ||
        qemu.width() != width ||
        qemu.height() != height) {
        ESP_LOGE(TAG, "LovyanGFX framebuffer attachment did not match %ux%u",
                 static_cast<unsigned>(width),
                 static_cast<unsigned>(height));
        qemu.deleteSprite();
        return ESP_ERR_INVALID_STATE;
    }

#if SIBOS_CFG_DISPLAY_PORT_COLOR_FORMAT_HIGH
    ESP_LOGI(TAG, "LovyanGFX QEMU sprite attached (%ux%u, ARGB8888)",
             static_cast<unsigned>(width),
             static_cast<unsigned>(height));
#else
    ESP_LOGI(TAG, "LovyanGFX QEMU sprite attached (%ux%u, native RGB565)",
             static_cast<unsigned>(width),
             static_cast<unsigned>(height));
#endif

    return ESP_OK;
}

esp_err_t qemu_lgfx_present(esp_lcd_panel_handle_t panel)
{
    if (panel == nullptr || qemu.getBuffer() == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_lcd_rgb_qemu_refresh(panel);
}
