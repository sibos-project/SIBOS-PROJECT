#include "project_config.h"

#if SIBOS_CFG_TERMINAL_COMMAND_ENABLE

#include "terminal_command_internal.h"

#include <stdlib.h>
#include <strings.h>

#include "esp_log.h"
#include "lvgl_master.h"
#include "screens/dashboard_screen.h"
#include "screens/firmware_screen.h"
#include "widgets/top_panel/top_panel_config.h"

static bool parse_ui_page_number(const char *text, lvgl_master_page_t *page)
{
    if (text == NULL || page == NULL || text[0] == '\0') return false;

    /* Accept decimal page ordinals only; the public CLI is 1-based. */
    for (const char *cursor = text; *cursor != '\0'; ++cursor) {
        if (*cursor < '0' || *cursor > '9') return false;
    }

    char *end = NULL;
    const unsigned long ordinal = strtoul(text, &end, 10);
    if (end == text || end == NULL || *end != '\0' ||
        ordinal < 1UL || ordinal > (unsigned long)LVGL_MASTER_PAGE_COUNT) {
        return false;
    }

    *page = (lvgl_master_page_t)(ordinal - 1UL);
    return true;
}

static const char *ui_page_name(uint8_t page)
{
    static const char *const names[LVGL_MASTER_PAGE_COUNT] = {
        "home", "weather", "charging", "main-battery", "discharging",
        "mcu-battery", "file-lists", "logged-users", "firmware", "terminal"
    };
    return page < LVGL_MASTER_PAGE_COUNT ? names[page] : "unknown";
}

static void execute_ui_page(const char *name)
{
    if (name != NULL && strcasecmp(name, "status") == 0) {
        core1_command_response_t status = {0};
        const esp_err_t status_error = terminal_command_request_core1(
            COMMAND_DEVICE_DISPLAY, COMMAND_OPERATION_CHECK, 0U, &status);
        if (status_error != ESP_OK) {
            terminal_console_printf("UI page status request failed: %s\n",
                           esp_err_to_name(status_error));
            return;
        }
        terminal_console_printf("UI page: %u (%s); display=%s, resolution=%ux%u; owner=Core 1\n",
                       (unsigned)status.active_page + 1U,
                       ui_page_name(status.active_page),
                       status.display_ready ? "READY" : "NOT READY",
                       (unsigned)status.display_width,
                       (unsigned)status.display_height);
        return;
    }

    lvgl_master_page_t requested_page;
    if (!parse_ui_page_number(name, &requested_page)) {
        terminal_console_printf("Invalid page number '%s'. Use 1-%u (Home through Terminal), or 'status'.\n",
                       name ? name : "", (unsigned)LVGL_MASTER_PAGE_COUNT);
        return;
    }

    core1_command_response_t response = {0};
    const esp_err_t error = terminal_command_request_core1(
        COMMAND_DEVICE_DISPLAY, COMMAND_OPERATION_NAVIGATE,
        (uint8_t)requested_page, &response);
    if (error != ESP_OK) {
        terminal_console_printf("UI navigation request failed: %s\n",
                       esp_err_to_name(error));
        return;
    }

    if (response.navigation_succeeded) {
        terminal_console_printf("UI page %u (%s) opened on Core 1.\n",
                       (unsigned)requested_page + 1U,
                       ui_page_name((uint8_t)requested_page));
    } else {
        terminal_console_printf("UI page switch was not completed (display_ready=%s, active_page=%u).\n",
                       response.display_ready ? "yes" : "no",
                       (unsigned)response.active_page + 1U);
    }
}

static void execute_ui_learn_more(const char *action)
{
    bool visible;
    if (action != NULL && strcasecmp(action, "open") == 0) {
        visible = true;
    } else if (action != NULL && strcasecmp(action, "close") == 0) {
        visible = false;
    } else {
        terminal_console_printf("Use ui learn-more open or ui learn-more close.\n");
        return;
    }

    core1_command_response_t response = {0};
    const esp_err_t error = terminal_command_request_core1(
        COMMAND_DEVICE_DISPLAY, COMMAND_OPERATION_LEARN_MORE,
        visible ? 1U : 0U, &response);
    if (error != ESP_OK) {
        terminal_console_printf("Learn more popup request failed: %s\n",
                       esp_err_to_name(error));
        return;
    }

    terminal_console_printf("Learn more popup %s: %s.\n",
                   visible ? "open" : "close",
                   response.learn_more_succeeded ? "completed" : "not completed");
}

