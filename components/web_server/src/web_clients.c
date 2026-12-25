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
#include "web_server.h"

static bool client_action_read_id(httpd_req_t *request, uint32_t *value)
{
    if (request == NULL || value == NULL || request->content_len < 1 ||
        request->content_len > 10) {
        return false;
    }

    char body[11] = {0};
    size_t received_total = 0U;
    const size_t expected = (size_t)request->content_len;
    while (received_total < expected) {
        const int received = httpd_req_recv(
            request, body + received_total, (size_t)(expected - received_total));
        if (received <= 0) return false;
        received_total += (size_t)received;
    }
    body[received_total] = '\0';
    for (size_t index = 0U; index < received_total; ++index) {
        if (body[index] < '0' || body[index] > '9') return false;
    }

    char *end = NULL;
    const unsigned long parsed = strtoul(body, &end, 10);
    if (end == body || end == NULL || *end != '\0' || parsed == 0UL ||
        parsed > UINT32_MAX) {
        return false;
    }
    *value = (uint32_t)parsed;
    return true;
}

static esp_err_t visitor_nudge_status_get_handler(httpd_req_t *request)
{
    bool rate_limited = false;
    const uint32_t visitor_id = web_server_track_http_client_ex(
        request, true, &rate_limited);
    if (rate_limited) {
        httpd_resp_set_status(request, "429 Too Many Requests");
        httpd_resp_set_hdr(request, "Retry-After", "3");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(
            request, "{\"visitor\":true,\"rate_limited\":true}");
    }

    const uint32_t sequence = web_server_get_visitor_nudge_sequence(visitor_id);
    char response[112];
    (void)snprintf(response, sizeof(response),
                   "{\"visitor\":%s,\"visitor_id\":%lu,\"sequence\":%lu}",
                   visitor_id != 0U ? "true" : "false",
                   (unsigned long)visitor_id, (unsigned long)sequence);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    return httpd_resp_sendstr(request, response);
}

static esp_err_t clients_nudge_post_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;
    if (!web_auth_origin_is_same_site(request)) {
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN,
                                   "Same-origin HTTP request required.");
    }

    uint32_t visitor_id = 0U;
    if (!client_action_read_id(request, &visitor_id)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "A valid visitor ID is required.");
    }

    const esp_err_t result = web_server_nudge_visitor(visitor_id);
    if (result == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                   "The visitor is no longer active.");
    }
    if (result != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "The visitor could not be notified.");
    }

    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, "{\"ok\":true}");
}

static esp_err_t clients_revoke_post_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;
    if (!web_auth_origin_is_same_site(request)) {
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN,
                                   "Same-origin HTTP request required.");
    }

    uint32_t session_id = 0U;
    if (!client_action_read_id(request, &session_id)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "A valid session ID is required.");
    }

    const uint32_t current_session_id = web_auth_peek_session_id(request);
    if (session_id == current_session_id &&
        !web_auth_peek_is_owner(request)) {
        httpd_resp_set_status(request, "409 Conflict");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(
            request,
            "{\"ok\":false,\"error\":\"current_session_protected\"}");
    }

    const esp_err_t permission =
        web_auth_can_revoke_session(request, session_id);
    if (permission == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                   "The selected session is no longer active.");
    }
    if (permission != ESP_OK) {
        httpd_resp_set_status(request, "403 Forbidden");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(
            request,
            "{\"ok\":false,\"error\":\"session_revoke_forbidden\"}");
    }

    const esp_err_t result = web_server_revoke_client_session_in_httpd(session_id);
    if (result == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                   "The selected session is no longer active.");
    }
    if (result != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "The selected session could not be revoked.");
    }

    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, "{\"ok\":true}");
}


static esp_err_t clients_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;

    typedef struct {
        web_server_client_t clients[WEB_SERVER_CLIENT_LIMIT];
        char response[3200];
    } web_server_clients_workspace_t;

    web_server_clients_workspace_t *workspace =
        web_server_alloc_buffer(sizeof(*workspace));
    if (workspace == NULL) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Not enough memory for the client list.");
    }

    size_t count = 0U;
    if (web_server_get_clients(workspace->clients, WEB_SERVER_CLIENT_LIMIT,
                               &count) != ESP_OK) {
        heap_caps_free(workspace);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not read client list.");
    }

    char *response = workspace->response;
    const size_t response_size = sizeof(workspace->response);
    const char quote = '"';
    size_t used = (size_t)snprintf(response, response_size,
        "{%ccount%c:%u,%cclients%c:[", quote, quote, (unsigned)count,
        quote, quote);
    for (size_t i = 0; i < count && used < response_size; ++i) {
        const web_server_client_t *client = &workspace->clients[i];
        const int written = snprintf(
            response + used, response_size - used,
            "%s{%cip%c:%c%s%c,%cbrowser%c:%c%s%c,%cusername%c:%c%s%c,"
            "%crole%c:%c%s%c,%cauthenticated%c:%s,%cadministrator%c:%s,"
            "%cactive%c:%s,%crequests%c:%lu,%clast_seen_seconds%c:%lu,"
            "%csession_id%c:%lu,%cvisitor_id%c:%lu,%ccurrent_session%c:%s}",
            i == 0U ? "" : ",",
            quote, quote, quote, client->ip_address, quote,
            quote, quote, quote, client->browser, quote,
            quote, quote, quote, client->username, quote,
            quote, quote, quote, client->role, quote,
            quote, quote, client->authenticated ? "true" : "false",
            quote, quote, client->administrator ? "true" : "false",
            quote, quote, client->active ? "true" : "false",
            quote, quote, (unsigned long)client->request_count,
            quote, quote, (unsigned long)client->last_seen_seconds,
            quote, quote, (unsigned long)client->session_id,
            quote, quote, (unsigned long)client->visitor_id,
            quote, quote,
                (client->session_id != 0U &&
                 client->session_id == web_auth_peek_session_id(request))
                    ? "true" : "false");
        if (written < 0 || (size_t)written >= response_size - used) break;
        used += (size_t)written;
    }
    if (used + 3U >= response_size) {
        heap_caps_free(workspace);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Client list response exceeded its buffer.");
    }
    memcpy(response + used, "]}", 3U);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    const esp_err_t send_error = httpd_resp_sendstr(request, response);
    heap_caps_free(workspace);
    return send_error;
}


esp_err_t web_clients_register(httpd_handle_t server)
{
    static const httpd_uri_t clients_uri = {
        .uri = "/api/clients",
        .method = HTTP_GET,
        .handler = clients_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t visitor_nudge_status_uri = {
        .uri = "/api/visitor/nudge-status",
        .method = HTTP_GET,
        .handler = visitor_nudge_status_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t clients_nudge_uri = {
        .uri = "/api/clients/nudge",
        .method = HTTP_POST,
        .handler = clients_nudge_post_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t clients_revoke_uri = {
        .uri = "/api/clients/revoke",
        .method = HTTP_POST,
        .handler = clients_revoke_post_handler,
        .user_ctx = NULL,
    };

    esp_err_t error = httpd_register_uri_handler(server, &clients_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &visitor_nudge_status_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &clients_nudge_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &clients_revoke_uri);
    return error;
}
