#include "project_config.h"
#include "sibos_pixel.h"
#include "qemu_lgfx.hpp"  // Must precede any direct LovyanGFX include.
#include "qemu_disp_driver.hpp"

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lcd_qemu_rgb.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "qemu_disp";

static esp_lcd_panel_handle_t s_qemu_panel;
static void *s_qemu_framebuffer;
static size_t s_qemu_framebuffer_size;
static uint16_t s_qemu_width;
static uint16_t s_qemu_height;
static bool s_display_power_save;
static char s_boot_splash_firmware_version[48];
static char s_boot_splash_status[48];
static uint8_t s_boot_splash_progress;
static bool s_boot_splash_rendered;
static uint8_t *s_boot_splash_patch_buffer;
static size_t s_boot_splash_patch_buffer_size;

#if SIBOS_CFG_DISPLAY_PORT_COLOR_FORMAT_HIGH
static constexpr esp_lcd_rgb_qemu_bpp_t QEMU_PANEL_BPP = RGB_QEMU_BPP_32;
static constexpr lv_color_format_t QEMU_COLOR_FORMAT = LV_COLOR_FORMAT_ARGB8888;
static constexpr const char *QEMU_COLOR_FORMAT_NAME = "ARGB8888";
#else
static constexpr esp_lcd_rgb_qemu_bpp_t QEMU_PANEL_BPP = RGB_QEMU_BPP_16;
static constexpr lv_color_format_t QEMU_COLOR_FORMAT = LV_COLOR_FORMAT_RGB565;
static constexpr const char *QEMU_COLOR_FORMAT_NAME = "RGB565";
#endif

