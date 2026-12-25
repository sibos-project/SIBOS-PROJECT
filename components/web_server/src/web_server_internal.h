#ifndef WEB_SERVER_INTERNAL_H
#define WEB_SERVER_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_http_server.h"

/* Shared HTTP server utilities used only by route modules. */
void *web_server_alloc_buffer(size_t size);
uint32_t web_server_track_http_client(httpd_req_t *request);
uint32_t web_server_track_http_client_ex(httpd_req_t *request,
                                         bool visitor_nudge_poll,
                                         bool *rate_limited);
uint32_t web_server_get_visitor_nudge_sequence(uint32_t visitor_id);
esp_err_t web_server_revoke_client_session_in_httpd(uint32_t session_id);
void web_server_json_escape_string(const char *input, char *output,
                                   size_t output_size);

/* Register one route group on an already-started HTTP server. */
esp_err_t web_assets_register(httpd_handle_t server);
esp_err_t web_terminal_register(httpd_handle_t server);
esp_err_t web_telemetry_register(httpd_handle_t server);
esp_err_t web_nvs_register(httpd_handle_t server);
esp_err_t web_storage_register(httpd_handle_t server);
esp_err_t web_clients_register(httpd_handle_t server);

#endif /* WEB_SERVER_INTERNAL_H */
