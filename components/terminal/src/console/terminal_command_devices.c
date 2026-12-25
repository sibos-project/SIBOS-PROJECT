#include "project_config.h"

#if SIBOS_CFG_TERMINAL_COMMAND_ENABLE

#include "terminal_command_internal.h"

#include <time.h>
#include <strings.h>

#include "device_monitor.h"
#include "esp_timer.h"
#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
#include "sd_card.h"
#endif

static const char *command_device_name(command_device_t device)
{
    switch (device) {
    case COMMAND_DEVICE_INA226: return "INA226";
    case COMMAND_DEVICE_DS3231: return "DS3231";
    case COMMAND_DEVICE_DS18B20: return "DS18B20";
    case COMMAND_DEVICE_PZEM017: return "PZEM-017";
    case COMMAND_DEVICE_PZEM004T: return "PZEM-004T";
    case COMMAND_DEVICE_SD_CARD: return "SD Card";
    case COMMAND_DEVICE_DISPLAY: return "Display";
    default: return "Unknown";
    }
}

static bool parse_device(const char *token, command_device_t *device)
{
    if (strcasecmp(token, "ina") == 0) {
        *device = COMMAND_DEVICE_INA226;
    } else if (strcasecmp(token, "rtc") == 0) {
        *device = COMMAND_DEVICE_DS3231;
    } else if (strcasecmp(token, "dsb") == 0) {
        *device = COMMAND_DEVICE_DS18B20;
    } else if (strcasecmp(token, "pzdc") == 0) {
        *device = COMMAND_DEVICE_PZEM017;
    } else if (strcasecmp(token, "pzac") == 0) {
        *device = COMMAND_DEVICE_PZEM004T;
    } else if (strcasecmp(token, "card") == 0) {
        *device = COMMAND_DEVICE_SD_CARD;
    } else if (strcasecmp(token, "disp") == 0) {
        *device = COMMAND_DEVICE_DISPLAY;
    } else {
        return false;
    }
    return true;
}

static void print_sample_metadata(const device_data_snapshot_t *snapshot)
{
    const int64_t age_us = esp_timer_get_time() - snapshot->sampled_at_us;
    terminal_console_printf("Snapshot #%lu, age %.3f s\n",
                   (unsigned long)snapshot->sequence,
                   age_us >= 0 ? (double)age_us / 1000000.0 : 0.0);
}

static void print_device_status(const char *name,
                                device_status_t status,
                                esp_err_t last_error,
                                uint32_t init_attempts,
                                uint32_t consecutive_failures,
                                int64_t last_success_us,
                                int64_t next_retry_us)
{
    const int64_t now_us = esp_timer_get_time();

    terminal_console_printf("%s: %s\n", name, device_status_name(status));
    terminal_console_printf("  Init attempts: %lu | Consecutive failures: %lu\n",
                   (unsigned long)init_attempts,
                   (unsigned long)consecutive_failures);

    if (last_error == ESP_OK) {
        terminal_console_printf("  Last communication: OK\n");
    } else {
        terminal_console_printf("  Last error: %s\n", esp_err_to_name(last_error));
    }

    if (last_success_us > 0 && now_us >= last_success_us) {
        terminal_console_printf("  Last success: %.3f s ago\n",
                       (double)(now_us - last_success_us) / 1000000.0);
    } else {
        terminal_console_printf("  Last success: not recorded\n");
    }

    if (next_retry_us > now_us) {
        terminal_console_printf("  Next retry: in %.3f s\n",
                       (double)(next_retry_us - now_us) / 1000000.0);
    } else if (status == DEVICE_STATUS_UNINITIALIZED ||
               status == DEVICE_STATUS_UNAVAILABLE ||
               status == DEVICE_STATUS_RECOVERING) {
        terminal_console_printf("  Next retry: due\n");
    }
}

static esp_err_t load_latest_snapshot(device_data_snapshot_t *snapshot)
{
    esp_err_t err = device_data_get_snapshot(snapshot, 0);
    if (err == ESP_ERR_NOT_FOUND) {
        terminal_console_printf("No device snapshot has been published yet.\n");
    } else if (err != ESP_OK) {
        terminal_console_printf("Could not retrieve device snapshot: %s\n",
                       esp_err_to_name(err));
    }
    return err;
}