static esp_err_t qemu_panel_prepare(uint16_t h_res, uint16_t v_res)
{
    if (h_res == 0U || v_res == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_qemu_panel != NULL) {
        return (s_qemu_width == h_res && s_qemu_height == v_res)
                   ? ESP_OK
                   : ESP_ERR_INVALID_STATE;
    }

    const esp_lcd_rgb_qemu_config_t panel_config = {
        .width = h_res,
        .height = v_res,
        .bpp = QEMU_PANEL_BPP,
    };

    esp_lcd_panel_handle_t panel = NULL;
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
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "QEMU panel reset/initialization failed: %s",
                 esp_err_to_name(error));
        (void)esp_lcd_panel_del(panel);
        return error;
    }

    void *framebuffer = NULL;
    error = esp_lcd_rgb_qemu_get_frame_buffer(panel, &framebuffer);
    if (error != ESP_OK || framebuffer == NULL) {
        ESP_LOGE(TAG, "Could not access QEMU host framebuffer: %s",
                 esp_err_to_name(error));
        (void)esp_lcd_panel_del(panel);
        return error != ESP_OK ? error : ESP_ERR_INVALID_STATE;
    }

    error = qemu_lgfx_attach_framebuffer(framebuffer, h_res, v_res);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Could not attach LovyanGFX to the QEMU framebuffer: %s",
                 esp_err_to_name(error));
        (void)esp_lcd_panel_del(panel);
        return error;
    }

    s_qemu_panel = panel;
    s_qemu_framebuffer = framebuffer;
    s_qemu_width = h_res;
    s_qemu_height = v_res;
    s_qemu_framebuffer_size =
        static_cast<size_t>(h_res) * static_cast<size_t>(v_res) *
        static_cast<size_t>(QEMU_PANEL_BPP) / 8U;
    s_display_power_save = false;

    /*
     * Reserve a packed staging area for the largest splash dirty rectangle:
     * the status line through the progress bar, with the full inner panel
     * width. It lets the QEMU panel API receive a true partial bitmap even
     * though the source framebuffer itself has a wider row stride.
     */
    const int32_t content_shift_y = v_res / 30;
    const int32_t status_top = v_res * 77 / 100 - content_shift_y - 10;
    const int32_t progress_bottom = v_res * 86 / 100 - content_shift_y + 4;
    const size_t patch_width = static_cast<size_t>(h_res - 32U);
    const size_t patch_height =
        static_cast<size_t>(progress_bottom - status_top);
    const size_t patch_pixel_size =
        static_cast<size_t>(QEMU_PANEL_BPP) / 8U;
    s_boot_splash_patch_buffer_size =
        patch_width * patch_height * patch_pixel_size;
    /*
     * QEMU's RGB device validates transfer pointers against internal guest
     * RAM. Keep this small staging block internal even though the main panel
     * framebuffer and LVGL buffers can live in PSRAM.
     */
    s_boot_splash_patch_buffer = static_cast<uint8_t *>(
        heap_caps_malloc(s_boot_splash_patch_buffer_size,
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (s_boot_splash_patch_buffer == NULL) {
        s_boot_splash_patch_buffer_size = 0U;
        ESP_LOGW(TAG,
                 "Could not reserve QEMU splash dirty-rectangle buffer; "
                 "incremental updates will fall back to full-frame presentation");
    } else {
        ESP_LOGI(TAG, "QEMU splash dirty-rectangle buffer reserved: %u bytes",
                 static_cast<unsigned>(s_boot_splash_patch_buffer_size));
    }

    ESP_LOGI(TAG, "QEMU framebuffer ready before LVGL (%ux%u, %s)",
             h_res, v_res, QEMU_COLOR_FORMAT_NAME);
    return ESP_OK;
}


// Keep the QEMU partial buffers at the same 40-row height as before.
static constexpr uint32_t QEMU_BUFFER_LINES = 40;

static void qemu_splash_pixel(int32_t x, int32_t y,
                              uint8_t red, uint8_t green, uint8_t blue)
{
    if (s_qemu_framebuffer == NULL || x < 0 || y < 0 ||
        x >= s_qemu_width || y >= s_qemu_height) {
        return;
    }

    const size_t index = static_cast<size_t>(y) * s_qemu_width +
                         static_cast<size_t>(x);
#if SIBOS_CFG_DISPLAY_PORT_COLOR_FORMAT_HIGH
    static_cast<uint32_t *>(s_qemu_framebuffer)[index] =
        0xFF000000U | (static_cast<uint32_t>(red) << 16) |
        (static_cast<uint32_t>(green) << 8) | blue;
#else
    const uint16_t color =
        static_cast<uint16_t>(((red & 0xF8U) << 8) |
                              ((green & 0xFCU) << 3) |
                              (blue >> 3));
    static_cast<uint16_t *>(s_qemu_framebuffer)[index] = color;
#endif
}

static void qemu_splash_fill_rect(int32_t x, int32_t y,
                                  int32_t width, int32_t height,
                                  uint32_t color)
{
    const uint8_t red = static_cast<uint8_t>((color >> 16) & 0xFFU);
    const uint8_t green = static_cast<uint8_t>((color >> 8) & 0xFFU);
    const uint8_t blue = static_cast<uint8_t>(color & 0xFFU);
    for (int32_t row = y; row < y + height; ++row) {
        for (int32_t column = x; column < x + width; ++column) {
            qemu_splash_pixel(column, row, red, green, blue);
        }
    }
}

/*
 * Pack a changed framebuffer rectangle into contiguous rows and submit it as
 * a true partial QEMU panel update. The source framebuffer uses full-panel
 * row pitch, while esp_lcd_panel_draw_bitmap expects tightly packed rows.
 */
static esp_err_t qemu_splash_flush_region(int32_t x1, int32_t y1,
                                          int32_t x2, int32_t y2)
{
    if (s_qemu_panel == NULL || s_qemu_framebuffer == NULL ||
        x1 < 0 || y1 < 0 || x2 > s_qemu_width || y2 > s_qemu_height ||
        x1 >= x2 || y1 >= y2) {
        return ESP_ERR_INVALID_ARG;
    }

    const size_t pixel_size =
        static_cast<size_t>(QEMU_PANEL_BPP) / 8U;
    const size_t row_bytes = static_cast<size_t>(x2 - x1) * pixel_size;
    const size_t region_height = static_cast<size_t>(y2 - y1);
    const size_t required_size = row_bytes * region_height;

    if (s_boot_splash_patch_buffer == NULL ||
        required_size > s_boot_splash_patch_buffer_size) {
        /* Safe fallback: framebuffer was already updated in place. */
        return esp_lcd_rgb_qemu_refresh(s_qemu_panel);
    }

    const uint8_t *source = static_cast<const uint8_t *>(s_qemu_framebuffer);
    for (int32_t row = y1; row < y2; ++row) {
        const size_t source_offset =
            (static_cast<size_t>(row) * s_qemu_width +
             static_cast<size_t>(x1)) * pixel_size;
        const size_t destination_offset =
            static_cast<size_t>(row - y1) * row_bytes;
        memcpy(s_boot_splash_patch_buffer + destination_offset,
               source + source_offset, row_bytes);
    }

    return esp_lcd_panel_draw_bitmap(s_qemu_panel, x1, y1, x2, y2,
                                     s_boot_splash_patch_buffer);
}

static void qemu_splash_rect(int32_t x, int32_t y,
                             int32_t width, int32_t height,
                             int32_t thickness, uint32_t color)
{
    qemu_splash_fill_rect(x, y, width, thickness, color);
    qemu_splash_fill_rect(x, y + height - thickness,
                          width, thickness, color);
    qemu_splash_fill_rect(x, y, thickness, height, color);
    qemu_splash_fill_rect(x + width - thickness, y,
                          thickness, height, color);
}

static void qemu_splash_draw_logo(int32_t left, int32_t top)
{
    for (int32_t row = 0; row < static_cast<int32_t>(SIBOS_PIXEL_HEIGHT); ++row) {
        const int32_t destination_y = top + row;
        if (destination_y < 0 || destination_y >= s_qemu_height) {
            continue;
        }

        for (int32_t column = 0;
             column < static_cast<int32_t>(SIBOS_PIXEL_WIDTH);
             ++column) {
            const int32_t destination_x = left + column;
            if (destination_x < 0 || destination_x >= s_qemu_width) {
                continue;
            }

            const size_t source_index =
                static_cast<size_t>(row) * SIBOS_PIXEL_WIDTH +
                static_cast<size_t>(column);
            const uint32_t argb = sibos_pixel_map[source_index];
            const size_t destination_index =
                static_cast<size_t>(destination_y) * s_qemu_width +
                static_cast<size_t>(destination_x);

#if SIBOS_CFG_DISPLAY_PORT_COLOR_FORMAT_HIGH
            /* The native QEMU 32-bit framebuffer uses the same ARGB8888
             * channel order as the pre-composited source asset. */
            static_cast<uint32_t *>(s_qemu_framebuffer)[destination_index] = argb;
#else
            /* Convert the same source pixels for the RGB565 QEMU profile. */
            const uint8_t red = static_cast<uint8_t>((argb >> 16) & 0xFFU);
            const uint8_t green = static_cast<uint8_t>((argb >> 8) & 0xFFU);
            const uint8_t blue = static_cast<uint8_t>(argb & 0xFFU);
            const uint16_t color =
                static_cast<uint16_t>(((red & 0xF8U) << 8) |
                                      ((green & 0xFCU) << 3) |
                                      (blue >> 3));
            static_cast<uint16_t *>(s_qemu_framebuffer)[destination_index] = color;
#endif
        }
    }
}

static void qemu_splash_draw(uint16_t width, uint16_t height,
                             const char *firmware_version,
                             const char *status,
                             uint8_t progress_percent)
{
    const uint32_t background = 0x121F2EU;
    const uint32_t border = 0x2F4357U;
    const uint32_t accent = 0x53BEDEU;
    const uint32_t track = 0x304558U;
    const int32_t center_x = width / 2;
    const int32_t content_shift_y = height / 30;  // 8 px on the 320x240 panel.
    const int32_t logo_center_y = height * 23 / 100 - content_shift_y;
    const int32_t logo_left = center_x - SIBOS_PIXEL_WIDTH / 2;
    const int32_t logo_top = logo_center_y - SIBOS_PIXEL_HEIGHT / 2;

    char version_line[48];
    if (firmware_version != NULL && firmware_version[0] != '\0') {
        snprintf(version_line, sizeof(version_line), "FIRMWARE %.38s",
                 firmware_version);
    } else {
        snprintf(version_line, sizeof(version_line), "FIRMWARE BUILD");
    }
    version_line[sizeof(version_line) - 1U] = '\0';

    memset(s_qemu_framebuffer, 0, s_qemu_framebuffer_size);
    qemu_splash_fill_rect(0, 0, width, height, background);
    qemu_splash_rect(8, 8, width - 16, height - 16, 1, border);

    qemu_splash_draw_logo(logo_left, logo_top);

    qemu.startWrite();
    qemu.setTextDatum(lgfx::middle_center);
    qemu.setFont(&fonts::Font4);
    qemu.setTextColor(qemu.color888(241, 246, 250),
                       qemu.color888(18, 31, 46));
    qemu.drawString("SIBOS", center_x,
                     height * 46 / 100 - content_shift_y);

    /* Match the physical splash-font selector in the full QEMU application.
     * The *_first baselines use the original LovyanGFX Font2 subtitle, while
     * *_last and *_test retain the newer FreeSansBold GFX-font subtitle.
     */
#if CONFIG_DISPLAY_SPLASH_USE_ORIGINAL_FONTS
    qemu.setFont(&fonts::Font2);
#else
    qemu.setFont(&fonts::FreeSansBold9pt7b);
#endif
    qemu.setTextColor(qemu.color888(157, 179, 197),
                       qemu.color888(18, 31, 46));
    qemu.drawString("ESP32-S3 CONTROL SYSTEM",
                     center_x, height * 58 / 100 - content_shift_y);
    qemu_splash_fill_rect(width / 4, height * 68 / 100 - content_shift_y,
                          width / 2, 1, border);
    qemu.setFont(&fonts::Font2);
    qemu.setTextColor(qemu.color888(241, 246, 250),
                       qemu.color888(18, 31, 46));
    qemu.drawString(status != nullptr ? status : "INITIALIZING SYSTEM",
                     center_x, height * 77 / 100 - content_shift_y);

    const int32_t progress_width = width / 2;
    const int32_t progress_x = center_x - progress_width / 2;
    const int32_t progress_y = height * 86 / 100 - content_shift_y;
    qemu_splash_fill_rect(progress_x, progress_y,
                          progress_width, 4, track);
    const int32_t progress_fill_width =
        progress_width * static_cast<int32_t>(progress_percent > 100U ? 100U : progress_percent) / 100;
    if (progress_fill_width > 0) {
        qemu_splash_fill_rect(progress_x, progress_y,
                              progress_fill_width, 4, accent);
    }

    qemu.setFont(&fonts::Font0);
    qemu.setTextColor(qemu.color888(157, 179, 197),
                       qemu.color888(18, 31, 46));
    qemu.drawString(version_line, center_x,
                     height * 94 / 100 - content_shift_y);
    qemu.endWrite();
}

/*
 * Update only the status text bounds and the newly-added progress pixels.
 * The QEMU refresh API presents the framebuffer as a frame, but its contents
 * are no longer repainted wholesale on every startup milestone.
 */
static esp_err_t qemu_splash_update_regions(const char *status,
                                            uint8_t progress_percent)
{
    if (!s_boot_splash_rendered || s_qemu_framebuffer == NULL ||
        s_qemu_width < 160U || s_qemu_height < 120U) {
        return ESP_ERR_INVALID_STATE;
    }

    const int32_t width = s_qemu_width;
    const int32_t height = s_qemu_height;
    const int32_t center_x = width / 2;
    const int32_t content_shift_y = height / 30;
    const int32_t status_y = height * 77 / 100 - content_shift_y;
    const int32_t progress_y = height * 86 / 100 - content_shift_y;

    constexpr uint32_t BACKGROUND = 0x121F2EU;
    constexpr uint32_t ACCENT = 0x53BEDEU;

    char next_status[sizeof(s_boot_splash_status)];
    snprintf(next_status, sizeof(next_status), "%s",
             status != NULL ? status : "INITIALIZING SYSTEM");
    next_status[sizeof(next_status) - 1U] = '\0';

    if (progress_percent > 100U) {
        progress_percent = 100U;
    }
    if (progress_percent < s_boot_splash_progress) {
        progress_percent = s_boot_splash_progress;
    }

    const bool status_changed =
        strcmp(next_status, s_boot_splash_status) != 0;
    const int32_t progress_width = width / 2;
    const int32_t progress_x = center_x - progress_width / 2;
    const int32_t old_fill_width =
        progress_width * static_cast<int32_t>(s_boot_splash_progress) / 100;
    const int32_t new_fill_width =
        progress_width * static_cast<int32_t>(progress_percent) / 100;
    const bool progress_changed = new_fill_width > old_fill_width;

    if (!status_changed && !progress_changed) {
        return ESP_OK;
    }

    int32_t dirty_x1 = width;
    int32_t dirty_y1 = height;
    int32_t dirty_x2 = 0;
    int32_t dirty_y2 = 0;

    qemu.startWrite();

    if (status_changed) {
        qemu.setFont(&fonts::Font2);
        qemu.setTextDatum(lgfx::middle_center);
        const int32_t old_text_width = qemu.textWidth(s_boot_splash_status);
        const int32_t new_text_width = qemu.textWidth(next_status);
        int32_t clear_width =
            (old_text_width > new_text_width ? old_text_width : new_text_width) + 8;
        if (clear_width > width - 32) {
            clear_width = width - 32;
        }

        const int32_t status_left = center_x - clear_width / 2;
        const int32_t status_right = status_left + clear_width;
        const int32_t status_top = status_y - 10;
        const int32_t status_bottom = status_y + 10;
        qemu_splash_fill_rect(status_left, status_top, clear_width, 20,
                              BACKGROUND);
        qemu.setTextColor(qemu.color888(241, 246, 250),
                          qemu.color888(18, 31, 46));
        qemu.drawString(next_status, center_x, status_y);

        dirty_x1 = status_left;
        dirty_y1 = status_top;
        dirty_x2 = status_right;
        dirty_y2 = status_bottom;
    }

    if (progress_changed) {
        const int32_t progress_left = progress_x + old_fill_width;
        const int32_t progress_right = progress_x + new_fill_width;
        qemu_splash_fill_rect(progress_left, progress_y,
                              progress_right - progress_left, 4, ACCENT);

        if (dirty_x1 > progress_left) {
            dirty_x1 = progress_left;
        }
        if (dirty_y1 > progress_y) {
            dirty_y1 = progress_y;
        }
        if (dirty_x2 < progress_right) {
            dirty_x2 = progress_right;
        }
        if (dirty_y2 < progress_y + 4) {
            dirty_y2 = progress_y + 4;
        }
    }

    qemu.endWrite();

    if (status_changed) {
        snprintf(s_boot_splash_status, sizeof(s_boot_splash_status),
                 "%s", next_status);
    }
    s_boot_splash_progress = progress_percent;

    return qemu_splash_flush_region(dirty_x1, dirty_y1, dirty_x2, dirty_y2);
}
// FPS cap for legacy mode (~13 FPS = ~77ms per frame)
#if CONFIG_DISPLAY_PORT_LEGACY_FPS_CAP
static uint32_t s_last_flush_time = 0;
static const uint32_t LEGACY_MIN_FLUSH_INTERVAL_MS = 77;  // ~13 FPS
#endif

static void qemu_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    if (s_display_power_save) {
        /* Do not allow clock/status redraws to illuminate the sleeping window. */
        lv_display_flush_ready(disp);
        return;
    }

    esp_lcd_panel_handle_t panel = (esp_lcd_panel_handle_t)lv_display_get_driver_data(disp);

    /* The esp_lcd panel API uses exclusive end coordinates. */
    esp_lcd_panel_draw_bitmap(panel, area->x1, area->y1, area->x2 + 1, area->y2 + 1, px_map);

#if CONFIG_DISPLAY_PORT_LEGACY_FPS_CAP
    // Cap framerate to ~13 FPS to mimic old test-lvgl baseline
    uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;
    uint32_t elapsed = now - s_last_flush_time;
    if (elapsed < LEGACY_MIN_FLUSH_INTERVAL_MS) {
        vTaskDelay(pdMS_TO_TICKS(LEGACY_MIN_FLUSH_INTERVAL_MS - elapsed));
    }
    s_last_flush_time = xTaskGetTickCount() * portTICK_PERIOD_MS;
#endif

    lv_display_flush_ready(disp);
}

