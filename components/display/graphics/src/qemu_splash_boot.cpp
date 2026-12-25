#include "project_config.h"
#include "sibos_pixel.h"
/* #include "lgfx_splash_boot.hpp" // <- LGFX only */
/* #include "lgfx_config.hpp"      // <- LGFX only */
/* #include <LovyanGFX.hpp> // supplied by qemu_lgfx.hpp */
#include "qemu_splash_boot.hpp"
#include "qemu_lgfx.hpp"
/* #include "driver/gpio.h"        // <- LGFX only */
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_qemu_rgb.h"
#include "esp_log.h"
#include <stdio.h>

/* ============================================================
 * 1. Backend configuration
 * ============================================================ */
#if SIBOS_CFG_DISPLAY_PORT_COLOR_FORMAT_HIGH
static constexpr esp_lcd_rgb_qemu_bpp_t QEMU_PANEL_BPP = RGB_QEMU_BPP_32;
#else
static constexpr esp_lcd_rgb_qemu_bpp_t QEMU_PANEL_BPP = RGB_QEMU_BPP_16;
#endif
/* static constexpr uint8_t LGFX_SPLASH_COLOR_DEPTH = ...; // LGFX only */

/* ============================================================
 * 2. Backend state
 * ============================================================ */
static const char *TAG = "qemu_splash";
/* extern LGFX_Sprite qemu; // declared and defined by qemu_lgfx.cpp */
/* static bool s_lcd_backlight_gpio_ready; // <- LGFX only */
static esp_lcd_panel_handle_t s_qemu_panel;
static void *s_qemu_framebuffer;
static uint16_t s_qemu_width;
static uint16_t s_qemu_height;

/* ============================================================
 * 3. Shared splash drawing
 * Keep this function line-for-line aligned with its counterpart.
 * ============================================================ */
static void splash_draw(const char *firmware_version)
{
    const int32_t width = qemu.width();
    const int32_t height = qemu.height();
    if (width < 160 || height < 120) {
        ESP_LOGW(TAG, "Skipping boot splash: invalid panel size %ldx%ld",
                 static_cast<long>(width), static_cast<long>(height));
        return;
    }

    const int32_t center_x = width / 2;
    const int32_t content_shift_y = height / 30;  // 8 px on the 320x240 panel.
    const int32_t logo_center_y = height * 23 / 100 - content_shift_y;
    const int32_t title_y = height * 46 / 100 - content_shift_y;
    const int32_t subtitle_y = height * 58 / 100 - content_shift_y;
    const int32_t divider_y = height * 68 / 100 - content_shift_y;
    const int32_t status_y = height * 77 / 100 - content_shift_y;
    const int32_t progress_y = height * 86 / 100 - content_shift_y;
    const int32_t version_y = height * 94 / 100 - content_shift_y;

    const uint32_t background = qemu.color888(18, 31, 46);
    const uint32_t panel_line = qemu.color888(47, 67, 87);
    const uint32_t accent = qemu.color888(83, 190, 222);
    const uint32_t foreground = qemu.color888(241, 246, 250);
    const uint32_t secondary = qemu.color888(157, 179, 197);
    const uint32_t progress_track = qemu.color888(48, 69, 88);

    char version_text[48];
    if (firmware_version != nullptr && firmware_version[0] != '\0') {
        snprintf(version_text, sizeof(version_text), "FIRMWARE  %.37s",
                 firmware_version);
    } else {
        snprintf(version_text, sizeof(version_text), "FIRMWARE BUILD");
    }
    version_text[sizeof(version_text) - 1U] = '\0';

    qemu.startWrite();
    qemu.fillScreen(background);

    /* A restrained frame gives the splash a deliberate, finished boundary. */
    qemu.drawRoundRect(8, 8, width - 16, height - 16, 10, panel_line);

    /* Draw the alpha-corrected raw ARGB8888 logo over the splash background. */
    const int32_t logo_left = center_x - SIBOS_PIXEL_WIDTH / 2;
    const int32_t logo_top = logo_center_y - SIBOS_PIXEL_HEIGHT / 2;
    const auto *logo_pixels =
        reinterpret_cast<const lgfx::argb8888_t *>(sibos_pixel_map);
    qemu.pushImage(logo_left, logo_top, SIBOS_PIXEL_WIDTH, SIBOS_PIXEL_HEIGHT,
                       logo_pixels);

    qemu.setTextDatum(lgfx::middle_center);
    qemu.setFont(&fonts::Font4);
    qemu.setTextColor(foreground, background);
    qemu.drawString("SIBOS", center_x, title_y);

    /*
     * The *_first profiles retain the original RLE Font2 subtitle. Later
     * profiles use FreeSansBold9pt7b as the newer GFX-font sample.
     */
#if CONFIG_DISPLAY_SPLASH_USE_ORIGINAL_FONTS
    qemu.setFont(&fonts::Font2);
#else
    qemu.setFont(&fonts::FreeSansBold9pt7b);
#endif
    qemu.setTextColor(secondary, background);
    qemu.drawString("ESP32-S3 CONTROL SYSTEM", center_x, subtitle_y);

    qemu.drawFastHLine(width / 4, divider_y, width / 2, panel_line);

    qemu.setFont(&fonts::Font2);
    qemu.setTextColor(foreground, background);
    qemu.drawString("INITIALIZING DISPLAY", center_x, status_y);

    const int32_t progress_width = width / 2;
    const int32_t progress_height = 4;
    const int32_t progress_x = center_x - progress_width / 2;
    qemu.fillRoundRect(progress_x, progress_y, progress_width,
                         progress_height, 2, progress_track);
    qemu.fillRoundRect(progress_x, progress_y, progress_width * 5 / 100,
                         progress_height, 2, accent);

    qemu.setFont(&fonts::Font0);
    qemu.setTextColor(secondary, background);
    qemu.drawString(version_text, center_x, version_y);

    qemu.endWrite();
    /* lcd.endWrite(); // <- physical LovyanGFX has its own device */
    /* qemu_lgfx_present(s_qemu_panel); // <- QEMU presents after drawing */
}