static void execute_check_core0(command_device_t device)
{
    if (device == COMMAND_DEVICE_SD_CARD) {
#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
        if (sd_card_is_mounted()) {
            terminal_console_printf("SD Card: MOUNTED (already available at the application mount point)\n");
            return;
        }

        /*
         * Mounting is the non-destructive presence/connectivity check for this
         * SPI SD interface. Formatting is explicitly disabled; a failed mount
         * must never erase or reformat the card.
         */
        const esp_err_t mount_err = sd_card_mount("/sdcard", false);
        if (mount_err == ESP_OK) {
            terminal_console_printf("SD Card: READY (mounted at /sdcard)\n");
            terminal_console_printf("  Formatting: disabled\n");
        } else {
            terminal_console_printf("SD Card: NOT READY\n");
            terminal_console_printf("  Mount error: %s\n", esp_err_to_name(mount_err));
            terminal_console_printf("  Formatting: disabled; mount did not request a format\n");
        }
#else
        terminal_console_printf("SD Card: not included in this build.\n");
#endif
        return;
    }

    device_data_snapshot_t snapshot = {0};
    if (load_latest_snapshot(&snapshot) != ESP_OK) {
        return;
    }

    print_sample_metadata(&snapshot);
    switch (device) {
    case COMMAND_DEVICE_INA226:
        print_device_status("INA226", snapshot.ina226_status,
                            snapshot.ina226_last_error,
                            snapshot.ina226_init_attempts,
                            snapshot.ina226_consecutive_failures,
                            snapshot.ina226_last_success_us,
                            snapshot.ina226_next_retry_us);
        break;

    case COMMAND_DEVICE_DS18B20:
        terminal_console_printf("DS18B20: %s\n",
                       snapshot.ds18b20_temperature_valid ? "READY" : "NOT READY");
        terminal_console_printf("  Last error: %s\n",
                       esp_err_to_name(snapshot.ds18b20_temperature_last_error));
        if (snapshot.ds18b20_temperature_valid) {
            terminal_console_printf("  Temperature: %.2f C\n",
                           snapshot.ds18b20_temperature_c);
        }
        break;

    case COMMAND_DEVICE_DS3231:
        print_device_status("DS3231", snapshot.rtc_status,
                            snapshot.rtc_last_error,
                            snapshot.rtc_init_attempts,
                            snapshot.rtc_consecutive_failures,
                            snapshot.rtc_last_success_us,
                            snapshot.rtc_next_retry_us);
        break;

    case COMMAND_DEVICE_PZEM017:
        print_device_status("PZEM-017", snapshot.pzem017_status,
                            snapshot.pzem017_last_error,
                            snapshot.pzem017_init_attempts,
                            snapshot.pzem017_consecutive_failures,
                            snapshot.pzem017_last_success_us,
                            snapshot.pzem017_next_retry_us);
        break;

    case COMMAND_DEVICE_PZEM004T:
        print_device_status("PZEM-004T", snapshot.pzem004t_status,
                            snapshot.pzem004t_last_error,
                            snapshot.pzem004t_init_attempts,
                            snapshot.pzem004t_consecutive_failures,
                            snapshot.pzem004t_last_success_us,
                            snapshot.pzem004t_next_retry_us);
        break;

    default:
        terminal_console_printf("Unsupported Core 0 check request.\n");
        break;
    }
}


