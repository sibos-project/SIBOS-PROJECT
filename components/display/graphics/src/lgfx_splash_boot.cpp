#include "project_config.h"
#include "sibos_pixel.h"
#include "lgfx_splash_boot.hpp"
#include "lgfx_config.hpp"
#include <LovyanGFX.hpp>
/* #include "qemu_splash_boot.hpp" // <- QEMU only */
/* #include "qemu_lgfx.hpp"        // <- QEMU only */
#include "driver/gpio.h"
/* #include "esp_lcd_panel_ops.h"  // <- QEMU only */
/* #include "esp_lcd_qemu_rgb.h"   // <- QEMU only */
#include "esp_log.h"
#include <stdio.h>
#include <string.h>

/* ============================================================
 * 1. Backend configuration
 * ============================================================ */
#if SIBOS_CFG_DISPLAY_PORT_COLOR_FORMAT_HIGH
static constexpr uint8_t LGFX_SPLASH_COLOR_DEPTH = 24;
#else
static constexpr uint8_t LGFX_SPLASH_COLOR_DEPTH = 16;
#endif
/* static constexpr esp_lcd_rgb_qemu_bpp_t QEMU_PANEL_BPP = ...; // QEMU only */

/* ============================================================
 * 2. Backend state
 * ============================================================ */
static const char *TAG = "lgfx_splash";
static char s_splash_firmware_version[48];
static char s_splash_status[48];
static uint8_t s_splash_progress;
static bool s_splash_rendered;
LGFX lcd;
static bool s_lcd_backlight_gpio_ready;
/* static esp_lcd_panel_handle_t s_qemu_panel; // <- QEMU only */
/* static void *s_qemu_framebuffer;            // <- QEMU only */
/* static uint16_t s_qemu_width;               // <- QEMU only */
/* static uint16_t s_qemu_height;              // <- QEMU only */

/* ============================================================
 * 3. Shared splash drawing
 * Keep this function line-for-line aligned with its counterpart.
 * ============================================================ */
static void splash_draw_full(const char *firmware_version,
                         const char *status,
                         uint8_t progress_percent)
{
    const int32_t width = lcd.width();
    const int32_t height = lcd.height();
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

    const uint32_t background = lcd.color888(18, 31, 46);
    const uint32_t panel_line = lcd.color888(47, 67, 87);
    const uint32_t accent = lcd.color888(83, 190, 222);
    const uint32_t foreground = lcd.color888(241, 246, 250);
    const uint32_t secondary = lcd.color888(157, 179, 197);
    const uint32_t progress_track = lcd.color888(48, 69, 88);

    char version_text[48];
    if (firmware_version != nullptr && firmware_version[0] != '\0') {
        snprintf(version_text, sizeof(version_text), "FIRMWARE  %.37s",
                 firmware_version);
    } else {
        snprintf(version_text, sizeof(version_text), "FIRMWARE BUILD");
    }
    version_text[sizeof(version_text) - 1U] = '\0';

    lcd.startWrite();
    lcd.fillScreen(background);

    /* A restrained frame gives the splash a deliberate, finished boundary. */
    lcd.drawRoundRect(8, 8, width - 16, height - 16, 10, panel_line);

    /* Draw the alpha-corrected raw ARGB8888 logo over the splash background. */
    const int32_t logo_left = center_x - SIBOS_PIXEL_WIDTH / 2;
    const int32_t logo_top = logo_center_y - SIBOS_PIXEL_HEIGHT / 2;
    const auto *logo_pixels =
        reinterpret_cast<const lgfx::argb8888_t *>(sibos_pixel_map);
    lcd.pushImage(logo_left, logo_top, SIBOS_PIXEL_WIDTH, SIBOS_PIXEL_HEIGHT,
                       logo_pixels);

    lcd.setTextDatum(lgfx::middle_center);
    lcd.setFont(&fonts::Font4);
    lcd.setTextColor(foreground, background);
    lcd.drawString("SIBOS", center_x, title_y);

    /*
     * The *_first profiles retain the original RLE Font2 subtitle. Later
     * profiles use FreeSansBold9pt7b as the newer GFX-font sample.
     */
#if CONFIG_DISPLAY_SPLASH_USE_ORIGINAL_FONTS
    lcd.setFont(&fonts::Font2);
#else
    lcd.setFont(&fonts::FreeSansBold9pt7b);
#endif
    lcd.setTextColor(secondary, background);
    lcd.drawString("ESP32-S3 CONTROL SYSTEM", center_x, subtitle_y);

    lcd.drawFastHLine(width / 4, divider_y, width / 2, panel_line);

    lcd.setFont(&fonts::Font2);
    lcd.setTextColor(foreground, background);
    lcd.drawString(status != nullptr ? status : "INITIALIZING SYSTEM",
                   center_x, status_y);

    const int32_t progress_width = width / 2;
    const int32_t progress_height = 4;
    const int32_t progress_x = center_x - progress_width / 2;
    lcd.fillRoundRect(progress_x, progress_y, progress_width,
                         progress_height, 2, progress_track);
    const int32_t progress_fill_width =
        progress_width * static_cast<int32_t>(progress_percent > 100U ? 100U : progress_percent) / 100;
    if (progress_fill_width > 0) {
        lcd.fillRoundRect(progress_x, progress_y, progress_fill_width,
                          progress_height, 2, accent);
    }

    lcd.setFont(&fonts::Font0);
    lcd.setTextColor(secondary, background);
    lcd.drawString(version_text, center_x, version_y);

    lcd.endWrite();
    /* qemu.endWrite(); // <- QEMU has its own sprite */
    /* qemu_lgfx_present(s_qemu_panel); // <- QEMU presents after drawing */
}

