#include "web_server_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "web_auth.h"
#include "console/terminal_command.h"
#include "console/terminal_log.h"

#define WEB_TERMINAL_LOG_BATCH_MAX 24U
#define WEB_TERMINAL_LOG_ESCAPED_SIZE ((TERMINAL_LOG_ENTRY_TEXT_MAX * 6U) + 1U)
#define WEB_TERMINAL_LOG_RESPONSE_SIZE \
    (WEB_TERMINAL_LOG_BATCH_MAX * (WEB_TERMINAL_LOG_ESCAPED_SIZE + 112U) + 256U)

typedef struct {
    terminal_log_entry_t entries[WEB_TERMINAL_LOG_BATCH_MAX];
    char escaped[WEB_TERMINAL_LOG_ESCAPED_SIZE];
    char response[WEB_TERMINAL_LOG_RESPONSE_SIZE];
} web_terminal_logs_workspace_t;

typedef struct {
    char output[TERMINAL_COMMAND_WEB_OUTPUT_MAX];
    char escaped[(TERMINAL_COMMAND_WEB_OUTPUT_MAX * 6U) + 1U];
    char response[(TERMINAL_COMMAND_WEB_OUTPUT_MAX * 6U) + 192U];
} web_terminal_command_workspace_t;

static bool terminal_read_query_u32(httpd_req_t *request,
                                    const char *key,
                                    uint32_t default_value,
                                    uint32_t *value)
{
    if (request == NULL || key == NULL || value == NULL) return false;
    *value = default_value;

    char query[96] = {0};
    if (httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK) {
        return true;
    }

    char text[16] = {0};
    if (httpd_query_key_value(query, key, text, sizeof(text)) != ESP_OK) {
        return true;
    }
    if (text[0] == '\0') return false;

    for (size_t index = 0U; text[index] != '\0'; ++index) {
        if (text[index] < '0' || text[index] > '9') return false;
    }

    char *end = NULL;
    const unsigned long parsed = strtoul(text, &end, 10);
    if (end == text || end == NULL || *end != '\0' ||
        parsed > UINT32_MAX) {
        return false;
    }
    *value = (uint32_t)parsed;
    return true;
}

static esp_err_t terminal_service_unavailable(httpd_req_t *request,
                                                const char *message)
{
    httpd_resp_set_status(request, "503 Service Unavailable");
    httpd_resp_set_type(request, "text/plain");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, message);
}

static esp_err_t terminal_logs_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;

    uint32_t after_sequence = 0U;
    uint32_t limit_value = 20U;
    if (!terminal_read_query_u32(request, "after", 0U, &after_sequence) ||
        !terminal_read_query_u32(request, "limit", 20U, &limit_value)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Invalid log cursor or batch size.");
    }
    if (limit_value == 0U) limit_value = 1U;
    if (limit_value > WEB_TERMINAL_LOG_BATCH_MAX) {
        limit_value = WEB_TERMINAL_LOG_BATCH_MAX;
    }

    web_terminal_logs_workspace_t *workspace =
        web_server_alloc_buffer(sizeof(*workspace));
    if (workspace == NULL) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Not enough memory for the log response.");
    }

    size_t count = 0U;
    uint32_t latest_sequence = 0U;
    bool dropped = false;
    const esp_err_t read_error = terminal_log_read_since(
        after_sequence, workspace->entries, limit_value, &count,
        &latest_sequence, &dropped);
    if (read_error != ESP_OK) {
        heap_caps_free(workspace);
        return terminal_service_unavailable(
            request, "Application log capture is unavailable.");
    }

    size_t used = (size_t)snprintf(
        workspace->response, sizeof(workspace->response),
        "{\"entries\":[");
    for (size_t index = 0U; index < count && used < sizeof(workspace->response);
         ++index) {
        const terminal_log_entry_t *entry = &workspace->entries[index];
        web_server_json_escape_string(entry->text, workspace->escaped,
                           sizeof(workspace->escaped));
        const int written = snprintf(
            workspace->response + used, sizeof(workspace->response) - used,
            "%s{\"sequence\":%lu,\"time_ms\":%lu,\"level\":\"%c\",\"text\":\"%s\"}",
            index == 0U ? "" : ",",
            (unsigned long)entry->sequence,
            (unsigned long)entry->timestamp_ms,
            entry->level, workspace->escaped);
        if (written < 0 || (size_t)written >= sizeof(workspace->response) - used) {
            heap_caps_free(workspace);
            return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                       "Log response exceeded its buffer.");
        }
        used += (size_t)written;
    }

    const int ending = snprintf(
        workspace->response + used, sizeof(workspace->response) - used,
        "],\"latest\":%lu,\"boot_id\":%lu,\"dropped\":%s}",
        (unsigned long)latest_sequence,
        (unsigned long)terminal_log_boot_id(),
        dropped ? "true" : "false");
    if (ending < 0 || (size_t)ending >= sizeof(workspace->response) - used) {
        heap_caps_free(workspace);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Log response exceeded its buffer.");
    }

    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    const esp_err_t send_error = httpd_resp_sendstr(request, workspace->response);
    heap_caps_free(workspace);
    return send_error;
}

