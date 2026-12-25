#include "web_server_internal.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "project_config.h"
#include "battery_profiles.h"
#include "device_data.h"
#include "telemetry_history.h"
#include "web_auth.h"
#include "esp_err.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sys_mon.h"

static const char *TAG = "web_telemetry";

static const char *device_status_json_name(device_status_t status)
{
    switch (status) {
    case DEVICE_STATUS_DISABLED: return "disabled";
    case DEVICE_STATUS_UNINITIALIZED: return "uninitialized";
    case DEVICE_STATUS_READY: return "ready";
    case DEVICE_STATUS_UNAVAILABLE: return "unavailable";
    case DEVICE_STATUS_RECOVERING: return "recovering";
    default: return "unknown";
    }
}

static void json_format_float(char *buffer, size_t size,
                              float value, bool valid)
{
    if (valid && isfinite(value)) {
        (void)snprintf(buffer, size, "%.3f", (double)value);
    } else if (size > 0U) {
        (void)snprintf(buffer, size, "null");
    }
}

static void json_format_u32(char *buffer, size_t size,
                            uint32_t value, bool valid)
{
    if (valid) {
        (void)snprintf(buffer, size, "%lu", (unsigned long)value);
    } else if (size > 0U) {
        (void)snprintf(buffer, size, "null");
    }
}