// Prepare the virtual QEMU panel in the same pre-LVGL startup stage as
// the physical LovyanGFX backend. The host framebuffer is already accessible
// before an LVGL display object or draw buffers exist.
void lcd_init(void)
{
    const esp_err_t error = qemu_panel_prepare(
        CONFIG_DISPLAY_PORT_H_RES, CONFIG_DISPLAY_PORT_V_RES);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "QEMU pre-LVGL panel initialization failed: %s",
                 esp_err_to_name(error));
    }
}

extern "C" void lvgl_port_show_boot_splash(const char *firmware_version)
{
    if (s_qemu_panel == NULL || s_qemu_framebuffer == NULL) {
        lcd_init();
    }
    if (s_qemu_panel == NULL || s_qemu_framebuffer == NULL) {
        ESP_LOGW(TAG, "Skipping QEMU boot splash: framebuffer is unavailable");
        return;
    }

    snprintf(s_boot_splash_firmware_version,
             sizeof(s_boot_splash_firmware_version), "%s",
             firmware_version != nullptr ? firmware_version : "");
    s_boot_splash_firmware_version[sizeof(s_boot_splash_firmware_version) - 1U] = '\0';
    qemu_splash_draw(s_qemu_width, s_qemu_height,
                     s_boot_splash_firmware_version,
                     "INITIALIZING DISPLAY", 5U);
    const esp_err_t error = esp_lcd_rgb_qemu_refresh(s_qemu_panel);
    if (error != ESP_OK) {
        s_boot_splash_rendered = false;
        ESP_LOGW(TAG, "QEMU boot splash refresh failed: %s",
                 esp_err_to_name(error));
    } else {
        snprintf(s_boot_splash_status, sizeof(s_boot_splash_status), "%s",
                 "INITIALIZING DISPLAY");
        s_boot_splash_progress = 5U;
        s_boot_splash_rendered = true;
        ESP_LOGI(TAG, "Native QEMU framebuffer boot splash rendered");
    }
}