static void print_measurements(command_device_t device,
                               const device_data_snapshot_t *snapshot)
{
    print_sample_metadata(snapshot);

    switch (device) {
    case COMMAND_DEVICE_INA226:
        if (!snapshot->ina226_valid) {
            terminal_console_printf("INA226 has no valid measurement in the latest snapshot.\n");
            terminal_console_printf("Status: %s | Last error: %s\n",
                           device_status_name(snapshot->ina226_status),
                           esp_err_to_name(snapshot->ina226_last_error));
            return;
        }
        terminal_console_printf("INA226 measurements\n");
        terminal_console_printf("  Bus voltage : %.3f V\n", snapshot->ina226.bus_voltage_v);
        terminal_console_printf("  Shunt voltage: %.3f mV\n",
                       snapshot->ina226.shunt_voltage_v * 1000.0f);
        terminal_console_printf("  Current     : %.3f A\n", snapshot->ina226.current_a);
        terminal_console_printf("  Power       : %.3f W\n", snapshot->ina226.power_w);
        break;

    case COMMAND_DEVICE_DS3231:
        if (!snapshot->rtc_time_valid && !snapshot->rtc_temperature_valid) {
            terminal_console_printf("DS3231 has no valid time or temperature in the latest snapshot.\n");
            terminal_console_printf("Status: %s | Last error: %s\n",
                           device_status_name(snapshot->rtc_status),
                           esp_err_to_name(snapshot->rtc_last_error));
            return;
        }
        terminal_console_printf("DS3231 measurements\n");
        if (snapshot->rtc_time_valid) {
            const struct tm *t = &snapshot->date_time;
            terminal_console_printf("  Date: %04d-%02d-%02d\n",
                           t->tm_year + 1900, t->tm_mon + 1, t->tm_mday);
            terminal_console_printf("  Time: %02d:%02d:%02d\n",
                           t->tm_hour, t->tm_min, t->tm_sec);
        } else {
            terminal_console_printf("  Date/time: invalid (%s)\n",
                           esp_err_to_name(snapshot->rtc_last_error));
        }
        if (snapshot->rtc_temperature_valid) {
            terminal_console_printf("  Temperature: %.2f C\n", snapshot->rtc_temperature_c);
        } else {
            terminal_console_printf("  Temperature: unavailable\n");
        }
        break;

    case COMMAND_DEVICE_DS18B20:
        if (!snapshot->ds18b20_temperature_valid) {
            terminal_console_printf("DS18B20 has no valid measurement in the latest snapshot.\n");
            terminal_console_printf("Last error: %s\n",
                           esp_err_to_name(snapshot->ds18b20_temperature_last_error));
            return;
        }
        terminal_console_printf("DS18B20 measurements\n");
        terminal_console_printf("  Temperature: %.2f C\n",
                       snapshot->ds18b20_temperature_c);
        break;

    case COMMAND_DEVICE_PZEM004T:
        if (!snapshot->pzem004t_valid) {
            terminal_console_printf("PZEM-004T has no valid measurement in the latest snapshot.\n");
            terminal_console_printf("Status: %s | Last error: %s\n",
                           device_status_name(snapshot->pzem004t_status),
                           esp_err_to_name(snapshot->pzem004t_last_error));
            return;
        }
        terminal_console_printf("PZEM-004T (AC) measurements\n");
        terminal_console_printf("  Voltage    : %.1f V\n", snapshot->pzem004t.voltage_v);
        terminal_console_printf("  Current    : %.3f A\n", snapshot->pzem004t.current_a);
        terminal_console_printf("  Active power: %.1f W\n", snapshot->pzem004t.active_power_w);
        terminal_console_printf("  Frequency  : %.2f Hz\n", snapshot->pzem004t.frequency_hz);
        terminal_console_printf("  Power factor: %.2f\n", snapshot->pzem004t.power_factor);
        terminal_console_printf("  Energy     : %lu Wh\n",
                       (unsigned long)snapshot->pzem004t.energy_wh);
        terminal_console_printf("  Alarm      : %s\n",
                       snapshot->pzem004t.alarm ? "ON" : "off");
        break;

    case COMMAND_DEVICE_PZEM017:
        if (!snapshot->pzem017_valid) {
            terminal_console_printf("PZEM-017 has no valid measurement in the latest snapshot.\n");
            terminal_console_printf("Status: %s | Last error: %s\n",
                           device_status_name(snapshot->pzem017_status),
                           esp_err_to_name(snapshot->pzem017_last_error));
            return;
        }
        terminal_console_printf("PZEM-017 (DC) measurements\n");
        terminal_console_printf("  Voltage    : %.2f V\n", snapshot->pzem017.voltage_v);
        terminal_console_printf("  Current    : %.2f A\n", snapshot->pzem017.current_a);
        terminal_console_printf("  Power      : %.1f W\n", snapshot->pzem017.power_w);
        terminal_console_printf("  Energy     : %lu Wh\n",
                       (unsigned long)snapshot->pzem017.energy_wh);
        terminal_console_printf("  HV alarm   : %s\n",
                       snapshot->pzem017.high_voltage_alarm ? "ON" : "off");
        terminal_console_printf("  LV alarm   : %s\n",
                       snapshot->pzem017.low_voltage_alarm ? "ON" : "off");
        break;

    default:
        terminal_console_printf("No measurement output is available for %s.\n",
                       command_device_name(device));
        break;
    }

    terminal_console_printf("  Device status: %s\n",
                   device_status_name(device == COMMAND_DEVICE_DS18B20
                                          ? (snapshot->ds18b20_temperature_valid
                                                 ? DEVICE_STATUS_READY
                                                 : DEVICE_STATUS_UNAVAILABLE)
                                      : device == COMMAND_DEVICE_INA226
                                          ? snapshot->ina226_status
                                      : device == COMMAND_DEVICE_DS3231
                                          ? snapshot->rtc_status
                                      : device == COMMAND_DEVICE_PZEM004T
                                          ? snapshot->pzem004t_status
                                          : snapshot->pzem017_status));
}



