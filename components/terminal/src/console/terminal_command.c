#include "console/terminal_command.h"
#include "terminal_command_internal.h"

#include "project_config.h"

#if SIBOS_CFG_TERMINAL_COMMAND_ENABLE

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "device_data.h"
#include "device_monitor.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "sys_mon.h"
#include "esp_timer.h"
#include "lvgl_master.h"
#include "screens/dashboard_screen.h"
#include "screens/firmware_screen.h"
#include "widgets/top_panel/top_panel_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#if defined(CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG) && CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#define TERMINAL_USB_VFS_PATH "/dev/usbserjtag"
#else
#error "Interactive terminal commands require USB Serial/JTAG as the primary console"
#endif

#define TERMINAL_COMMAND_LINE_SIZE       TERMINAL_COMMAND_WEB_MAX_LENGTH
#define TERMINAL_CORE1_QUEUE_DEPTH       2
#define TERMINAL_CORE1_RESPONSE_TIMEOUT  pdMS_TO_TICKS(3000)
#define TERMINAL_COMMAND_POLL_MS         10
#define TERMINAL_WEB_COMMAND_TASK_STACK  6144U
#define TERMINAL_WEB_COMMAND_QUEUE_DEPTH 1U
#define TERMINAL_USB_COMMAND_TASK_STACK  6144U

typedef struct {
    uint32_t request_id;
    command_device_t device;
    command_operation_t operation;
    uint8_t argument;
} core1_command_request_t;

typedef struct {
    uint32_t request_id;
    char command[TERMINAL_COMMAND_LINE_SIZE];
} terminal_web_command_request_t;

static const char *TAG = "terminal_command";

static QueueHandle_t s_core1_request_queue;
static QueueHandle_t s_core1_response_queue;
static QueueHandle_t s_web_command_queue;
static SemaphoreHandle_t s_console_output_mutex;
static SemaphoreHandle_t s_web_command_state_mutex;
static uint32_t s_next_request_id;
static uint32_t s_web_command_id;
static bool s_web_command_active;
static bool s_web_command_done;
static bool s_web_output_capture;
static bool s_web_output_truncated;
static size_t s_web_output_length;
static EXT_RAM_BSS_ATTR char s_web_command_output[TERMINAL_COMMAND_WEB_OUTPUT_MAX];
static int s_usb_console_fd = -1;
static FILE *s_usb_console_output;

void terminal_console_printf(const char *format, ...)
{
    if (s_console_output_mutex != NULL) {
        (void)xSemaphoreTakeRecursive(s_console_output_mutex, portMAX_DELAY);
    }

    va_list args;
    va_start(args, format);
    if (s_web_output_capture) {
        const size_t available =
            (s_web_output_length < sizeof(s_web_command_output))
                ? sizeof(s_web_command_output) - s_web_output_length
                : 0U;
        if (available > 1U) {
            const int written = vsnprintf(s_web_command_output + s_web_output_length,
                                          available, format, args);
            if (written < 0) {
                s_web_output_truncated = true;
            } else if ((size_t)written >= available) {
                s_web_output_length = sizeof(s_web_command_output) - 1U;
                s_web_output_truncated = true;
            } else {
                s_web_output_length += (size_t)written;
            }
        } else {
            s_web_output_truncated = true;
        }
    } else if (s_usb_console_output != NULL) {
        (void)vfprintf(s_usb_console_output, format, args);
        (void)fflush(s_usb_console_output);
    }
    va_end(args);

    if (s_console_output_mutex != NULL) {
        (void)xSemaphoreGiveRecursive(s_console_output_mutex);
    }
}