esp_err_t qemu_disp_driver_update_boot_splash(const char *status,
                                               uint8_t progress_percent)
{
    if (s_qemu_panel == NULL || s_qemu_framebuffer == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!s_boot_splash_rendered) {
        return ESP_ERR_INVALID_STATE;
    }
    return qemu_splash_update_regions(status, progress_percent);
}

esp_err_t qemu_disp_driver_set_power_save(bool enabled)
{
    if (s_qemu_panel == NULL || s_qemu_framebuffer == NULL ||
        s_qemu_framebuffer_size == 0U) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_display_power_save == enabled) {
        return ESP_OK;
    }

    if (enabled) {
        /* QEMU's panel driver does not implement disp_on_off. Clear only its
         * shared host framebuffer, retaining LVGL's own draw buffers intact. */
        s_display_power_save = true;
        memset(s_qemu_framebuffer, 0, s_qemu_framebuffer_size);
        const esp_err_t error = esp_lcd_rgb_qemu_refresh(s_qemu_panel);
        if (error != ESP_OK) {
            s_display_power_save = false;
            return error;
        }
        ESP_LOGI(TAG, "QEMU display window blanked for inactivity");
    } else {
        s_display_power_save = false;
        ESP_LOGI(TAG, "QEMU display window resumed");
    }
    return ESP_OK;
}