/* ============================================================
 * 4. Backend-specific initialization
 * ============================================================ */
/* QEMU owns the virtual RGB panel and its framebuffer. */

esp_err_t qemu_splash_boot_init(uint16_t width, uint16_t height)
{
    if (width < 160U || height < 120U) {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_qemu_panel != nullptr) {
        return (s_qemu_width == width && s_qemu_height == height)
                   ? ESP_OK
                   : ESP_ERR_INVALID_STATE;
    }

    const esp_lcd_rgb_qemu_config_t panel_config = {
        .width = width,
        .height = height,
        .bpp = QEMU_PANEL_BPP,
    };

    esp_lcd_panel_handle_t panel = nullptr;
    esp_err_t error = esp_lcd_new_rgb_qemu(&panel_config, &panel);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Could not create QEMU RGB panel: %s",
                 esp_err_to_name(error));
        return error;
    }

    error = esp_lcd_panel_reset(panel);
    if (error == ESP_OK) {
        error = esp_lcd_panel_init(panel);
    }
    /* lcd.init(); // <- physical LovyanGFX initializes its panel here */
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "QEMU panel initialization failed: %s",
                 esp_err_to_name(error));
        (void)esp_lcd_panel_del(panel);
        return error;
    }

    void *framebuffer = nullptr;
    error = esp_lcd_rgb_qemu_get_frame_buffer(panel, &framebuffer);
    if (error != ESP_OK || framebuffer == nullptr) {
        ESP_LOGE(TAG, "Could not access QEMU host framebuffer: %s",
                 esp_err_to_name(error));
        (void)esp_lcd_panel_del(panel);
        return error != ESP_OK ? error : ESP_ERR_INVALID_STATE;
    }

    error = qemu_lgfx_attach_framebuffer(framebuffer, width, height);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Could not attach LovyanGFX to the QEMU framebuffer: %s",
                 esp_err_to_name(error));
        (void)esp_lcd_panel_del(panel);
        return error;
    }

    s_qemu_panel = panel;
    s_qemu_framebuffer = framebuffer;
    s_qemu_width = width;
    s_qemu_height = height;

#if SIBOS_CFG_DISPLAY_PORT_COLOR_FORMAT_HIGH  // qemu.setColorDepth(LGFX_SPLASH_COLOR_DEPTH); equivalent
    ESP_LOGI(TAG, "QEMU splash ready (%ux%u, ARGB8888)",
             static_cast<unsigned>(width),
             static_cast<unsigned>(height));
#else
    ESP_LOGI(TAG, "QEMU splash ready (%ux%u, RGB565)",
             static_cast<unsigned>(width),
             static_cast<unsigned>(height));
#endif

    /* lcd_backlight_gpio_init(); // <- LGFX only */
    return ESP_OK;
}

/* Physical backend owns lgfx_splash_boot_set_backlight(). */
/* esp_err_t lgfx_splash_boot_set_backlight(bool enabled); */

/* ============================================================
 * 5. Public splash rendering API
 * ============================================================ */
esp_err_t qemu_splash_boot_render(const char *firmware_version)
{
    if (s_qemu_panel == nullptr || s_qemu_framebuffer == nullptr ||
        qemu.getBuffer() == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }

    splash_draw(firmware_version);
    ESP_LOGI(TAG, "QEMU boot splash drawing complete");
    return qemu_lgfx_present(s_qemu_panel);
}

/* Physical backend owns lgfx_splash_boot_render() and returns void. */

