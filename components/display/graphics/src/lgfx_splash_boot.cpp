#include "project_config.h"

#include <LovyanGFX.hpp>
#include "lgfx_config.hpp"
#include "lgfx_splash_boot.hpp"

#include "driver/gpio.h"
#include "esp_log.h"

#include <stdio.h>

static const char *TAG = "lgfx_splash";

LGFX lcd;

static bool s_lcd_backlight_gpio_ready;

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

#if SIBOS_CFG_DISPLAY_ILI9341_GAMMA_PROFILE == SIBOS_DISPLAY_ILI9341_GAMMA_PROFILE_A
    ESP_LOGI(TAG, "ILI9341 gamma profile: A (original LovyanGFX baseline)");
#elif SIBOS_CFG_DISPLAY_ILI9341_GAMMA_PROFILE == SIBOS_DISPLAY_ILI9341_GAMMA_PROFILE_B
    ESP_LOGI(TAG, "ILI9341 gamma profile: B (alternative TFT_eSPI)");
#elif SIBOS_CFG_DISPLAY_ILI9341_GAMMA_PROFILE == SIBOS_DISPLAY_ILI9341_GAMMA_PROFILE_C
    ESP_LOGI(TAG, "ILI9341 gamma profile: C (experimental A-derived curve)");
#else
#error Invalid ILI9341 gamma profile selection
#endif

#if SIBOS_CFG_DISPLAY_PORT_COLOR_FORMAT_HIGH
    /*
     * The direct splash renderer uses LovyanGFX drawing primitives, but keeps
     * the same ILI9341 high-color controller setting as the regular port.
     */
    lcd.setColorDepth(24);
#else
    lcd.setColorDepth(16);
#endif

    const esp_err_t backlight_error = lgfx_splash_boot_set_backlight(true);
    if (backlight_error != ESP_OK) {
        ESP_LOGW(TAG, "Could not switch LCD backlight ON after initialization: %s",
                 esp_err_to_name(backlight_error));
    } else {
        ESP_LOGI(TAG, "LCD backlight enabled on GPIO%u (active-high)",
                 static_cast<unsigned>(BOARD_LCD_BL));
    }
}

void lgfx_splash_boot_render(const char *firmware_version)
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
    const uint32_t logo_fill = lcd.color888(27, 49, 69);
    const uint32_t accent = lcd.color888(83, 190, 222);
    const uint32_t foreground = lcd.color888(241, 246, 250);
    const uint32_t secondary = lcd.color888(157, 179, 197);
    const uint32_t progress_track = lcd.color888(48, 69, 88);

    char version_text[48];
    if (firmware_version != nullptr && firmware_version[0] != '\0') {
        snprintf(version_text, sizeof(version_text), "FIRMWARE  %s",
                 firmware_version);
    } else {
        snprintf(version_text, sizeof(version_text), "FIRMWARE BUILD");
    }
    version_text[sizeof(version_text) - 1U] = '\0';

    lcd.startWrite();
    lcd.fillScreen(background);

    /* A restrained frame gives the splash a deliberate, finished boundary. */
    lcd.drawRoundRect(8, 8, width - 16, height - 16, 10, panel_line);

    /* Use a real S glyph so the mark cannot be mistaken for a Z. */
    const int32_t logo_size = 42;
    const int32_t logo_left = center_x - logo_size / 2;
    const int32_t logo_top = logo_center_y - logo_size / 2;
    lcd.fillRoundRect(logo_left, logo_top, logo_size, logo_size, 9, logo_fill);
    lcd.drawRoundRect(logo_left, logo_top, logo_size, logo_size, 9, accent);

    lcd.setTextDatum(lgfx::middle_center);
    lcd.setFont(&fonts::Font4);
    lcd.setTextColor(accent, logo_fill);
    lcd.drawString("S", center_x, logo_center_y);

    lcd.setTextDatum(lgfx::middle_center);
    lcd.setFont(&fonts::Font4);
    lcd.setTextColor(foreground, background);
    lcd.drawString("SIBOS", center_x, title_y);

    lcd.setFont(&fonts::Font2);
    lcd.setTextColor(secondary, background);
    lcd.drawString("ESP32-S3 CONTROL SYSTEM", center_x, subtitle_y);

    lcd.drawFastHLine(width / 4, divider_y, width / 2, panel_line);

    lcd.setFont(&fonts::Font2);
    lcd.setTextColor(foreground, background);
    lcd.drawString("INITIALIZING SYSTEM", center_x, status_y);

    const int32_t progress_width = width / 2;
    const int32_t progress_height = 4;
    const int32_t progress_x = center_x - progress_width / 2;
    lcd.fillRoundRect(progress_x, progress_y, progress_width,
                      progress_height, 2, progress_track);
    lcd.fillRoundRect(progress_x, progress_y, progress_width / 3,
                      progress_height, 2, accent);

    lcd.setFont(&fonts::Font0);
    lcd.setTextColor(secondary, background);
    lcd.drawString(version_text, center_x, version_y);

    lcd.endWrite();
    ESP_LOGI(TAG, "Native LovyanGFX boot splash rendered (%ldx%ld)",
             static_cast<long>(width), static_cast<long>(height));
}