static void execute_ui_restart_popup(const char *action)
{
    bool visible;
    if (action != NULL && strcasecmp(action, "open") == 0) {
        visible = true;
    } else if (action != NULL && strcasecmp(action, "close") == 0) {
        visible = false;
    } else {
        terminal_console_printf("Use ui restart-popup open or ui restart-popup close.\n");
        return;
    }

    core1_command_response_t response = {0};
    const esp_err_t error = terminal_command_request_core1(
        COMMAND_DEVICE_DISPLAY, COMMAND_OPERATION_RESTART_POPUP,
        visible ? 1U : 0U, &response);
    if (error != ESP_OK) {
        terminal_console_printf("Firmware restart popup request failed: %s\n",
                       esp_err_to_name(error));
        return;
    }

    terminal_console_printf("Firmware restart popup %s: %s.\n",
                   visible ? "open" : "close",
                   response.restart_popup_succeeded ? "completed" : "not completed");
}

static void execute_ui_log_test(void)
{
    ESP_LOGI("ui_terminal_test", "INFO sample: LVGL terminal log capture is working");
    ESP_LOGW("ui_terminal_test", "WARN sample: this is a deliberate diagnostic warning");
    ESP_LOGE("ui_terminal_test", "ERROR sample: this is a deliberate diagnostic error");
    terminal_console_printf("Generated INFO, WARN and ERROR test records for the LVGL Terminal page.\n");
}

static void execute_ui_theme(const char *name)
{
    ui_theme_mode_t mode;
    if (name && strcasecmp(name, "dark") == 0) mode = UI_THEME_MODE_DARK;
    else if (name && strcasecmp(name, "light") == 0) mode = UI_THEME_MODE_LIGHT;
    else { terminal_console_printf("Use ui theme light or dark.\n"); return; }
    core1_command_response_t r = {0};
    esp_err_t e = terminal_command_request_core1(COMMAND_DEVICE_DISPLAY, COMMAND_OPERATION_SET_THEME, (uint8_t)mode, &r);
    if (e != ESP_OK) terminal_console_printf("UI theme request failed: %s\n", esp_err_to_name(e));
    else terminal_console_printf("UI theme %s: %s\n", name, r.ui_setting_succeeded ? "applied" : "not applied");
}

static void execute_ui_language(const char *name)
{
    ui_language_t language;
    if (name && (strcasecmp(name, "english") == 0 || strcasecmp(name, "en") == 0)) language = UI_LANGUAGE_ENGLISH;
    else if (name && (strcasecmp(name, "indonesian") == 0 || strcasecmp(name, "bahasa") == 0 || strcasecmp(name, "id") == 0)) language = UI_LANGUAGE_INDONESIAN;
    else { terminal_console_printf("Use ui language english or indonesian.\n"); return; }
    core1_command_response_t r = {0};
    esp_err_t e = terminal_command_request_core1(COMMAND_DEVICE_DISPLAY, COMMAND_OPERATION_SET_LANGUAGE, (uint8_t)language, &r);
    if (e != ESP_OK) {
        terminal_console_printf("UI language request failed: %s\n", esp_err_to_name(e));
    } else {
        const char *persist_status = r.ui_setting_persisted
            ? " (saved to NVS)" : " (NVS save failed)";
        terminal_console_printf("UI language %s: %s%s\n",
            language == UI_LANGUAGE_INDONESIAN ? "Indonesian" : "English",
            r.ui_setting_succeeded ? "applied" : "not applied",
            persist_status);
    }
}

bool terminal_command_handle_ui(char **tokens, size_t token_count)
{
    if (tokens == NULL || token_count == 0U || strcasecmp(tokens[0], "ui") != 0) {
        return false;
    }
    if (token_count == 3U && strcasecmp(tokens[1], "page") == 0) {
        execute_ui_page(tokens[2]);
    } else if (token_count == 3U && strcasecmp(tokens[1], "learn-more") == 0) {
        execute_ui_learn_more(tokens[2]);
    } else if (token_count == 3U && strcasecmp(tokens[1], "restart-popup") == 0) {
        execute_ui_restart_popup(tokens[2]);
    } else if (token_count == 3U && strcasecmp(tokens[1], "theme") == 0) {
        execute_ui_theme(tokens[2]);
    } else if (token_count == 3U &&
               (strcasecmp(tokens[1], "language") == 0 || strcasecmp(tokens[1], "lang") == 0)) {
        execute_ui_language(tokens[2]);
    } else if (token_count == 3U && strcasecmp(tokens[1], "log") == 0 &&
               strcasecmp(tokens[2], "test") == 0) {
        execute_ui_log_test();
    } else {
        terminal_console_printf("Usage: ui page NUMBER|status, ui learn-more open|close, ui restart-popup open|close, ui log test, ui theme LIGHT|DARK, ui language ENGLISH|INDONESIAN\n");
    }
    return true;
}

#endif /* SIBOS_CFG_TERMINAL_COMMAND_ENABLE */