/*
 * Subsequent updates touch only the status text bounds and newly-added
 * progress pixels. The logo, frame, background, and progress track are
 * intentionally left untouched after the first frame.
 */
static void splash_update_regions(const char *status, uint8_t progress_percent)
{
    const int32_t width = lcd.width();
    const int32_t height = lcd.height();
    if (!s_splash_rendered || width < 160 || height < 120) {
        return;
    }

    const int32_t center_x = width / 2;
    const int32_t content_shift_y = height / 30;
    const int32_t status_y = height * 77 / 100 - content_shift_y;
    const int32_t progress_y = height * 86 / 100 - content_shift_y;

    const uint32_t background = lcd.color888(18, 31, 46);
    const uint32_t accent = lcd.color888(83, 190, 222);
    const uint32_t foreground = lcd.color888(241, 246, 250);

    char next_status[sizeof(s_splash_status)];
    snprintf(next_status, sizeof(next_status), "%s",
             status != nullptr ? status : "INITIALIZING SYSTEM");
    next_status[sizeof(next_status) - 1U] = '\0';

    if (progress_percent > 100U) {
        progress_percent = 100U;
    }
    if (progress_percent < s_splash_progress) {
        progress_percent = s_splash_progress;
    }

    const bool status_changed = strcmp(next_status, s_splash_status) != 0;
    const int32_t progress_width = width / 2;
    const int32_t progress_x = center_x - progress_width / 2;
    const int32_t old_fill_width =
        progress_width * static_cast<int32_t>(s_splash_progress) / 100;
    const int32_t new_fill_width =
        progress_width * static_cast<int32_t>(progress_percent) / 100;
    const bool progress_changed = new_fill_width > old_fill_width;

    if (!status_changed && !progress_changed) {
        return;
    }

    lcd.startWrite();

    if (status_changed) {
        lcd.setFont(&fonts::Font2);
        lcd.setTextDatum(lgfx::middle_center);
        const int32_t old_text_width = lcd.textWidth(s_splash_status);
        const int32_t new_text_width = lcd.textWidth(next_status);
        int32_t clear_width =
            (old_text_width > new_text_width ? old_text_width : new_text_width) + 8;
        if (clear_width > width - 32) {
            clear_width = width - 32;
        }

        lcd.fillRect(center_x - clear_width / 2, status_y - 10,
                     clear_width, 20, background);
        lcd.setTextColor(foreground, background);
        lcd.drawString(next_status, center_x, status_y);
    }

    if (progress_changed) {
        /* Overlap by the corner radius so each append retains a rounded tip. */
        const int32_t append_start = old_fill_width > 2
                                         ? old_fill_width - 2
                                         : 0;
        lcd.fillRoundRect(progress_x + append_start, progress_y,
                          new_fill_width - append_start, 4, 2, accent);
    }

    lcd.endWrite();

    if (status_changed) {
        snprintf(s_splash_status, sizeof(s_splash_status), "%s", next_status);
    }
    s_splash_progress = progress_percent;
}

/* ============================================================
 * 4. Backend-specific initialization
 * ============================================================ */
static esp_err_t lcd_backlight_gpio_init(void)
{
    gpio_config_t config = {};
    config.pin_bit_mask = 1ULL << static_cast<uint32_t>(BOARD_LCD_BL);
    config.mode = GPIO_MODE_OUTPUT;
    config.pull_up_en = GPIO_PULLUP_DISABLE;
    config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    config.intr_type = GPIO_INTR_DISABLE;

    esp_err_t error = gpio_config(&config);
    if (error != ESP_OK) {
        return error;
    }

    s_lcd_backlight_gpio_ready = true;
    error = gpio_set_level(BOARD_LCD_BL, 0);
    if (error != ESP_OK) {
        s_lcd_backlight_gpio_ready = false;
    }
    return error;
}