esp_err_t terminal_command_request_core1(command_device_t device,
                               command_operation_t operation,
                               uint8_t argument,
                               core1_command_response_t *response)
{
    if (s_core1_request_queue == NULL || s_core1_response_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    core1_command_request_t request = {
        .request_id = ++s_next_request_id,
        .device = device,
        .operation = operation,
        .argument = argument,
    };

    if (xQueueSend(s_core1_request_queue, &request, pdMS_TO_TICKS(100)) != pdPASS) {
        return ESP_ERR_TIMEOUT;
    }

    const TickType_t started = xTaskGetTickCount();
    for (;;) {
        const TickType_t elapsed = xTaskGetTickCount() - started;
        if (elapsed >= TERMINAL_CORE1_RESPONSE_TIMEOUT) {
            return ESP_ERR_TIMEOUT;
        }

        const TickType_t remaining = TERMINAL_CORE1_RESPONSE_TIMEOUT - elapsed;
        if (xQueueReceive(s_core1_response_queue, response, remaining) != pdPASS) {
            return ESP_ERR_TIMEOUT;
        }

        /* Ignore a late response left behind by an earlier timed-out request. */
        if (response->request_id == request.request_id) {
            return ESP_OK;
        }
    }
}

static void print_help(void)
{
    terminal_console_printf("\nSIBOS DEVICE CONSOLE\n");
    terminal_console_printf("GENERAL\n");
    terminal_console_printf("  help, ?                   Show this command list\n");
    terminal_console_printf("  mem                       Heap, storage and task-stack snapshot\n");
    terminal_console_printf("  buzzer test               Emit one diagnostic pulse\n");
    terminal_console_printf("\nNETWORK\n");
    terminal_console_printf("  wifi status               STA/AP state and IP address\n");
    terminal_console_printf("  net socket                TCP socket allocation probe\n");
    terminal_console_printf("  net resolve HOST          DNS lookup\n");
    terminal_console_printf("  net diag HOST             Wi-Fi, DNS and socket diagnostics\n");
#if defined(CONFIG_OPEN_METEO_WEATHER_ENABLE) && CONFIG_OPEN_METEO_WEATHER_ENABLE
    terminal_console_printf("\nWEATHER\n");
    terminal_console_printf("  weather status            Worker and last-request state\n");
    terminal_console_printf("  weather apply LAT LON TZ  Set location and queue forecast\n");
    terminal_console_printf("  weather refresh           Queue forecast refresh\n");
    terminal_console_printf("  weather wait SECONDS      Wait up to 30 seconds for fetch\n");
    terminal_console_printf("  weather diag              Weather, DNS, socket and memory checks\n");
#endif
    terminal_console_printf("\nDEVICE STATUS\n");
    terminal_console_printf("  ina check                 INA226 connectivity\n");
    terminal_console_printf("  rtc check                 DS3231 connectivity\n");
    terminal_console_printf("  dsb check                 DS18B20 connectivity\n");
    terminal_console_printf("  pzdc check                PZEM-017 connectivity\n");
    terminal_console_printf("  pzac check                PZEM-004T connectivity\n");
    terminal_console_printf("  card check                SD-card mount status\n");
    terminal_console_printf("  disp check                Display/LVGL status\n");
    terminal_console_printf("\nDEVICE DATA (defaults to Core 0)\n");
    terminal_console_printf("  ina data [core0|core1]    INA226 measurements\n");
    terminal_console_printf("  rtc data [core0|core1]    RTC date/time and temperature\n");
    terminal_console_printf("  dsb data [core0|core1]    DS18B20 temperature\n");
    terminal_console_printf("  pzdc data [core0|core1]   PZEM-017 DC measurements\n");
    terminal_console_printf("  pzac data [core0|core1]   PZEM-004T AC measurements\n");
#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
    terminal_console_printf("\nSD CARD\n");
    terminal_console_printf("  card diag                 Read-only filesystem diagnostics\n");
    terminal_console_printf("  card test                 Active read/write/telemetry-path test\n");
    terminal_console_printf("  card format               ERASE and format the entire SD card\n");
#endif
    terminal_console_printf("\nDISPLAY / UI (page numbers follow sidebar order)\n");
    terminal_console_printf("  ui page NUMBER            Open page 1-10\n");
    terminal_console_printf("  ui page status            Show active page and resolution\n");
    terminal_console_printf("  ui learn-more open|close  Show or hide Learn more popup\n");
    terminal_console_printf("  ui restart-popup open|close  Show or hide restart dialog\n");
    terminal_console_printf("  ui theme LIGHT|DARK       Change display theme\n");
    terminal_console_printf("  ui language EN|INDONESIAN Change display language\n");
    terminal_console_printf("  ui log test               Generate INFO/WARN/ERROR log entries\n");
    terminal_console_printf("\nPAGE NUMBERS\n");
    terminal_console_printf("  1 Home       2 Weather      3 Charging      4 Main Battery\n");
    terminal_console_printf("  5 Discharging 6 MCU Battery 7 File Lists    8 Web Users\n");
    terminal_console_printf("  9 Firmware  10 Terminal\n");
    terminal_console_printf("\nChecks run on the owning core; data queries default to Core 0.\n");
    terminal_console_printf("'card data' and 'disp data' are unsupported.\n\n");
}

static void process_command(char *line)
{
    char *tokens[5] = {0};
    size_t token_count = 0U;
    char *save = NULL;

    for (char *token = strtok_r(line, " \t", &save);
         token != NULL && token_count < (sizeof(tokens) / sizeof(tokens[0]));
         token = strtok_r(NULL, " \t", &save)) {
        tokens[token_count++] = token;
    }

    if (token_count == 0U) return;
    if (strcasecmp(tokens[0], "help") == 0 || strcmp(tokens[0], "?") == 0) {
        print_help();
        return;
    }

    if (terminal_command_handle_ui(tokens, token_count) ||
        terminal_command_handle_system(tokens, token_count) ||
        terminal_command_handle_network(tokens, token_count) ||
        terminal_command_handle_storage(tokens, token_count)) {
        return;
    }

    /* Device commands are the final route and also report unknown roots. */
    terminal_command_handle_device(tokens, token_count);
}

static void terminal_web_command_task(void *arg)
{
    (void)arg;
    terminal_web_command_request_t request;

    while (true) {
        if (xQueueReceive(s_web_command_queue, &request, portMAX_DELAY) != pdPASS) {
            continue;
        }

        (void)xSemaphoreTakeRecursive(s_console_output_mutex, portMAX_DELAY);
        s_web_output_length = 0U;
        s_web_output_truncated = false;
        s_web_command_output[0] = '\0';
        s_web_output_capture = true;
        process_command(request.command);
        sys_mon_sample_current_task_stack(SYS_MON_TASK_TERMINAL_WEB,
                                          SYS_MON_TERMINAL_TASK_STACK_SIZE_BYTES);
        s_web_output_capture = false;

        if (s_web_output_length == 0U) {
            (void)strlcpy(s_web_command_output,
                          "Command completed without text output.\n",
                          sizeof(s_web_command_output));
            s_web_output_length = strlen(s_web_command_output);
        }
        (void)xSemaphoreGiveRecursive(s_console_output_mutex);

        (void)xSemaphoreTake(s_web_command_state_mutex, portMAX_DELAY);
        if (request.request_id == s_web_command_id) {
            s_web_command_done = true;
        }
        (void)xSemaphoreGive(s_web_command_state_mutex);
    }
}

esp_err_t terminal_command_submit_web(const char *command,
                                      uint32_t *request_id)
{
    if (command == NULL || request_id == NULL ||
        s_web_command_queue == NULL ||
        s_web_command_state_mutex == NULL ||
        s_console_output_mutex == NULL) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    const size_t length = strnlen(command, TERMINAL_COMMAND_LINE_SIZE);
    if (length == 0U || length >= TERMINAL_COMMAND_LINE_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t index = 0U; index < length; ++index) {
        const unsigned char value = (unsigned char)command[index];
        if (value < 0x20U || value > 0x7EU) {
            return ESP_ERR_INVALID_ARG;
        }
    }

    (void)xSemaphoreTake(s_web_command_state_mutex, portMAX_DELAY);
    if (s_web_command_active) {
        (void)xSemaphoreGive(s_web_command_state_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    ++s_web_command_id;
    if (s_web_command_id == 0U) {
        ++s_web_command_id;
    }
    s_web_command_active = true;
    s_web_command_done = false;
    const uint32_t new_request_id = s_web_command_id;
    (void)xSemaphoreGive(s_web_command_state_mutex);

    (void)xSemaphoreTakeRecursive(s_console_output_mutex, portMAX_DELAY);
    s_web_output_length = 0U;
    s_web_output_truncated = false;
    s_web_output_capture = false;
    s_web_command_output[0] = '\0';
    (void)xSemaphoreGiveRecursive(s_console_output_mutex);

    terminal_web_command_request_t request = {0};
    request.request_id = new_request_id;
    (void)strlcpy(request.command, command, sizeof(request.command));
    if (xQueueSend(s_web_command_queue, &request, 0) != pdPASS) {
        (void)xSemaphoreTake(s_web_command_state_mutex, portMAX_DELAY);
        if (s_web_command_id == new_request_id) {
            s_web_command_active = false;
            s_web_command_done = false;
        }
        (void)xSemaphoreGive(s_web_command_state_mutex);
        return ESP_ERR_TIMEOUT;
    }

    *request_id = new_request_id;
    return ESP_OK;
}

esp_err_t terminal_command_get_web_result(uint32_t request_id,
                                          char *output,
                                          size_t output_size,
                                          bool *done,
                                          bool *truncated)
{
    if (request_id == 0U || output == NULL || output_size == 0U ||
        done == NULL || truncated == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_web_command_state_mutex == NULL ||
        s_console_output_mutex == NULL) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    output[0] = '\0';
    *done = false;
    *truncated = false;

    (void)xSemaphoreTake(s_web_command_state_mutex, portMAX_DELAY);
    if (!s_web_command_active || request_id != s_web_command_id) {
        (void)xSemaphoreGive(s_web_command_state_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    *done = s_web_command_done;

    if (*done) {
        (void)xSemaphoreTakeRecursive(s_console_output_mutex, portMAX_DELAY);
        const size_t output_length = strlcpy(output, s_web_command_output,
                                             output_size);
        *truncated = s_web_output_truncated ||
                     output_length >= output_size;
        (void)xSemaphoreGiveRecursive(s_console_output_mutex);
        s_web_command_active = false;
        s_web_command_done = false;
    }
    (void)xSemaphoreGive(s_web_command_state_mutex);
    return ESP_OK;
}

static void terminal_command_task(void *arg)
{
    (void)arg;
    char line[TERMINAL_COMMAND_LINE_SIZE];
    size_t line_length = 0;
    bool line_overflow = false;
    bool swallow_lf = false;

    terminal_console_printf("\nUSB Serial/JTAG device command console ready. Type 'help'.\n");
    terminal_console_printf("device> ");

    while (true) {
        char c;
        const ssize_t received = read(s_usb_console_fd, &c, 1);

        if (received == 1) {
            if (c == '\n' && swallow_lf) {
                swallow_lf = false;
                continue;
            }
            swallow_lf = (c == '\r');

            if (c == '\r' || c == '\n') {
                terminal_console_printf("\n");
                if (line_overflow) {
                    terminal_console_printf("Command too long (maximum %u characters).\n",
                                   (unsigned)(TERMINAL_COMMAND_LINE_SIZE - 1));
                } else if (line_length > 0) {
                    line[line_length] = '\0';
                    if (s_console_output_mutex != NULL) {
                        (void)xSemaphoreTakeRecursive(s_console_output_mutex, portMAX_DELAY);
                    }
                    process_command(line);
                    if (s_console_output_mutex != NULL) {
                        (void)xSemaphoreGiveRecursive(s_console_output_mutex);
                    }
                }
                line_length = 0;
                line_overflow = false;
                terminal_console_printf("device> ");
            } else if (c == '\b' || c == 0x7f) {
                if (line_length > 0) {
                    --line_length;
                    terminal_console_printf("\b \b");
                }
                line_overflow = false;
            } else if (isprint((unsigned char)c) || c == '\t') {
                if (line_length < sizeof(line) - 1) {
                    line[line_length++] = c;
                    terminal_console_printf("%c", c);
                } else {
                    line_overflow = true;
                }
            }
        } else if (received < 0 &&
                   errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            ESP_LOGW(TAG, "USB Serial/JTAG read failed (errno=%d)", errno);
            vTaskDelay(pdMS_TO_TICKS(100));
        }

        sys_mon_sample_current_task_stack(SYS_MON_TASK_TERMINAL_USB,
                                          SYS_MON_TERMINAL_TASK_STACK_SIZE_BYTES);
        vTaskDelay(pdMS_TO_TICKS(TERMINAL_COMMAND_POLL_MS));
    }
}

esp_err_t terminal_command_start(void)
{
    if (s_core1_request_queue != NULL || s_core1_response_queue != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    s_core1_request_queue = xQueueCreate(TERMINAL_CORE1_QUEUE_DEPTH,
                                         sizeof(core1_command_request_t));
    s_core1_response_queue = xQueueCreate(TERMINAL_CORE1_QUEUE_DEPTH,
                                          sizeof(core1_command_response_t));
    s_web_command_queue = xQueueCreate(TERMINAL_WEB_COMMAND_QUEUE_DEPTH,
                                       sizeof(terminal_web_command_request_t));
    s_console_output_mutex = xSemaphoreCreateRecursiveMutex();
    s_web_command_state_mutex = xSemaphoreCreateMutex();
    if (s_core1_request_queue == NULL || s_core1_response_queue == NULL ||
        s_web_command_queue == NULL || s_console_output_mutex == NULL ||
        s_web_command_state_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const BaseType_t web_worker_result = xTaskCreatePinnedToCore(
        terminal_web_command_task, "terminal_web_command",
        TERMINAL_WEB_COMMAND_TASK_STACK, NULL, 3, NULL, 0);
    if (web_worker_result != pdPASS) {
        ESP_LOGE(TAG, "Could not create browser command worker");
        return ESP_ERR_NO_MEM;
    }

    /*
     * Keep O_NONBLOCK cleared. ESP-IDF's default USB Serial/JTAG VFS mode
     * reads directly from the hardware RX FIFO when blocking mode is selected.
     * O_NONBLOCK instead checks the driver's RX ring buffer, which does not
     * exist unless usb_serial_jtag_driver_install() was called.
     */
    s_usb_console_fd = open(TERMINAL_USB_VFS_PATH, O_RDWR);
    if (s_usb_console_fd < 0) {
        ESP_LOGE(TAG, "Cannot open %s (errno=%d)", TERMINAL_USB_VFS_PATH, errno);
        return ESP_FAIL;
    }

    s_usb_console_output = fdopen(s_usb_console_fd, "w");
    if (s_usb_console_output == NULL) {
        ESP_LOGE(TAG, "Cannot create USB Serial/JTAG output stream (errno=%d)", errno);
        close(s_usb_console_fd);
        s_usb_console_fd = -1;
        return ESP_FAIL;
    }
    (void)setvbuf(s_usb_console_output, NULL, _IONBF, 0);

    const BaseType_t task_result = xTaskCreatePinnedToCore(
        terminal_command_task, "terminal_command",
        TERMINAL_USB_COMMAND_TASK_STACK, NULL, 4, NULL, 0);
    if (task_result != pdPASS) {
        ESP_LOGE(TAG, "Could not create USB Serial/JTAG command task");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "USB Serial/JTAG command console started on Core 0");
    return ESP_OK;
}

void terminal_command_core1_poll(bool display_ready,
                                 uint16_t display_width,
                                 uint16_t display_height)
{
    if (s_core1_request_queue == NULL || s_core1_response_queue == NULL) {
        return;
    }

    core1_command_request_t request;
    if (xQueueReceive(s_core1_request_queue, &request, 0) != pdPASS) {
        return;
    }

    const bool display_check =
        request.device == COMMAND_DEVICE_DISPLAY &&
        request.operation == COMMAND_OPERATION_CHECK;
    if (display_check) {
        ESP_LOGI(TAG,
                 "Core 1 received display-check request %lu (ready=%s, %ux%u)",
                 (unsigned long)request.request_id,
                 display_ready ? "yes" : "no",
                 (unsigned)display_width, (unsigned)display_height);
    }

    core1_command_response_t response = {
        .request_id = request.request_id,
        .snapshot_error = ESP_ERR_INVALID_STATE,
        .display_ready = display_ready,
        .display_width = display_width,
        .display_height = display_height,
        .active_page = (display_ready && request.device == COMMAND_DEVICE_DISPLAY)
                           ? (uint8_t)lvgl_master_get_active_page() : 0U,
    };

    if (request.operation == COMMAND_OPERATION_DATA) {
        response.snapshot_error = device_data_get_snapshot(&response.snapshot, 0);
    } else if (request.operation == COMMAND_OPERATION_NAVIGATE &&
               request.device == COMMAND_DEVICE_DISPLAY) {
        if (display_ready && request.argument < LVGL_MASTER_PAGE_COUNT) {
            lvgl_master_show_page((lvgl_master_page_t)request.argument);
            response.active_page = (uint8_t)lvgl_master_get_active_page();
            response.navigation_succeeded =
                response.active_page == request.argument;
        }
    } else if (request.operation == COMMAND_OPERATION_LEARN_MORE &&
               request.device == COMMAND_DEVICE_DISPLAY) {
        if (display_ready && request.argument <= 1U) {
            response.learn_more_succeeded =
                dashboard_screen_set_learn_more_popup(request.argument != 0U);
        }
    } else if (request.operation == COMMAND_OPERATION_RESTART_POPUP &&
               request.device == COMMAND_DEVICE_DISPLAY) {
        if (display_ready && request.argument <= 1U) {
            response.restart_popup_succeeded =
                firmware_screen_set_restart_popup(request.argument != 0U);
        }
    }

    if (display_ready && request.device == COMMAND_DEVICE_DISPLAY) {
        if (request.operation == COMMAND_OPERATION_SET_THEME && request.argument <= (uint8_t)UI_THEME_MODE_DARK) {
            top_panel_config_set_theme_mode((ui_theme_mode_t)request.argument);
            response.active_setting = (uint8_t)ui_theme_get_mode();
            response.ui_setting_succeeded = response.active_setting == request.argument;
            response.ui_setting_persisted = true;
        } else if (request.operation == COMMAND_OPERATION_SET_LANGUAGE && request.argument <= (uint8_t)UI_LANGUAGE_INDONESIAN) {
            response.ui_setting_persisted = top_panel_config_set_language((ui_language_t)request.argument);
            response.active_setting = (uint8_t)ui_language_get();
            response.ui_setting_succeeded = response.active_setting == request.argument;
        }
    }

    const BaseType_t response_queued =
        xQueueSend(s_core1_response_queue, &response, 0);
    if (display_check) {
        ESP_LOGI(TAG, "Core 1 display-check response %s",
                 response_queued == pdPASS ? "queued" : "queue-full");
    }
}

#else

esp_err_t terminal_command_start(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t terminal_command_submit_web(const char *command,
                                      uint32_t *request_id)
{
    (void)command;
    (void)request_id;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t terminal_command_get_web_result(uint32_t request_id,
                                          char *output,
                                          size_t output_size,
                                          bool *done,
                                          bool *truncated)
{
    (void)request_id;
    if (output != NULL && output_size > 0U) output[0] = '\0';
    if (done != NULL) *done = false;
    if (truncated != NULL) *truncated = false;
    return ESP_ERR_NOT_SUPPORTED;
}

void terminal_command_core1_poll(bool display_ready,
                                 uint16_t display_width,
                                 uint16_t display_height)
{
    (void)display_ready;
    (void)display_width;
    (void)display_height;
}

#endif