static void execute_data(command_device_t device, uint8_t target_core)
{
    if (device == COMMAND_DEVICE_SD_CARD) {
        terminal_console_printf("'card data' is reserved for a future implementation.\n");
        return;
    }
    if (device == COMMAND_DEVICE_DISPLAY) {
        terminal_console_printf("'disp data' is not supported; Display only provides 'check'.\n");
        return;
    }

    device_data_snapshot_t snapshot = {0};
    if (target_core == 0) {
        if (load_latest_snapshot(&snapshot) != ESP_OK) {
            return;
        }
    } else {
        core1_command_response_t response = {0};
        esp_err_t err = terminal_command_request_core1(device, COMMAND_OPERATION_DATA, 0U, &response);
        if (err != ESP_OK) {
            terminal_console_printf("Core 1 did not return the data request: %s\n",
                           esp_err_to_name(err));
            return;
        }
        if (response.snapshot_error != ESP_OK) {
            terminal_console_printf("Core 1 could not retrieve the latest snapshot: %s\n",
                           esp_err_to_name(response.snapshot_error));
            return;
        }
        snapshot = response.snapshot;
    }

    terminal_console_printf("Data request handled by Core %u (%s)\n",
                   (unsigned)target_core, command_device_name(device));
    print_measurements(device, &snapshot);
}

static void execute_display_check(void)
{
    core1_command_response_t response = {0};
    esp_err_t err = terminal_command_request_core1(COMMAND_DEVICE_DISPLAY,
                                  COMMAND_OPERATION_CHECK, 0U, &response);
    if (err != ESP_OK) {
        terminal_console_printf("Core 1 did not return the display check: %s\n",
                       esp_err_to_name(err));
        return;
    }

    terminal_console_printf("Display: %s\n",
                   response.display_ready ? "READY" : "NOT READY");
    if (response.display_ready) {
        terminal_console_printf("  Resolution: %u x %u\n",
                       (unsigned)response.display_width,
                       (unsigned)response.display_height);
    }
    terminal_console_printf("  Owner: Core 1 (LVGL)\n");
}


void terminal_command_handle_device(char **tokens, size_t token_count)
{
    if (tokens == NULL || token_count == 0U) return;

    command_device_t device;
    if (!parse_device(tokens[0], &device)) {
        terminal_console_printf("Unknown device '%s'. Type 'help' for commands.\n", tokens[0]);
        return;
    }
    if (token_count < 2U) {
        terminal_console_printf("Missing operation. Use 'check' or 'data'.\n");
        return;
    }

    const char *operation = tokens[1];
    const size_t remaining = token_count - 2U;
    if (strcasecmp(operation, "check") == 0) {
        if (remaining != 0U) {
            terminal_console_printf("A 'check' command cannot include a core argument.\n");
        } else if (device == COMMAND_DEVICE_DISPLAY) {
            execute_display_check();
        } else {
            execute_check_core0(device);
        }
        return;
    }

    if (strcasecmp(operation, "data") == 0) {
        uint8_t target_core = 0U;
        if (remaining > 1U) {
            terminal_console_printf("Usage: <device> data [core0|core1]\n");
            return;
        }
        if (remaining == 1U) {
            if (strcasecmp(tokens[2], "core0") == 0) target_core = 0U;
            else if (strcasecmp(tokens[2], "core1") == 0) target_core = 1U;
            else {
                terminal_console_printf("Unknown core '%s'. Use core0 or core1.\n", tokens[2]);
                return;
            }
        }
        execute_data(device, target_core);
        return;
    }

    terminal_console_printf("Unknown operation '%s'. Use 'check' or 'data'.\n", operation);
}

#endif /* SIBOS_CFG_TERMINAL_COMMAND_ENABLE */