esp_err_t lgfx_splash_boot_set_backlight(bool enabled)
{
    if (!s_lcd_backlight_gpio_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    return gpio_set_level(BOARD_LCD_BL, enabled ? 1 : 0);
}

void lgfx_splash_boot_init(void)
{
    /* Keep the backlight off while the controller is being initialized. */
    const esp_err_t backlight_init_error = lcd_backlight_gpio_init();
    if (backlight_init_error != ESP_OK) {
        ESP_LOGE(TAG, "Could not initialize LCD backlight GPIO%u: %s",
                 static_cast<unsigned>(BOARD_LCD_BL),
                 esp_err_to_name(backlight_init_error));
    }

    lcd.init();
    /* esp_lcd_panel_init(panel); // <- QEMU initializes its panel here */

#if SIBOS_CFG_DISPLAY_ILI9341_GAMMA_PROFILE == SIBOS_DISPLAY_ILI9341_GAMMA_PROFILE_A
    ESP_LOGI(TAG, "ILI9341 gamma profile: A (original LovyanGFX baseline)");
#elif SIBOS_CFG_DISPLAY_ILI9341_GAMMA_PROFILE == SIBOS_DISPLAY_ILI9341_GAMMA_PROFILE_B
    ESP_LOGI(TAG, "ILI9341 gamma profile: B (alternative TFT_eSPI)");
#elif SIBOS_CFG_DISPLAY_ILI9341_GAMMA_PROFILE == SIBOS_DISPLAY_ILI9341_GAMMA_PROFILE_C
    ESP_LOGI(TAG, "ILI9341 gamma profile: C (experimental A-derived curve)");
#else
#error Invalid ILI9341 gamma profile selection
#endif

/* #if SIBOS_CFG_DISPLAY_PORT_COLOR_FORMAT_HIGH  // qemu.setColorDepth(LGFX_SPLASH_COLOR_DEPTH); equivalent
 *     ESP_LOGI(TAG, "QEMU splash ready (%ux%u, ARGB8888)",
 *              static_cast<unsigned>(width),
 *              static_cast<unsigned>(height));
 * #else
 *     ESP_LOGI(TAG, "QEMU splash ready (%ux%u, RGB565)",
 *              static_cast<unsigned>(width),
 *              static_cast<unsigned>(height));
 * #endif
 */

    lcd.setColorDepth(LGFX_SPLASH_COLOR_DEPTH);

    const esp_err_t backlight_error = lgfx_splash_boot_set_backlight(true);
    if (backlight_error != ESP_OK) {
        ESP_LOGW(TAG, "Could not switch LCD backlight ON after initialization: %s",
                 esp_err_to_name(backlight_error));
    } else {
        ESP_LOGI(TAG, "LCD backlight enabled on GPIO%u (active-high)",
                 static_cast<unsigned>(BOARD_LCD_BL));
    }
}

/* QEMU backend has no backlight GPIO or ILI9341 gamma setup. */
/* esp_err_t qemu_splash_boot_init(uint16_t width, uint16_t height); */

/* ============================================================
 * 5. Public splash rendering API
 * ============================================================ */
void lgfx_splash_boot_render(const char *firmware_version)
{
    if (lcd.width() < 160 || lcd.height() < 120) { return; }

    snprintf(s_splash_firmware_version, sizeof(s_splash_firmware_version),
             "%s", firmware_version != nullptr ? firmware_version : "");
    s_splash_firmware_version[sizeof(s_splash_firmware_version) - 1U] = '\0';
    snprintf(s_splash_status, sizeof(s_splash_status), "%s", "INITIALIZING DISPLAY");
    s_splash_progress = 5U;
    splash_draw_full(s_splash_firmware_version, s_splash_status, s_splash_progress);
    s_splash_rendered = true;
    ESP_LOGI(TAG, "Native LovyanGFX boot splash rendered (%ldx%ld)",
             static_cast<long>(lcd.width()),
             static_cast<long>(lcd.height()));

    /* return qemu_lgfx_present(s_qemu_panel); // <- QEMU returns this */
}

void lgfx_splash_boot_update(const char *status, uint8_t progress_percent)
{
    if (lcd.width() < 160 || lcd.height() < 120) {
        return;
    }

    splash_update_regions(status, progress_percent);
}

/* QEMU backend owns qemu_splash_boot_render() and returns presentation status. */