static esp_err_t telemetry_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_session(request) != ESP_OK) {
        return ESP_OK;
    }

    device_data_snapshot_t snapshot = {0};
    const esp_err_t error = device_data_get_snapshot(&snapshot, pdMS_TO_TICKS(20));
    if (error == ESP_ERR_NOT_FOUND) {
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(request,
                                  "{\"available\":false,\"reason\":\"no_snapshot\"}");
    }
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Could not read published sensor snapshot: %s",
                 esp_err_to_name(error));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Sensor snapshot is temporarily unavailable.");
    }

    char rtc_datetime[24] = {0};
    char rtc_datetime_json[28] = "null";
    if (snapshot.rtc_time_valid &&
        strftime(rtc_datetime, sizeof(rtc_datetime), "%Y-%m-%dT%H:%M:%S",
                 &snapshot.date_time) > 0U) {
        (void)snprintf(rtc_datetime_json, sizeof(rtc_datetime_json),
                       "\"%s\"", rtc_datetime);
    }

    char rtc_temperature[20], mcu_temperature[20], ds18b20_temperature[20];
    char ina_bus_voltage[20], ina_shunt_voltage[20], ina_current[20], ina_power[20];
    char pzem004_voltage[20], pzem004_current[20], pzem004_power[20];
    char pzem004_frequency[20], pzem004_factor[20], pzem004_energy[20];
    char pzem017_voltage[20], pzem017_current[20], pzem017_power[20], pzem017_energy[20];

    json_format_float(rtc_temperature, sizeof(rtc_temperature),
                      snapshot.rtc_temperature_c, snapshot.rtc_temperature_valid);
    json_format_float(mcu_temperature, sizeof(mcu_temperature),
                      snapshot.mcu_temperature_c, snapshot.mcu_temperature_valid);
    json_format_float(ds18b20_temperature, sizeof(ds18b20_temperature),
                      snapshot.ds18b20_temperature_c,
                      snapshot.ds18b20_temperature_valid);
    json_format_float(ina_bus_voltage, sizeof(ina_bus_voltage),
                      snapshot.ina226.bus_voltage_v, snapshot.ina226_valid);
    json_format_float(ina_shunt_voltage, sizeof(ina_shunt_voltage),
                      snapshot.ina226.shunt_voltage_v, snapshot.ina226_valid);
    json_format_float(ina_current, sizeof(ina_current),
                      snapshot.ina226.current_a, snapshot.ina226_valid);
    json_format_float(ina_power, sizeof(ina_power),
                      snapshot.ina226.power_w, snapshot.ina226_valid);
    json_format_float(pzem004_voltage, sizeof(pzem004_voltage),
                      snapshot.pzem004t.voltage_v, snapshot.pzem004t_valid);
    json_format_float(pzem004_current, sizeof(pzem004_current),
                      snapshot.pzem004t.current_a, snapshot.pzem004t_valid);
    json_format_float(pzem004_power, sizeof(pzem004_power),
                      snapshot.pzem004t.active_power_w, snapshot.pzem004t_valid);
    json_format_float(pzem004_frequency, sizeof(pzem004_frequency),
                      snapshot.pzem004t.frequency_hz, snapshot.pzem004t_valid);
    json_format_float(pzem004_factor, sizeof(pzem004_factor),
                      snapshot.pzem004t.power_factor, snapshot.pzem004t_valid);
    json_format_u32(pzem004_energy, sizeof(pzem004_energy),
                    snapshot.pzem004t.energy_wh, snapshot.pzem004t_valid);
    json_format_float(pzem017_voltage, sizeof(pzem017_voltage),
                      snapshot.pzem017.voltage_v, snapshot.pzem017_valid);
    json_format_float(pzem017_current, sizeof(pzem017_current),
                      snapshot.pzem017.current_a, snapshot.pzem017_valid);
    json_format_float(pzem017_power, sizeof(pzem017_power),
                      snapshot.pzem017.power_w, snapshot.pzem017_valid);
    json_format_u32(pzem017_energy, sizeof(pzem017_energy),
                    snapshot.pzem017.energy_wh, snapshot.pzem017_valid);

    const int64_t now_us = esp_timer_get_time();
    const uint64_t sample_age_ms =
        (snapshot.sampled_at_us > 0 && now_us >= snapshot.sampled_at_us)
            ? (uint64_t)(now_us - snapshot.sampled_at_us) / 1000ULL
            : 0ULL;
    const bool rtc_valid = snapshot.rtc_time_valid || snapshot.rtc_temperature_valid;
    const char *rtc_error = esp_err_to_name(snapshot.rtc_last_error);
    const char *mcu_error = esp_err_to_name(snapshot.mcu_temperature_last_error);
    const char *ds18b20_error =
        esp_err_to_name(snapshot.ds18b20_temperature_last_error);
    const char *ina_error = esp_err_to_name(snapshot.ina226_last_error);
    const char *pzem004_error = esp_err_to_name(snapshot.pzem004t_last_error);
    const char *pzem017_error = esp_err_to_name(snapshot.pzem017_last_error);

    const size_t response_size = 4096U;
    char *response = web_server_alloc_buffer(response_size);
    if (response == NULL) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Not enough memory for sensor telemetry.");
    }
    const int length = snprintf(
        response, response_size,
        "{\"available\":true,\"sequence\":%lu,\"sampled_at_us\":%lld,\"sample_age_ms\":%llu,"
        "\"rtc\":{\"status\":\"%s\",\"valid\":%s,\"time_valid\":%s,\"datetime\":%s,"
        "\"temperature_valid\":%s,\"temperature_c\":%s,\"last_error\":\"%s\",\"last_error_code\":%d,"
        "\"init_attempts\":%lu,\"consecutive_failures\":%lu},"
        "\"mcu_temperature\":{\"status\":\"%s\",\"valid\":%s,\"temperature_c\":%s,\"last_error\":\"%s\",\"last_error_code\":%d},"
        "\"ds18b20\":{\"status\":\"%s\",\"valid\":%s,\"temperature_c\":%s,\"last_error\":\"%s\",\"last_error_code\":%d},"
        "\"ina226\":{\"status\":\"%s\",\"valid\":%s,\"bus_voltage_v\":%s,\"shunt_voltage_v\":%s,"
        "\"current_a\":%s,\"power_w\":%s,\"last_error\":\"%s\",\"last_error_code\":%d,"
        "\"init_attempts\":%lu,\"consecutive_failures\":%lu},"
        "\"pzem004t\":{\"status\":\"%s\",\"valid\":%s,\"voltage_v\":%s,\"current_a\":%s,"
        "\"active_power_w\":%s,\"energy_wh\":%s,\"frequency_hz\":%s,\"power_factor\":%s,"
        "\"alarm\":%s,\"last_error\":\"%s\",\"last_error_code\":%d,"
        "\"init_attempts\":%lu,\"consecutive_failures\":%lu},"
        "\"pzem017\":{\"status\":\"%s\",\"valid\":%s,\"voltage_v\":%s,\"current_a\":%s,"
        "\"power_w\":%s,\"energy_wh\":%s,\"high_voltage_alarm\":%s,\"low_voltage_alarm\":%s,"
        "\"last_error\":\"%s\",\"last_error_code\":%d,\"init_attempts\":%lu,\"consecutive_failures\":%lu},"
        "\"main_battery\":{\"chemistry\":\"%s\",\"capacity_ah\":%.2f,\"capacity_mah\":%lu,\"soc_valid\":false,\"soc_percent\":null},"
        "\"mcu_battery\":{\"soc_valid\":false,\"soc_percent\":null},"
        "\"system\":{\"uptime_seconds\":%lu,"
        "\"memory\":{"
        "\"internal_sram\":{\"valid\":%s,\"total_bytes\":%llu,\"free_bytes\":%llu,\"minimum_free_bytes\":%llu,\"largest_free_block_bytes\":%llu},"
        "\"psram\":{\"valid\":%s,\"total_bytes\":%llu,\"free_bytes\":%llu,\"minimum_free_bytes\":%llu,\"largest_free_block_bytes\":%llu},"
        "\"internal_dma\":{\"valid\":%s,\"total_bytes\":%llu,\"free_bytes\":%llu,\"minimum_free_bytes\":%llu,\"largest_free_block_bytes\":%llu},"
        "\"task_stacks\":{"
        "\"core0_stack\":{\"valid\":%s,\"total_bytes\":%lu,\"minimum_free_bytes\":%lu,\"peak_used_bytes\":%lu},"
        "\"core1_stack\":{\"valid\":%s,\"total_bytes\":%lu,\"minimum_free_bytes\":%lu,\"peak_used_bytes\":%lu},"
        "\"httpd_stack\":{\"valid\":%s,\"total_bytes\":%lu,\"minimum_free_bytes\":%lu,\"peak_used_bytes\":%lu},"
        "\"terminal_usb_stack\":{\"valid\":%s,\"total_bytes\":%lu,\"minimum_free_bytes\":%lu,\"peak_used_bytes\":%lu},"
        "\"terminal_web_stack\":{\"valid\":%s,\"total_bytes\":%lu,\"minimum_free_bytes\":%lu,\"peak_used_bytes\":%lu},"
        "\"control_switch_stack\":{\"valid\":%s,\"total_bytes\":%lu,\"minimum_free_bytes\":%lu,\"peak_used_bytes\":%lu},"
        "\"control_buzzer_stack\":{\"valid\":%s,\"total_bytes\":%lu,\"minimum_free_bytes\":%lu,\"peak_used_bytes\":%lu}}},"
        "\"storage\":{"
        "\"nvs\":{\"valid\":%s,\"partition_size_bytes\":%llu,\"used_entries\":%lu,\"free_entries\":%lu,\"available_entries\":%lu,\"total_entries\":%lu,\"namespace_count\":%lu},"
        "\"sd\":{\"enabled\":%s,\"mounted\":%s,\"valid\":%s,\"total_bytes\":%llu,\"free_bytes\":%llu},"
        "\"littlefs\":{\"partition_present\":%s,\"mounted\":%s,\"valid\":%s,"
        "\"partition_size_bytes\":%llu,\"total_bytes\":%llu,\"used_bytes\":%llu,\"free_bytes\":%llu}}}}",
        (unsigned long)snapshot.sequence,
        (long long)snapshot.sampled_at_us,
        (unsigned long long)sample_age_ms,
        device_status_json_name(snapshot.rtc_status), rtc_valid ? "true" : "false",
        snapshot.rtc_time_valid ? "true" : "false", rtc_datetime_json,
        snapshot.rtc_temperature_valid ? "true" : "false", rtc_temperature,
        rtc_error, (int)snapshot.rtc_last_error,
        (unsigned long)snapshot.rtc_init_attempts,
        (unsigned long)snapshot.rtc_consecutive_failures,
        snapshot.mcu_temperature_valid ? "ready" :
            (snapshot.mcu_temperature_last_error == ESP_ERR_NOT_SUPPORTED ? "disabled" : "unavailable"),
        snapshot.mcu_temperature_valid ? "true" : "false", mcu_temperature,
        mcu_error, (int)snapshot.mcu_temperature_last_error,
        snapshot.ds18b20_temperature_valid ? "ready" :
            (snapshot.ds18b20_temperature_last_error == ESP_ERR_NOT_SUPPORTED ? "disabled" : "unavailable"),
        snapshot.ds18b20_temperature_valid ? "true" : "false",
        ds18b20_temperature, ds18b20_error,
        (int)snapshot.ds18b20_temperature_last_error,
        device_status_json_name(snapshot.ina226_status),
        snapshot.ina226_valid ? "true" : "false", ina_bus_voltage, ina_shunt_voltage,
        ina_current, ina_power, ina_error, (int)snapshot.ina226_last_error,
        (unsigned long)snapshot.ina226_init_attempts,
        (unsigned long)snapshot.ina226_consecutive_failures,
        device_status_json_name(snapshot.pzem004t_status),
        snapshot.pzem004t_valid ? "true" : "false", pzem004_voltage, pzem004_current,
        pzem004_power, pzem004_energy, pzem004_frequency, pzem004_factor,
        snapshot.pzem004t.alarm ? "true" : "false", pzem004_error,
        (int)snapshot.pzem004t_last_error,
        (unsigned long)snapshot.pzem004t_init_attempts,
        (unsigned long)snapshot.pzem004t_consecutive_failures,
        device_status_json_name(snapshot.pzem017_status),
        snapshot.pzem017_valid ? "true" : "false", pzem017_voltage, pzem017_current,
        pzem017_power, pzem017_energy,
        snapshot.pzem017.high_voltage_alarm ? "true" : "false",
        snapshot.pzem017.low_voltage_alarm ? "true" : "false",
        pzem017_error, (int)snapshot.pzem017_last_error,
        (unsigned long)snapshot.pzem017_init_attempts,
        (unsigned long)snapshot.pzem017_consecutive_failures,
        BATTERY_MAIN_PACK_CHEMISTRY,
        (double)BATTERY_MAIN_PACK_CAPACITY_AH,
        (unsigned long)BATTERY_MAIN_PACK_CAPACITY_MAH,
        (unsigned long)snapshot.system.uptime_seconds,
        snapshot.system.internal_sram.valid ? "true" : "false",
        (unsigned long long)snapshot.system.internal_sram.total_bytes,
        (unsigned long long)snapshot.system.internal_sram.free_bytes,
        (unsigned long long)snapshot.system.internal_sram.minimum_free_bytes,
        (unsigned long long)snapshot.system.internal_sram.largest_free_block_bytes,
        snapshot.system.psram.valid ? "true" : "false",
        (unsigned long long)snapshot.system.psram.total_bytes,
        (unsigned long long)snapshot.system.psram.free_bytes,
        (unsigned long long)snapshot.system.psram.minimum_free_bytes,
        (unsigned long long)snapshot.system.psram.largest_free_block_bytes,
        snapshot.system.internal_dma.valid ? "true" : "false",
        (unsigned long long)snapshot.system.internal_dma.total_bytes,
        (unsigned long long)snapshot.system.internal_dma.free_bytes,
        (unsigned long long)snapshot.system.internal_dma.minimum_free_bytes,
        (unsigned long long)snapshot.system.internal_dma.largest_free_block_bytes,
        snapshot.system.task_stacks.core0_stack.valid ? "true" : "false",
        (unsigned long)snapshot.system.task_stacks.core0_stack.total_bytes,
        (unsigned long)snapshot.system.task_stacks.core0_stack.minimum_free_bytes,
        (unsigned long)snapshot.system.task_stacks.core0_stack.peak_used_bytes,
        snapshot.system.task_stacks.core1_stack.valid ? "true" : "false",
        (unsigned long)snapshot.system.task_stacks.core1_stack.total_bytes,
        (unsigned long)snapshot.system.task_stacks.core1_stack.minimum_free_bytes,
        (unsigned long)snapshot.system.task_stacks.core1_stack.peak_used_bytes,
        snapshot.system.task_stacks.httpd_stack.valid ? "true" : "false",
        (unsigned long)snapshot.system.task_stacks.httpd_stack.total_bytes,
        (unsigned long)snapshot.system.task_stacks.httpd_stack.minimum_free_bytes,
        (unsigned long)snapshot.system.task_stacks.httpd_stack.peak_used_bytes,
        snapshot.system.task_stacks.terminal_usb_stack.valid ? "true" : "false",
        (unsigned long)snapshot.system.task_stacks.terminal_usb_stack.total_bytes,
        (unsigned long)snapshot.system.task_stacks.terminal_usb_stack.minimum_free_bytes,
        (unsigned long)snapshot.system.task_stacks.terminal_usb_stack.peak_used_bytes,
        snapshot.system.task_stacks.terminal_web_stack.valid ? "true" : "false",
        (unsigned long)snapshot.system.task_stacks.terminal_web_stack.total_bytes,
        (unsigned long)snapshot.system.task_stacks.terminal_web_stack.minimum_free_bytes,
        (unsigned long)snapshot.system.task_stacks.terminal_web_stack.peak_used_bytes,
        snapshot.system.task_stacks.control_switch_stack.valid ? "true" : "false",
        (unsigned long)snapshot.system.task_stacks.control_switch_stack.total_bytes,
        (unsigned long)snapshot.system.task_stacks.control_switch_stack.minimum_free_bytes,
        (unsigned long)snapshot.system.task_stacks.control_switch_stack.peak_used_bytes,
        snapshot.system.task_stacks.control_buzzer_stack.valid ? "true" : "false",
        (unsigned long)snapshot.system.task_stacks.control_buzzer_stack.total_bytes,
        (unsigned long)snapshot.system.task_stacks.control_buzzer_stack.minimum_free_bytes,
        (unsigned long)snapshot.system.task_stacks.control_buzzer_stack.peak_used_bytes,
        snapshot.system.nvs.valid ? "true" : "false",
        (unsigned long long)snapshot.system.nvs.partition_size_bytes,
        (unsigned long)snapshot.system.nvs.used_entries,
        (unsigned long)snapshot.system.nvs.free_entries,
        (unsigned long)snapshot.system.nvs.available_entries,
        (unsigned long)snapshot.system.nvs.total_entries,
        (unsigned long)snapshot.system.nvs.namespace_count,
        snapshot.system.sd.enabled ? "true" : "false",
        snapshot.system.sd.mounted ? "true" : "false",
        snapshot.system.sd.valid ? "true" : "false",
        (unsigned long long)snapshot.system.sd.total_bytes,
        (unsigned long long)snapshot.system.sd.free_bytes,
        snapshot.system.littlefs.partition_present ? "true" : "false",
        snapshot.system.littlefs.mounted ? "true" : "false",
        snapshot.system.littlefs.valid ? "true" : "false",
        (unsigned long long)snapshot.system.littlefs.partition_size_bytes,
        (unsigned long long)snapshot.system.littlefs.total_bytes,
        (unsigned long long)snapshot.system.littlefs.used_bytes,
        (unsigned long long)snapshot.system.littlefs.free_bytes);

    if (length < 0 || (size_t)length >= response_size) {
        ESP_LOGE(TAG, "Sensor telemetry JSON exceeded response buffer");
        heap_caps_free(response);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Sensor telemetry response is too large.");
    }

    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    const esp_err_t send_error = httpd_resp_send(request, response, length);
    heap_caps_free(response);
    return send_error;
}



