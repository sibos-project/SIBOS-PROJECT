#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "device_data.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    COMMAND_DEVICE_INA226 = 0,
    COMMAND_DEVICE_DS3231,
    COMMAND_DEVICE_DS18B20,
    COMMAND_DEVICE_PZEM017,
    COMMAND_DEVICE_PZEM004T,
    COMMAND_DEVICE_SD_CARD,
    COMMAND_DEVICE_DISPLAY,
} command_device_t;

typedef enum {
    COMMAND_OPERATION_CHECK = 0,
    COMMAND_OPERATION_DATA,
    COMMAND_OPERATION_NAVIGATE,
    COMMAND_OPERATION_LEARN_MORE,
    COMMAND_OPERATION_RESTART_POPUP,
    COMMAND_OPERATION_SET_THEME,
    COMMAND_OPERATION_SET_LANGUAGE,
} command_operation_t;

typedef struct {
    uint32_t request_id;
    esp_err_t snapshot_error;
    device_data_snapshot_t snapshot;
    bool display_ready;
    uint16_t display_width;
    uint16_t display_height;
    bool navigation_succeeded;
    bool learn_more_succeeded;
    bool restart_popup_succeeded;
    uint8_t active_page;
    bool ui_setting_succeeded;
    bool ui_setting_persisted;
    uint8_t active_setting;
} core1_command_response_t;

void terminal_console_printf(const char *format, ...)
    __attribute__((format(printf, 1, 2)));

esp_err_t terminal_command_request_core1(command_device_t device,
                                         command_operation_t operation,
                                         uint8_t argument,
                                         core1_command_response_t *response);

bool terminal_command_handle_ui(char **tokens, size_t token_count);
bool terminal_command_handle_system(char **tokens, size_t token_count);
bool terminal_command_handle_network(char **tokens, size_t token_count);
bool terminal_command_handle_storage(char **tokens, size_t token_count);
void terminal_command_handle_device(char **tokens, size_t token_count);
void terminal_command_execute_memory_diagnostic(void);

#ifdef __cplusplus
}
#endif