lv_display_t *qemu_disp_driver_init(uint16_t h_res, uint16_t v_res)
{
    ESP_LOGI(TAG, "Initializing QEMU Virtual RGB Panel (%dx%d, %s)...",
             h_res, v_res, QEMU_COLOR_FORMAT_NAME);

    /* Reuse the panel/framebuffer created before lv_init(). */
    esp_err_t err = qemu_panel_prepare(h_res, v_res);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "QEMU framebuffer preparation failed: %s",
                 esp_err_to_name(err));
        return NULL;
    }
    esp_lcd_panel_handle_t panel_handle = s_qemu_panel;

    // Create LVGL display
    lv_display_t *disp = lv_display_create(h_res, v_res);
    if (disp == NULL) {
        ESP_LOGE(TAG, "Failed to create LVGL display");
        return NULL;
    }

    lv_display_set_driver_data(disp, panel_handle);
    lv_display_set_flush_cb(disp, qemu_flush_cb);
    lv_display_set_color_format(disp, QEMU_COLOR_FORMAT);

    // Allocate two 40-row draw buffers using the selected color format.
    const uint32_t stride = lv_draw_buf_width_to_stride(h_res, QEMU_COLOR_FORMAT);
    const uint32_t buffer_size = stride * QEMU_BUFFER_LINES;
    void *buf1 = heap_caps_malloc(buffer_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    void *buf2 = heap_caps_malloc(buffer_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);

    if (buf1 == NULL || buf2 == NULL) {
        ESP_LOGE(TAG, "Failed to allocate %s draw buffers (%u bytes each)",
                 QEMU_COLOR_FORMAT_NAME, (unsigned)buffer_size);
        if (buf1) heap_caps_free(buf1);
        if (buf2) heap_caps_free(buf2);
        lv_display_delete(disp);
        return NULL;
    }

    lv_display_set_buffers(disp, buf1, buf2, buffer_size, LV_DISPLAY_RENDER_MODE_PARTIAL);

    ESP_LOGI(TAG, "QEMU display initialized: %s, stride=%u, buffer=%u bytes x2",
             QEMU_COLOR_FORMAT_NAME, (unsigned)stride, (unsigned)buffer_size);
    return disp;
}