static bool telemetry_history_json_append(char *buffer, size_t capacity,
                                          size_t *used, const char *format, ...)
{
    if (buffer == NULL || used == NULL || format == NULL || *used >= capacity)
        return false;
    va_list args;
    va_start(args, format);
    const int length = vsnprintf(buffer + *used, capacity - *used, format, args);
    va_end(args);
    if (length < 0 || (size_t)length >= capacity - *used) return false;
    *used += (size_t)length;
    return true;
}

static esp_err_t telemetry_history_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_session(request) != ESP_OK) return ESP_OK;

    char date[TELEMETRY_HISTORY_DATE_LENGTH] = {0};
    char missing[24] = {0};
    char query[128] = {0};
    const size_t query_length = httpd_req_get_url_query_len(request);
    if (query_length >= sizeof(query)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "History query is too long.");
    }
    if (query_length > 0U &&
        httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Invalid history query.");
    }

    if (query_length > 0U) {
        (void)httpd_query_key_value(query, "date", date, sizeof(date));
        (void)httpd_query_key_value(query, "missing", missing, sizeof(missing));
    }

    if (date[0] == '\0' &&
        telemetry_history_get_today_date(date) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Local date is not available.");
    }

    telemetry_history_missing_policy_t policy =
        TELEMETRY_HISTORY_MISSING_UNAVAILABLE;
    if (missing[0] != '\0') {
        if (strcmp(missing, "zero") == 0) {
            policy = TELEMETRY_HISTORY_MISSING_ZERO;
        } else if (strcmp(missing, "unavailable") != 0) {
            return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                       "missing must be unavailable or zero.");
        }
    }

    telemetry_history_snapshot_t *history =
        web_server_alloc_buffer(sizeof(*history));
    if (history == NULL) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Not enough memory for telemetry history.");
    }

    esp_err_t error = ESP_ERR_NOT_FOUND;
    if (telemetry_history_copy_today(history) == ESP_OK &&
        strcmp(history->date, date) == 0) {
        error = history->file_available ? ESP_OK : ESP_ERR_NOT_FOUND;
        if (policy == TELEMETRY_HISTORY_MISSING_ZERO) {
            for (size_t i = 0U; i < history->count; ++i) {
                telemetry_history_point_t *point = &history->points[i];
                if (!point->pzem017_voltage_valid) {
                    point->pzem017_voltage_v = 0.0f;
                    point->pzem017_voltage_zero_filled = true;
                }
                if (!point->pzem004t_power_valid) {
                    point->pzem004t_active_power_w = 0.0f;
                    point->pzem004t_power_zero_filled = true;
                }
                if (!point->ina226_power_valid) {
                    point->ina226_power_w = 0.0f;
                    point->ina226_power_zero_filled = true;
                }
            }
        }
    } else {
        error = telemetry_history_read_day(date, policy, history);
    }

    if (error == ESP_ERR_INVALID_ARG) {
        heap_caps_free(history);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "The requested history date is invalid.");
    }
    if (error != ESP_OK && error != ESP_ERR_NOT_FOUND) {
        heap_caps_free(history);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Telemetry history is temporarily unavailable.");
    }

    const size_t response_size = 32768U;
    char *response = web_server_alloc_buffer(response_size);
    if (response == NULL) {
        heap_caps_free(history);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Not enough memory to format telemetry history.");
    }

    size_t used = 0U;
    bool ok = telemetry_history_json_append(
        response, response_size, &used,
        "{\"available\":%s,\"reason\":\"%s\",\"date\":\"%s\","
        "\"missing_policy\":\"%s\",\"truncated\":%s,\"count\":%u,\"samples\":[",
        history->file_available ? "true" : "false",
        history->file_available ? "ok" : "no_file",
        history->date,
        policy == TELEMETRY_HISTORY_MISSING_ZERO ? "zero" : "unavailable",
        history->truncated ? "true" : "false",
        (unsigned)history->count);

    for (size_t i = 0U; ok && i < history->count; ++i) {
        const telemetry_history_point_t *point = &history->points[i];
        char p017[24] = "null";
        char p004[24] = "null";
        char ina[24] = "null";
        if (point->pzem017_voltage_valid || point->pzem017_voltage_zero_filled)
            (void)snprintf(p017, sizeof(p017), "%.6g",
                           (double)point->pzem017_voltage_v);
        if (point->pzem004t_power_valid || point->pzem004t_power_zero_filled)
            (void)snprintf(p004, sizeof(p004), "%.6g",
                           (double)point->pzem004t_active_power_w);
        if (point->ina226_power_valid || point->ina226_power_zero_filled)
            (void)snprintf(ina, sizeof(ina), "%.6g",
                           (double)point->ina226_power_w);

        ok = telemetry_history_json_append(
            response, response_size, &used,
            "%s{\"epoch_ms\":%llu,\"sequence\":%lu,"
            "\"pzem017_voltage_v\":%s,\"pzem017_voltage_valid\":%s,"
            "\"pzem017_voltage_zero_filled\":%s,"
            "\"pzem004t_active_power_w\":%s,\"pzem004t_power_valid\":%s,"
            "\"pzem004t_power_zero_filled\":%s,"
            "\"ina226_power_w\":%s,\"ina226_power_valid\":%s,"
            "\"ina226_power_zero_filled\":%s}",
            i == 0U ? "" : ",",
            (unsigned long long)point->epoch_ms,
            (unsigned long)point->sequence,
            p017, point->pzem017_voltage_valid ? "true" : "false",
            point->pzem017_voltage_zero_filled ? "true" : "false",
            p004, point->pzem004t_power_valid ? "true" : "false",
            point->pzem004t_power_zero_filled ? "true" : "false",
            ina, point->ina226_power_valid ? "true" : "false",
            point->ina226_power_zero_filled ? "true" : "false");
    }
    if (ok) {
        ok = telemetry_history_json_append(response, response_size, &used, "]}");
    }
    heap_caps_free(history);

    if (!ok) {
        heap_caps_free(response);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Telemetry history response is too large.");
    }

    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    const esp_err_t send_error = httpd_resp_send(request, response, used);
    heap_caps_free(response);
    return send_error;
}


esp_err_t web_telemetry_register(httpd_handle_t server)
{
    static const httpd_uri_t telemetry_uri = {
        .uri = "/api/telemetry",
        .method = HTTP_GET,
        .handler = telemetry_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t telemetry_history_uri = {
        .uri = "/api/telemetry/history",
        .method = HTTP_GET,
        .handler = telemetry_history_get_handler,
        .user_ctx = NULL,
    };

    esp_err_t error = httpd_register_uri_handler(server, &telemetry_uri);
    if (error == ESP_OK) {
        error = httpd_register_uri_handler(server, &telemetry_history_uri);
    }
    return error;
}
