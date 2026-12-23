#include "screens/dashboard_screen.h"
#include "screens/dashboard_qr_assets.h"
#include "widgets/ui_fonts.h"
#include "widgets/ui_components.h"
#include "widgets/ui_theme.h"
#include "widgets/ui_language.h"
#include "control_manager.h"
#include "web_server.h"

#include <stdio.h>
#include <string.h>

static lv_obj_t *s_username_label;
static lv_obj_t *s_contactor_label;
static lv_obj_t *s_active_sessions_label;
static lv_obj_t *s_uptime_label;
static lv_timer_t *s_overview_refresh_timer;
static lv_obj_t *s_learn_more_overlay;
static lv_obj_t *s_system_labels[9];
static lv_obj_t *s_temperature_labels[3];

static void label_set_if_changed(lv_obj_t *label, const char *value);

static void dashboard_learn_more_popup_close(void)
{
    if (s_learn_more_overlay == NULL) return;

    lv_obj_t *overlay = s_learn_more_overlay;
    s_learn_more_overlay = NULL;
    lv_obj_delete(overlay);
}

static void dashboard_learn_more_close_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        dashboard_learn_more_popup_close();
    }
}

static lv_obj_t *dashboard_create_qr_card(lv_obj_t *parent,
                                           const lv_image_dsc_t *logo,
                                           const char *caption,
                                           const char *url)
{
    lv_obj_t *card = lv_obj_create(parent);
    if (card == NULL) return NULL;

    lv_obj_set_size(card, 132, 150);
    lv_obj_set_style_bg_opa(card, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(card, false);

    lv_obj_t *logo_image = lv_image_create(card);
    if (logo_image != NULL) {
        lv_image_set_src(logo_image, logo);
        lv_image_set_inner_align(logo_image, LV_IMAGE_ALIGN_CONTAIN);
        lv_obj_set_size(logo_image, 32, 32);
        lv_obj_align(logo_image, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_set_clickable(logo_image, false);
    }

    lv_obj_t *caption_label = lv_label_create(card);
    if (caption_label != NULL) {
        lv_label_set_text(caption_label, caption);
        lv_obj_set_style_text_font(caption_label, UI_FONT_SEMIBOLD(10), LV_PART_MAIN);
        lv_obj_set_style_text_color(caption_label,
                                    ui_theme_get_color(UI_THEME_COLOR_TEXT), LV_PART_MAIN);
        lv_obj_align(caption_label, LV_ALIGN_TOP_MID, 0, 34);
        lv_obj_set_clickable(caption_label, false);
    }

    lv_obj_t *qr = lv_qrcode_create(card);
    if (qr != NULL) {
        const bool dark_theme = ui_theme_get_mode() == UI_THEME_MODE_DARK;
        lv_qrcode_set_size(qr, 90);
        lv_qrcode_set_dark_color(qr, dark_theme ? lv_color_white() : lv_color_black());
        lv_qrcode_set_light_color(qr, lv_color_white());
        lv_qrcode_set_quiet_zone(qr, true);
        lv_qrcode_set_data(qr, url);

        /* The built-in QR widget stores quiet-zone pixels as palette index 0.
         * Its light-color setter always writes an opaque palette entry, so use
         * the public canvas palette API after encoding to make that entry
         * transparent. Index 1 remains the theme-aware QR foreground. */
        lv_canvas_set_palette(qr, 0,
                              lv_color_to_32(lv_color_white(), LV_OPA_TRANSP));
        lv_obj_set_style_bg_opa(qr, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_align(qr, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_border_width(qr, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(qr, ui_theme_get_color(UI_THEME_COLOR_BORDER),
                                      LV_PART_MAIN);
    }

    return card;
}

static void dashboard_learn_more_popup_open(void)
{
    if (s_learn_more_overlay != NULL) return;

    lv_display_t *display = lv_display_get_default();
    if (display == NULL) return;
    lv_obj_t *top = lv_display_get_layer_top(display);
    if (top == NULL) return;

    s_learn_more_overlay = lv_obj_create(top);
    if (s_learn_more_overlay == NULL) return;
    lv_obj_set_size(s_learn_more_overlay,
                    lv_display_get_horizontal_resolution(display),
                    lv_display_get_vertical_resolution(display));
    lv_obj_set_pos(s_learn_more_overlay, 0, 0);
    lv_obj_set_style_bg_color(s_learn_more_overlay, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_learn_more_overlay, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_radius(s_learn_more_overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_learn_more_overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_learn_more_overlay, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_learn_more_overlay, false);

    lv_obj_t *dialog = lv_obj_create(s_learn_more_overlay);
    if (dialog == NULL) {
        dashboard_learn_more_popup_close();
        return;
    }
    lv_obj_set_size(dialog, 300, 208);
    lv_obj_center(dialog);
    lv_obj_set_style_bg_color(dialog, ui_theme_get_color(UI_THEME_COLOR_PANEL),
                               LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dialog, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(dialog, ui_theme_get_color(UI_THEME_COLOR_ACCENT),
                                  LV_PART_MAIN);
    lv_obj_set_style_border_width(dialog, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(dialog, 9, LV_PART_MAIN);
    lv_obj_set_style_pad_all(dialog, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(dialog, false);

    lv_obj_t *title = lv_label_create(dialog);
    lv_label_set_text(title, ui_language_translate_text("Learn more"));
    lv_obj_set_width(title, 170);
    lv_obj_set_style_text_font(title, UI_FONT_SEMIBOLD(14), LV_PART_MAIN);
    lv_obj_set_style_text_color(title, ui_theme_get_color(UI_THEME_COLOR_TEXT),
                                LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 1);

    lv_obj_t *close_button = ui_button_create_cancelable(dialog);
    if (close_button != NULL) {
        lv_obj_set_size(close_button, 76, 22);
        lv_obj_set_style_bg_color(close_button, lv_color_hex(UI_COLOR_RED), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(close_button, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_color(close_button, lv_color_hex(UI_COLOR_RED), LV_PART_MAIN);
        lv_obj_set_style_border_width(close_button, 1, LV_PART_MAIN);
        lv_obj_set_style_radius(close_button, 5, LV_PART_MAIN);
        lv_obj_set_style_pad_all(close_button, 1, LV_PART_MAIN);
        lv_obj_add_event_cb(close_button, dashboard_learn_more_close_event_cb,
                            LV_EVENT_CLICKED, NULL);

        lv_obj_t *close_label = lv_label_create(close_button);
        if (close_label != NULL) {
            lv_label_set_text_fmt(close_label, "%s %s", LV_SYMBOL_CLOSE,
                                  ui_language_translate_text("CLOSE"));
            lv_obj_set_style_text_font(close_label, UI_FONT_SEMIBOLD(9), LV_PART_MAIN);
            lv_obj_set_style_text_color(close_label, lv_color_white(), LV_PART_MAIN);
            lv_obj_center(close_label);
            lv_obj_set_clickable(close_label, false);
        }
        lv_obj_align(close_button, LV_ALIGN_TOP_RIGHT, 0, 0);
    }

    lv_obj_t *divider = lv_obj_create(dialog);
    lv_obj_set_size(divider, lv_pct(100), 1);
    lv_obj_set_style_bg_color(divider, ui_theme_get_color(UI_THEME_COLOR_BORDER),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(divider, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(divider, 0, LV_PART_MAIN);
    lv_obj_align(divider, LV_ALIGN_TOP_LEFT, 0, 28);

    lv_obj_t *content = lv_obj_create(dialog);
    lv_obj_set_size(content, lv_pct(100), 158);
    lv_obj_set_style_bg_opa(content, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(content, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(content, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(content, false);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(content, LV_FLEX_ALIGN_SPACE_EVENLY,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(content, LV_ALIGN_TOP_MID, 0, 36);

    dashboard_create_qr_card(content, &dashboard_qr_github_docs_image,
                             "Source Code", "https://github.com/sibos-project/SIBOS-PROJECT");
    dashboard_create_qr_card(content, &dashboard_qr_google_drive_image,
                             "Sibos Tutor",
                             "https://drive.google.com/drive/folders/1xbi_bf5T5MdzvMnK6yaZ0C4VAcgF3Afb");
}

static void dashboard_learn_more_open_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        dashboard_learn_more_popup_open();
    }
}

bool dashboard_screen_set_learn_more_popup(bool visible)
{
    if (visible) {
        dashboard_learn_more_popup_open();
    } else {
        dashboard_learn_more_popup_close();
    }
    return visible ? (s_learn_more_overlay != NULL)
                   : (s_learn_more_overlay == NULL);
}

static lv_obj_t *dashboard_create_learn_more_button(lv_obj_t *header)
{
    if (header == NULL) return NULL;

    lv_obj_t *button = ui_button_create_cancelable(header);
    if (button == NULL) return NULL;

    lv_obj_set_size(button, 110, 30);
    lv_obj_set_style_bg_color(button, lv_color_hex(0xA855F7), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(button, lv_color_hex(0xA855F7), LV_PART_MAIN);
    lv_obj_set_style_border_width(button, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(button, 5, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(button, 5, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(button, 1, LV_PART_MAIN);
    lv_obj_set_style_pad_column(button, 4, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(button, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(button, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(button, dashboard_learn_more_open_event_cb,
                        LV_EVENT_CLICKED, NULL);

    lv_obj_t *icon = lv_label_create(button);
    lv_label_set_text(icon, "\xEE\xBD\xAB"); /* Material Symbols qr_code, U+EF6B. */
    lv_obj_set_style_text_font(icon, custom_font_get_material_qr_code(), LV_PART_MAIN);
    lv_obj_set_style_text_color(icon, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_clickable(icon, false);

    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, ui_language_translate_text("Learn more"));
    lv_obj_set_style_text_font(label, UI_FONT_SEMIBOLD(10), LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_clickable(label, false);

    lv_obj_align(button, LV_ALIGN_BOTTOM_RIGHT, -20, -2);
    return button;
}

static void dashboard_overview_refresh_cb(lv_timer_t *timer)
{
    (void)timer;

    if (s_contactor_label != NULL) {
        control_manager_status_t control_status = {0};
        const char *value = "Unavailable";

        if (control_manager_get_status(&control_status) == ESP_OK) {
            value = control_status.output_on ? "ACTIVE" : "INACTIVE";
        }

        label_set_if_changed(s_contactor_label, value);
    }

    if (s_active_sessions_label != NULL) {
        char value[32] = "Unavailable";
        web_server_status_t server_status = {0};

        if (web_server_get_status(&server_status) == ESP_OK) {
            if (server_status.state != WEB_SERVER_STATE_RUNNING) {
                (void)snprintf(value, sizeof(value), "0 clients");
            } else {
                web_server_client_t clients[WEB_SERVER_CLIENT_LIMIT] = {0};
                size_t client_count = 0U;

                if (web_server_get_clients(clients, WEB_SERVER_CLIENT_LIMIT,
                                           &client_count) == ESP_OK) {
                    size_t active_sessions = 0U;

                    for (size_t index = 0U; index < client_count; ++index) {
                        if (clients[index].active &&
                            clients[index].authenticated) {
                            active_sessions++;
                        }
                    }

                    (void)snprintf(value, sizeof(value), "%u client%s",
                                   (unsigned)active_sessions,
                                   active_sessions == 1U ? "" : "s");
                }
            }
        }

        label_set_if_changed(s_active_sessions_label, value);
    }
}

static lv_obj_t *create_info_card(lv_obj_t *parent, const char *heading,
                                  const char *initial_value, lv_coord_t width,
                                  lv_obj_t **value_out)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, width, 60);
    lv_obj_set_style_bg_color(card, ui_theme_get_color(UI_THEME_COLOR_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(card, lv_color_hex(UI_COLOR_BORDER), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(card, false);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, heading);
    lv_obj_set_style_text_font(title, UI_FONT_SEMIBOLD(10), LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(UI_COLOR_MUTED), LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *value = lv_label_create(card);
    lv_label_set_text(value, ui_language_translate_text(initial_value));
    lv_obj_set_width(value, lv_pct(100));
    lv_obj_set_style_text_font(value, UI_FONT_SEMIBOLD(12), LV_PART_MAIN);
    lv_obj_set_style_text_color(value, lv_color_hex(UI_COLOR_TEXT), LV_PART_MAIN);
    lv_obj_align(value, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    if (value_out != NULL) {
        *value_out = value;
        ui_language_mark_dynamic_label(value);
    }
    return card;
}

static void create_temperature_card(lv_obj_t *parent)
{
    if (parent == NULL) return;

    lv_obj_t *card = lv_obj_create(parent);
    if (card == NULL) return;

    lv_obj_set_size(card, lv_pct(100), 60);
    lv_obj_set_style_bg_color(card, ui_theme_get_color(UI_THEME_COLOR_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(card, lv_color_hex(UI_COLOR_BORDER), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(card, false);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, "TEMPERATURE");
    lv_obj_set_style_text_font(title, UI_FONT_SEMIBOLD(10), LV_PART_MAIN);
    lv_obj_set_style_text_color(title, ui_theme_get_color(UI_THEME_COLOR_MUTED),
                                 LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    static const char *const initial_values[3] = {
        "RTC: --.-°C",
        "MCU: --.-°C",
        "DSB: --.-°C",
    };
    static const lv_align_t alignments[3] = {
        LV_ALIGN_BOTTOM_LEFT,
        LV_ALIGN_BOTTOM_MID,
        LV_ALIGN_BOTTOM_RIGHT,
    };
    static const lv_text_align_t text_alignments[3] = {
        LV_TEXT_ALIGN_LEFT,
        LV_TEXT_ALIGN_CENTER,
        LV_TEXT_ALIGN_RIGHT,
    };

    for (size_t index = 0U; index < 3U; ++index) {
        s_temperature_labels[index] = lv_label_create(card);
        lv_label_set_text(s_temperature_labels[index], initial_values[index]);
        lv_obj_set_width(s_temperature_labels[index], lv_pct(32));
        lv_label_set_long_mode(s_temperature_labels[index], LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(s_temperature_labels[index],
                                   UI_FONT_REGULAR(12), LV_PART_MAIN);
        lv_obj_set_style_text_color(s_temperature_labels[index],
                                    ui_theme_get_color(UI_THEME_COLOR_TEXT),
                                    LV_PART_MAIN);
        lv_obj_set_style_text_align(s_temperature_labels[index],
                                    text_alignments[index], LV_PART_MAIN);
        lv_obj_align(s_temperature_labels[index], alignments[index], 0, 0);
    }
}

lv_obj_t *dashboard_screen_create(lv_obj_t *parent)
{
    lv_obj_t *page = ui_page_create(parent);
    if (page == NULL) {
        return NULL;
    }

    lv_obj_t *header_dot = ui_page_add_header(
        page, "Home", "Your device at a glance", UI_DEVICE_SOURCE_DS3231);
    if (header_dot != NULL) {
        lv_obj_t *header = lv_obj_get_parent(header_dot);
        /* ui_page_add_header() creates title, subtitle, then status dot.
         * Reserve the right-hand subtitle area for this header action. */
        lv_obj_t *subtitle = header != NULL ? lv_obj_get_child(header, 1) : NULL;
        if (subtitle != NULL) lv_obj_set_width(subtitle, lv_pct(62));
        (void)dashboard_create_learn_more_button(header);
    }

    lv_obj_t *welcome = lv_obj_create(page);
    lv_obj_set_size(welcome, lv_pct(100), 70);
    ui_theme_apply_gradient(welcome, UI_THEME_GRADIENT_WELCOME, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(welcome, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(welcome, lv_color_hex(0x3E7F75), LV_PART_MAIN);
    lv_obj_set_style_border_width(welcome, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(welcome, 9, LV_PART_MAIN);
    lv_obj_set_style_pad_all(welcome, 7, LV_PART_MAIN);
    lv_obj_set_scrollable(welcome, false);

    lv_obj_t *eyebrow = lv_label_create(welcome);
    lv_label_set_text(eyebrow, "WELCOME BACK");
    lv_obj_set_style_text_font(eyebrow, UI_FONT_REGULAR(10), LV_PART_MAIN);
    lv_obj_set_style_text_color(eyebrow, lv_color_hex(0xB6EAD5), LV_PART_MAIN);
    lv_obj_align(eyebrow, LV_ALIGN_TOP_LEFT, 0, 0);

    s_username_label = lv_label_create(welcome);
    ui_language_mark_dynamic_label(s_username_label);
    lv_label_set_text(s_username_label, ui_language_translate_text("Guest"));
    lv_obj_set_style_text_font(s_username_label, UI_FONT_BOLD(20), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_username_label, lv_color_hex(UI_COLOR_TEXT), LV_PART_MAIN);
    lv_obj_align(s_username_label, LV_ALIGN_LEFT_MID, 0, 5);

    lv_obj_t *tagline = lv_label_create(welcome);
    lv_label_set_text(tagline, "ESP32 solar energy monitor");
    lv_obj_set_style_text_font(tagline, UI_FONT_REGULAR(10), LV_PART_MAIN);
    lv_obj_set_style_text_color(tagline, lv_color_hex(0xB6D2CC), LV_PART_MAIN);
    lv_obj_align(tagline, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

    lv_obj_t *energy_heading = lv_label_create(page);
    lv_label_set_text(energy_heading, "DEVICE STATUS");
    lv_obj_set_style_text_font(energy_heading, UI_FONT_SEMIBOLD(10), LV_PART_MAIN);
    lv_obj_set_style_text_color(energy_heading, ui_theme_get_color(UI_THEME_COLOR_BACKGROUND_MUTED), LV_PART_MAIN);

    lv_obj_t *cards = lv_obj_create(page);
    /* The two status cards now share one row; avoid reserving the old two-row height. */
    lv_obj_set_size(cards, lv_pct(100), 60);
    lv_obj_set_style_bg_opa(cards, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(cards, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(cards, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(cards, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_column(cards, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(cards, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(cards, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scrollable(cards, false);

    create_info_card(cards, "CONTACTOR PIN", "Unavailable", lv_pct(48), &s_contactor_label);
    create_info_card(cards, "UPTIME", "Waiting", lv_pct(48), &s_uptime_label);

    lv_obj_t *state_card = lv_obj_create(page);
    lv_obj_set_size(state_card, lv_pct(100), 44);
    lv_obj_set_style_bg_color(state_card, ui_theme_get_color(UI_THEME_COLOR_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(state_card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(state_card, lv_color_hex(UI_COLOR_BORDER), LV_PART_MAIN);
    lv_obj_set_style_border_width(state_card, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(state_card, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(state_card, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(state_card, false);

    lv_obj_t *state_title = lv_label_create(state_card);
    lv_label_set_text(state_title, "ACTIVE WEB SESSIONS");
    lv_obj_set_style_text_font(state_title, UI_FONT_SEMIBOLD(10), LV_PART_MAIN);
    lv_obj_set_style_text_color(state_title, lv_color_hex(UI_COLOR_MUTED), LV_PART_MAIN);
    lv_obj_align(state_title, LV_ALIGN_LEFT_MID, 0, 0);

    s_active_sessions_label = lv_label_create(state_card);
    ui_language_mark_dynamic_label(s_active_sessions_label);
    lv_label_set_text(s_active_sessions_label, "Checking...");
    lv_obj_set_style_text_font(s_active_sessions_label, UI_FONT_REGULAR(12), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_active_sessions_label, ui_theme_get_color(UI_THEME_COLOR_ACCENT), LV_PART_MAIN);
    lv_obj_align(s_active_sessions_label, LV_ALIGN_RIGHT_MID, 0, 0);

    lv_obj_t *monitor_heading = lv_label_create(page);
    lv_label_set_text(monitor_heading, "SYSTEM MONITOR");
    lv_obj_set_style_text_font(monitor_heading, UI_FONT_SEMIBOLD(10), LV_PART_MAIN);
    lv_obj_set_style_text_color(monitor_heading, ui_theme_get_color(UI_THEME_COLOR_BACKGROUND_MUTED), LV_PART_MAIN);

    lv_obj_t *monitor_cards = lv_obj_create(page);
    lv_obj_set_size(monitor_cards, lv_pct(100), 324);
    lv_obj_set_style_bg_opa(monitor_cards, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(monitor_cards, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(monitor_cards, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(monitor_cards, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_column(monitor_cards, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(monitor_cards, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(monitor_cards, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scrollable(monitor_cards, false);

    create_info_card(monitor_cards, "INTERNAL DMA", "Waiting",
                     lv_pct(48), &s_system_labels[0]);
    create_info_card(monitor_cards, "INTERNAL SRAM", "Waiting",
                     lv_pct(48), &s_system_labels[1]);
    create_info_card(monitor_cards, "EXTERNAL PSRAM", "Waiting",
                     lv_pct(48), &s_system_labels[2]);
    create_info_card(monitor_cards, "NVS FLASH", "Waiting",
                     lv_pct(48), &s_system_labels[3]);
    /* Three independent value labels keep RTC, MCU and DSB aligned. */
    create_temperature_card(monitor_cards);
    create_info_card(monitor_cards, "SD CARD", "Waiting",
                     lv_pct(48), &s_system_labels[4]);
    /* MCU battery voltage remains available elsewhere; omit this home card. */
    create_info_card(monitor_cards, "LITTLEFS FLASH", "Waiting",
                     lv_pct(48), &s_system_labels[5]);
    create_info_card(monitor_cards, "CORE 0 TASK STACK", "Waiting",
                     lv_pct(48), &s_system_labels[7]);
    create_info_card(monitor_cards, "CORE 1 TASK STACK", "Waiting",
                     lv_pct(48), &s_system_labels[8]);

    dashboard_overview_refresh_cb(NULL);
    if (s_overview_refresh_timer == NULL) {
        s_overview_refresh_timer = lv_timer_create(
            dashboard_overview_refresh_cb, 1000U, NULL);
    }

    return page;
}

void dashboard_screen_set_status(const lvgl_master_status_t *status)
{
    if (status == NULL) {
        return;
    }

    if (s_username_label != NULL) {
        label_set_if_changed(s_username_label,
                             status->username != NULL && status->username[0] != '\0'
                                 ? status->username
                                 : ui_language_translate_text("Guest"));
    }

}

static void label_set_if_changed(lv_obj_t *label, const char *value)
{
    if (label == NULL || value == NULL) return;
    const char *current = lv_label_get_text(label);
    if (current == NULL || strcmp(current, value) != 0) {
        lv_label_set_text(label, value);
    }
}

static void format_bytes_compact(uint64_t bytes, char *out, size_t out_size)
{
    if (bytes >= 1024ULL * 1024ULL) {
        (void)snprintf(out, out_size, "%.1fM",
                       (double)bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        (void)snprintf(out, out_size, "%.0fK",
                       (double)bytes / 1024.0);
    } else {
        (void)snprintf(out, out_size, "%lluB", (unsigned long long)bytes);
    }
}

void dashboard_screen_set_system_monitor(const device_data_snapshot_t *snapshot)
{
    if (snapshot == NULL) return;

    char value[72];
    char free_text[16];
    char total_text[16];

    if (snapshot->system.internal_dma.valid) {
        format_bytes_compact(snapshot->system.internal_dma.free_bytes,
                             free_text, sizeof(free_text));
        char minimum_text[16];
        format_bytes_compact(snapshot->system.internal_dma.minimum_free_bytes,
                             minimum_text, sizeof(minimum_text));
        (void)snprintf(value, sizeof(value), "%s free | min %s",
                       free_text, minimum_text);
    } else {
        (void)snprintf(value, sizeof(value), "Unavailable");
    }
    label_set_if_changed(s_system_labels[0], value);

    if (snapshot->system.internal_sram.valid) {
        format_bytes_compact(snapshot->system.internal_sram.free_bytes,
                             free_text, sizeof(free_text));
        format_bytes_compact(snapshot->system.internal_sram.total_bytes,
                             total_text, sizeof(total_text));
        (void)snprintf(value, sizeof(value), "%s / %s free",
                       free_text, total_text);
    } else {
        (void)snprintf(value, sizeof(value), "Unavailable");
    }
    label_set_if_changed(s_system_labels[1], value);

    if (snapshot->system.psram.valid) {
        format_bytes_compact(snapshot->system.psram.free_bytes,
                             free_text, sizeof(free_text));
        format_bytes_compact(snapshot->system.psram.total_bytes,
                             total_text, sizeof(total_text));
        (void)snprintf(value, sizeof(value), "%s / %s free",
                       free_text, total_text);
    } else {
        (void)snprintf(value, sizeof(value), "Unavailable");
    }
    label_set_if_changed(s_system_labels[2], value);

    if (s_temperature_labels[0] != NULL) {
        if (snapshot->rtc_temperature_valid) {
            (void)snprintf(value, sizeof(value), "RTC: %.1f°C",
                           (double)snapshot->rtc_temperature_c);
        } else {
            (void)snprintf(value, sizeof(value), "RTC: --.-°C");
        }
        label_set_if_changed(s_temperature_labels[0], value);
    }

    if (s_temperature_labels[1] != NULL) {
        if (snapshot->mcu_temperature_valid) {
            (void)snprintf(value, sizeof(value), "MCU: %.1f°C",
                           (double)snapshot->mcu_temperature_c);
        } else {
            (void)snprintf(value, sizeof(value), "MCU: --.-°C");
        }
        label_set_if_changed(s_temperature_labels[1], value);
    }

    if (s_temperature_labels[2] != NULL) {
        if (snapshot->ds18b20_temperature_valid) {
            (void)snprintf(value, sizeof(value), "DSB: %.1f°C",
                           (double)snapshot->ds18b20_temperature_c);
        } else {
            (void)snprintf(value, sizeof(value), "DSB: --.-°C");
        }
        label_set_if_changed(s_temperature_labels[2], value);
    }

    if (snapshot->system.nvs.valid) {
        (void)snprintf(value, sizeof(value), "%lu / %lu entries",
                       (unsigned long)snapshot->system.nvs.used_entries,
                       (unsigned long)snapshot->system.nvs.total_entries);
    } else {
        (void)snprintf(value, sizeof(value), "Unavailable");
    }
    label_set_if_changed(s_system_labels[3], value);

    if (!snapshot->system.sd.enabled) {
        (void)snprintf(value, sizeof(value), "Disabled");
    } else if (!snapshot->system.sd.mounted) {
        (void)snprintf(value, sizeof(value), "Not mounted");
    } else if (snapshot->system.sd.valid) {
        format_bytes_compact(snapshot->system.sd.free_bytes,
                             free_text, sizeof(free_text));
        (void)snprintf(value, sizeof(value), "%s free", free_text);
    } else {
        (void)snprintf(value, sizeof(value), "Mounted, no stats");
    }
    label_set_if_changed(s_system_labels[4], value);

    if (!snapshot->system.littlefs.partition_present) {
        (void)snprintf(value, sizeof(value), "Not present");
    } else if (snapshot->system.littlefs.mounted && snapshot->system.littlefs.valid) {
        format_bytes_compact(snapshot->system.littlefs.used_bytes,
                             free_text, sizeof(free_text));
        format_bytes_compact(snapshot->system.littlefs.total_bytes,
                             total_text, sizeof(total_text));
        (void)snprintf(value, sizeof(value), "%s / %s used",
                       free_text, total_text);
    } else {
        format_bytes_compact(snapshot->system.littlefs.partition_size_bytes,
                             total_text, sizeof(total_text));
        (void)snprintf(value, sizeof(value), "Not mounted - %s reserved",
                       total_text);
    }
    label_set_if_changed(s_system_labels[5], value);

    const uint32_t uptime = snapshot->system.uptime_seconds;
    const uint32_t days = uptime / 86400U;
    const uint32_t hours = (uptime % 86400U) / 3600U;
    const uint32_t minutes = (uptime % 3600U) / 60U;
    (void)snprintf(value, sizeof(value), "%lu d %02lu:%02lu",
                   (unsigned long)days, (unsigned long)hours,
                   (unsigned long)minutes);
    label_set_if_changed(s_uptime_label, value);

    const sys_mon_task_stack_stats_t *stack_stats[2] = {
        &snapshot->system.task_stacks.core0_stack,
        &snapshot->system.task_stacks.core1_stack,
    };
    for (size_t i = 0; i < 2U; ++i) {
        if (stack_stats[i]->valid) {
            format_bytes_compact(stack_stats[i]->minimum_free_bytes,
                                 free_text, sizeof(free_text));
            format_bytes_compact(stack_stats[i]->total_bytes,
                                 total_text, sizeof(total_text));
            char used_text[16];
            format_bytes_compact(stack_stats[i]->peak_used_bytes,
                                 used_text, sizeof(used_text));
            (void)snprintf(value, sizeof(value),
                           "Min free %s / %s\nPeak used %s",
                           free_text, total_text, used_text);
        } else {
            (void)snprintf(value, sizeof(value), "Unavailable");
        }
        label_set_if_changed(s_system_labels[7U + i], value);
    }
}