static esp_err_t terminal_command_post_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;
    if (!web_auth_origin_is_same_site(request)) {
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN,
                                   "Same-origin HTTP request required.");
    }
    if (request->content_len < 1 ||
        request->content_len >= TERMINAL_COMMAND_WEB_MAX_LENGTH) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Command length is invalid.");
    }

    char command[TERMINAL_COMMAND_WEB_MAX_LENGTH] = {0};
    size_t received_total = 0U;
    const size_t expected = (size_t)request->content_len;
    while (received_total < expected) {
        const int received = httpd_req_recv(
            request, command + received_total, expected - received_total);
        if (received <= 0) {
            return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                       "Command body could not be read.");
        }
        received_total += (size_t)received;
    }
    command[received_total] = '\0';

    uint32_t request_id = 0U;
    const esp_err_t submit_error =
        terminal_command_submit_web(command, &request_id);
    if (submit_error == ESP_ERR_INVALID_STATE) {
        httpd_resp_set_status(request, "409 Conflict");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(
            request, "{\"ok\":false,\"error\":\"command_busy\"}");
    }
    if (submit_error == ESP_ERR_NOT_SUPPORTED) {
        return terminal_service_unavailable(
            request, "Browser command worker is not enabled.");
    }
    if (submit_error != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Command is empty or contains unsupported characters.");
    }

    char response[64];
    (void)snprintf(response, sizeof(response),
                   "{\"ok\":true,\"id\":%lu}",
                   (unsigned long)request_id);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, response);
}

static esp_err_t terminal_command_result_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;

    uint32_t request_id = 0U;
    if (!terminal_read_query_u32(request, "id", 0U, &request_id) ||
        request_id == 0U) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "A valid command ID is required.");
    }

    web_terminal_command_workspace_t *workspace =
        web_server_alloc_buffer(sizeof(*workspace));
    if (workspace == NULL) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Not enough memory for the command result.");
    }

    bool done = false;
    bool truncated = false;
    const esp_err_t read_error = terminal_command_get_web_result(
        request_id, workspace->output, sizeof(workspace->output),
        &done, &truncated);
    if (read_error != ESP_OK) {
        heap_caps_free(workspace);
        if (read_error == ESP_ERR_NOT_FOUND) {
            return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                       "Command result is no longer available.");
        }
        return terminal_service_unavailable(
            request, "Browser command worker is not available.");
    }

    web_server_json_escape_string(workspace->output, workspace->escaped,
                       sizeof(workspace->escaped));
    (void)snprintf(workspace->response, sizeof(workspace->response),
                   "{\"id\":%lu,\"done\":%s,\"truncated\":%s,\"output\":\"%s\"}",
                   (unsigned long)request_id,
                   done ? "true" : "false",
                   truncated ? "true" : "false",
                   workspace->escaped);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    const esp_err_t send_error = httpd_resp_sendstr(request, workspace->response);
    heap_caps_free(workspace);
    return send_error;
}

esp_err_t web_terminal_register(httpd_handle_t server)
{
    static const httpd_uri_t terminal_logs_uri = {
        .uri = "/api/terminal/logs",
        .method = HTTP_GET,
        .handler = terminal_logs_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t terminal_command_uri = {
        .uri = "/api/terminal/command",
        .method = HTTP_POST,
        .handler = terminal_command_post_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t terminal_command_result_uri = {
        .uri = "/api/terminal/command/result",
        .method = HTTP_GET,
        .handler = terminal_command_result_get_handler,
        .user_ctx = NULL,
    };

    esp_err_t error = httpd_register_uri_handler(server, &terminal_logs_uri);
    if (error == ESP_OK) {
        error = httpd_register_uri_handler(server, &terminal_command_uri);
    }
    if (error == ESP_OK) {
        error = httpd_register_uri_handler(server, &terminal_command_result_uri);
    }
    return error;
}
