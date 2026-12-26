#include "web_server.h"
#include "web_auth.h"
#include "web_ota.h"
#include "web_flash_files.h"
#include "web_server_internal.h"
#if defined(CONFIG_OPEN_METEO_WEATHER_ENABLE) && CONFIG_OPEN_METEO_WEATHER_ENABLE
#include "web_weather.h"
#endif

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "project_config.h"
#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "sd_card.h"
#endif

#include "board_config.h"
#include "battery_profiles.h"
#include "control_manager.h"
#include "device_data.h"
#include "telemetry_history.h"
#include "storage_manager.h"
#include "wifi_manager.h"
#include "console/terminal_command.h"
#include "console/terminal_log.h"

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "sys_mon.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"


#define WEB_SERVER_TASK_STACK_SIZE 4096
#define WEB_SERVER_TASK_PRIORITY   4
#define WEB_SERVER_RESTART_DELAY_MS 3000U

static const char *TAG = "web_server";

static httpd_handle_t s_http_server;
static TaskHandle_t s_service_task;
static esp_event_handler_instance_t s_wifi_event_instance;
static esp_event_handler_instance_t s_ip_event_instance;
static bool s_initialized;
static bool s_requested = true;
static bool s_device_restart_requested;

static portMUX_TYPE s_status_lock = portMUX_INITIALIZER_UNLOCKED;
static web_server_status_t s_status = {
    .state = WEB_SERVER_STATE_WAITING_FOR_WIFI,
    .port = SIBOS_CFG_WEB_SERVER_PORT,
    .gpio_num = BOARD_OPTO_AND_LED,
    .output_source = "boot",
};

/* Bounded, RAM-only client observations. Visitor rows age out sooner than
 * authenticated rows once the login page stops its visible-tab heartbeat. */
#define WEB_CLIENT_AUTH_RETENTION_SECONDS    600U
#define WEB_CLIENT_VISITOR_RETENTION_SECONDS 180U
#define WEB_CLIENT_ACTIVE_SECONDS             60U
#define WEB_VISITOR_NUDGE_POLL_MIN_INTERVAL_MS 3000U
static web_server_client_t s_clients[WEB_SERVER_CLIENT_LIMIT];
static uint32_t s_next_visitor_id = 1U;
static portMUX_TYPE s_clients_lock = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE s_admin_action_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_admin_action_pending;
static bool s_admin_action_result_ready;
static web_server_admin_action_result_t s_admin_action_result;

/*
 * Large, short-lived HTTP formatting buffers belong in PSRAM. Keep a safe
 * internal-RAM fallback for builds without usable external RAM or when it is
 * exhausted. The HTTPD task stack itself remains in internal SRAM.
 */
void *web_server_alloc_buffer(size_t size)
{
    if (size == 0U) {
        return NULL;
    }

    void *buffer = heap_caps_calloc(1U, size,
                                   MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buffer == NULL) {
        buffer = heap_caps_calloc(1U, size,
                                  MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    return buffer;
}

static const char *client_browser_name(const char *agent)
{
    if (strstr(agent, "Edg/") != NULL) return "Edge";
    if (strstr(agent, "Firefox/") != NULL) return "Firefox";
    if (strstr(agent, "Chrome/") != NULL) return "Chrome";
    if (strstr(agent, "Safari/") != NULL) return "Safari";
    if (strstr(agent, "curl/") != NULL) return "curl";
    if (strstr(agent, "Mozilla/") != NULL) return "Browser";
    return "Unknown";
}

/* Authenticated observations are keyed by the actual server-side session,
 * not only by IP/browser/account. Visitors retain the monitor's existing
 * IP/browser grouping and receive a temporary row ID for notification. */
static bool client_identity_matches(const web_server_client_t *entry,
                                    const char *ip,
                                    const char *browser,
                                    bool authenticated,
                                    uint32_t session_id)
{
    if (entry->authenticated != authenticated) return false;
    if (authenticated) {
        return session_id != 0U && entry->session_id == session_id;
    }
    return strcmp(entry->ip_address, ip) == 0 &&
           strcmp(entry->browser, browser) == 0;
}

/* Called with s_clients_lock held. Zero is reserved for authenticated or
 * unavailable identities; avoid reusing an ID that is still present. */
static uint32_t allocate_visitor_id_locked(void)
{
    for (size_t attempt = 0U; attempt <= WEB_SERVER_CLIENT_LIMIT; ++attempt) {
        uint32_t candidate = s_next_visitor_id++;
        if (candidate == 0U) candidate = s_next_visitor_id++;
        bool in_use = false;
        for (size_t index = 0U; index < WEB_SERVER_CLIENT_LIMIT; ++index) {
            if (s_clients[index].visitor_id == candidate) {
                in_use = true;
                break;
            }
        }
        if (!in_use) return candidate;
    }
    return 0U;
}

uint32_t web_server_track_http_client_ex(httpd_req_t *request,
                                     bool visitor_nudge_poll,
                                     bool *poll_rate_limited)
{
    if (poll_rate_limited != NULL) *poll_rate_limited = false;
    if (request == NULL) return 0U;

    const int socket_fd = httpd_req_to_sockfd(request);
    if (socket_fd < 0) {
        ESP_LOGW(TAG, "Client monitor could not obtain the HTTP socket");
        return 0U;
    }

    struct sockaddr_storage peer = {0};
    socklen_t peer_length = sizeof(peer);
    if (getpeername(socket_fd, (struct sockaddr *)&peer, &peer_length) != 0) {
        ESP_LOGW(TAG, "Client monitor getpeername(fd=%d) failed, errno=%d",
                 socket_fd, errno);
        return 0U;
    }

    char ip[WEB_SERVER_CLIENT_IP_LEN] = {0};
    const void *address = NULL;
    int address_family = peer.ss_family;
    if (peer.ss_family == AF_INET) {
        const struct sockaddr_in *peer4 = (const struct sockaddr_in *)&peer;
        address = &peer4->sin_addr;
#if LWIP_IPV6
    } else if (peer.ss_family == AF_INET6) {
        const struct sockaddr_in6 *peer6 = (const struct sockaddr_in6 *)&peer;
        if (IN6_IS_ADDR_V4MAPPED(&peer6->sin6_addr)) {
            /* Keep IPv4-mapped dual-stack peers readable as ordinary IPv4. */
            address_family = AF_INET;
            address = &peer6->sin6_addr.s6_addr[12];
        } else {
            address = &peer6->sin6_addr;
        }
#endif
    } else {
        ESP_LOGW(TAG, "Client monitor received unsupported address family %d",
                 (int)peer.ss_family);
        return 0U;
    }

    if (inet_ntop(address_family, address, ip, sizeof(ip)) == NULL || ip[0] == '\0') {
        ESP_LOGW(TAG, "Client monitor could not format the peer IP address (family=%d)",
                 address_family);
        return 0U;
    }

    char agent[192] = {0};
    (void)httpd_req_get_hdr_value_str(request, "User-Agent", agent, sizeof(agent));
    char username[WEB_SERVER_CLIENT_USERNAME_LEN] = {0};
    const char *session_username = web_auth_peek_username(request);
    const bool authenticated = session_username != NULL && session_username[0] != '\0';
    const char *browser = client_browser_name(agent);
    /* Do not create a phantom "Unknown" visitor from a request with no
     * recognizable User-Agent. Authenticated sessions can still be matched
     * by their real session ID without overwriting a known browser label. */
    if (!authenticated && strcmp(browser, "Unknown") == 0) return 0U;
    const bool administrator = authenticated && web_auth_peek_is_admin(request);
    const char *account_role = authenticated
        ? web_auth_peek_role_name(request) : "visitor";
    const uint32_t session_id = authenticated
        ? web_auth_peek_session_id(request) : 0U;
    if (authenticated) {
        (void)strlcpy(username, session_username, sizeof(username));
    }
    const int64_t now_us = esp_timer_get_time();
    const uint32_t now = (uint32_t)(now_us / 1000000LL);
    const uint32_t now_ms = (uint32_t)(now_us / 1000LL);

    bool new_client = false;
    uint32_t visitor_id = 0U;
    portENTER_CRITICAL(&s_clients_lock);
    web_server_client_t *slot = NULL;
    for (size_t i = 0; i < WEB_SERVER_CLIENT_LIMIT; ++i) {
        web_server_client_t *entry = &s_clients[i];
        if (entry->ip_address[0] == '\0') {
            continue;
        }

        const uint32_t age = now - entry->last_seen_seconds;
        const uint32_t retention = entry->authenticated
            ? WEB_CLIENT_AUTH_RETENTION_SECONDS
            : WEB_CLIENT_VISITOR_RETENTION_SECONDS;
        if (age > retention) {
            memset(entry, 0, sizeof(*entry));
            continue;
        }

        /* A successful login turns this IP/browser guest observation into an
         * authenticated session. Remove the grouped visitor row so it does not
         * linger beside the newly authenticated identity. */
        if (authenticated && !entry->authenticated &&
            strcmp(entry->ip_address, ip) == 0 &&
            strcmp(entry->browser, browser) == 0) {
            memset(entry, 0, sizeof(*entry));
            continue;
        }

        if (client_identity_matches(entry, ip, browser, authenticated,
                                    session_id)) {
            if (visitor_nudge_poll && !authenticated) {
                if (entry->nudge_poll_ms != 0U &&
                    (uint32_t)(now_ms - entry->nudge_poll_ms) <
                        WEB_VISITOR_NUDGE_POLL_MIN_INTERVAL_MS) {
                    visitor_id = entry->visitor_id;
                    if (poll_rate_limited != NULL) {
                        *poll_rate_limited = true;
                    }
                    /* A throttled heartbeat must not keep an idle visitor row
                     * alive or inflate its request count. */
                    portEXIT_CRITICAL(&s_clients_lock);
                    return visitor_id;
                }
                entry->nudge_poll_ms = now_ms;
            }
            /* Keep scanning so any stale guest row later in the table is
             * removed as well. Authenticated session IDs are unique. */
            slot = entry;
            continue;
        }

    }

    /* Keep authenticated observations and visitor observations in separate
     * fixed pools. Visitors can never consume an authenticated monitor slot,
     * and a burst of authenticated traffic cannot displace visitor rows. */
    if (slot == NULL) {
        const size_t pool_start = authenticated
            ? 0U : WEB_SERVER_AUTH_CLIENT_LIMIT;
        const size_t pool_end = authenticated
            ? WEB_SERVER_AUTH_CLIENT_LIMIT : WEB_SERVER_CLIENT_LIMIT;
        web_server_client_t *oldest_visitor = NULL;
        uint32_t oldest_visitor_age = 0U;
        for (size_t index = pool_start; index < pool_end; ++index) {
            web_server_client_t *candidate = &s_clients[index];
            if (candidate->ip_address[0] == '\0') {
                slot = candidate;
                break;
            }
            if (!authenticated) {
                const uint32_t age = now - candidate->last_seen_seconds;
                if (oldest_visitor == NULL || age > oldest_visitor_age) {
                    oldest_visitor = candidate;
                    oldest_visitor_age = age;
                }
            }
        }
        /* Visitor overflow replaces only the least-recently-seen visitor.
         * Authenticated observations are never evicted by visitor traffic. */
        if (slot == NULL && !authenticated) {
            slot = oldest_visitor;
        }
    }

    if (slot != NULL) {
        const bool same_client = client_identity_matches(
            slot, ip, browser, authenticated, session_id);
        if (!same_client) {
            memset(slot, 0, sizeof(*slot));
            new_client = true;
        }
        (void)strlcpy(slot->ip_address, ip, sizeof(slot->ip_address));
        if (strcmp(browser, "Unknown") != 0 || !same_client) {
            (void)strlcpy(slot->browser, browser, sizeof(slot->browser));
        }
        (void)strlcpy(slot->role, account_role, sizeof(slot->role));
        if (authenticated) {
            (void)strlcpy(slot->username, username, sizeof(slot->username));
            slot->authenticated = true;
            slot->administrator = administrator;
            slot->session_id = session_id;
            slot->visitor_id = 0U;
            slot->nudge_sequence = 0U;
        } else {
            slot->username[0] = '\0';
            slot->authenticated = false;
            slot->administrator = false;
            slot->session_id = 0U;
            if (!same_client || slot->visitor_id == 0U) {
                slot->visitor_id = allocate_visitor_id_locked();
                slot->nudge_sequence = 0U;
            }
            visitor_id = slot->visitor_id;
            if (visitor_nudge_poll) {
                slot->nudge_poll_ms = now_ms;
            }
        }
        if (slot->request_count < UINT32_MAX) slot->request_count++;
        slot->last_seen_seconds = now;
        slot->active = true;
    }
    portEXIT_CRITICAL(&s_clients_lock);

    if (new_client) {
        ESP_LOGI(TAG, "Client monitor observed %s (%s), account=%s",
                 ip, browser, authenticated ? username : "visitor");
    }
    return visitor_id;
}

uint32_t web_server_track_http_client(httpd_req_t *request)
{
    sys_mon_sample_current_task_stack(SYS_MON_TASK_HTTPD,
                                     SIBOS_CFG_WEB_SERVER_HTTPD_STACK_SIZE);
    return web_server_track_http_client_ex(request, false, NULL);
}

esp_err_t web_server_get_clients(web_server_client_t *clients, size_t capacity,
                                 size_t *count)
{
    if (count == NULL || (capacity > 0U && clients == NULL))
        return ESP_ERR_INVALID_ARG;

    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000000LL);
    size_t copied = 0U;
    portENTER_CRITICAL(&s_clients_lock);
    for (size_t i = 0; i < WEB_SERVER_CLIENT_LIMIT; ++i) {
        web_server_client_t *entry = &s_clients[i];
        if (entry->ip_address[0] == '\0') continue;
        const uint32_t age = now - entry->last_seen_seconds;
        const uint32_t retention = entry->authenticated
            ? WEB_CLIENT_AUTH_RETENTION_SECONDS
            : WEB_CLIENT_VISITOR_RETENTION_SECONDS;
        if (age > retention) {
            memset(entry, 0, sizeof(*entry));
            continue;
        }
        if (copied < capacity) {
            clients[copied] = *entry;
            clients[copied].last_seen_seconds = age;
            clients[copied].active = age <= WEB_CLIENT_ACTIVE_SECONDS;
            copied++;
        }
    }
    portEXIT_CRITICAL(&s_clients_lock);
    *count = copied;
    return ESP_OK;
}

uint32_t web_server_get_visitor_nudge_sequence(uint32_t visitor_id)
{
    if (visitor_id == 0U) return 0U;
    uint32_t sequence = 0U;
    portENTER_CRITICAL(&s_clients_lock);
    for (size_t index = 0U; index < WEB_SERVER_CLIENT_LIMIT; ++index) {
        const web_server_client_t *client = &s_clients[index];
        if (client->visitor_id == visitor_id && !client->authenticated) {
            sequence = client->nudge_sequence;
            break;
        }
    }
    portEXIT_CRITICAL(&s_clients_lock);
    return sequence;
}

esp_err_t web_server_nudge_visitor(uint32_t visitor_id)
{
    if (visitor_id == 0U) return ESP_ERR_INVALID_ARG;
    if (s_http_server == NULL) return ESP_ERR_INVALID_STATE;

    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000000LL);
    esp_err_t result = ESP_ERR_NOT_FOUND;
    portENTER_CRITICAL(&s_clients_lock);
    for (size_t index = 0U; index < WEB_SERVER_CLIENT_LIMIT; ++index) {
        web_server_client_t *client = &s_clients[index];
        if (client->visitor_id != visitor_id || client->authenticated) continue;
        if ((now - client->last_seen_seconds) > WEB_CLIENT_ACTIVE_SECONDS) {
            result = ESP_ERR_NOT_FOUND;
            break;
        }
        client->nudge_sequence++;
        if (client->nudge_sequence == 0U) client->nudge_sequence = 1U;
        result = ESP_OK;
        break;
    }
    portEXIT_CRITICAL(&s_clients_lock);
    return result;
}

esp_err_t web_server_revoke_client_session_in_httpd(uint32_t session_id)
{
    const esp_err_t result = web_auth_revoke_session(session_id);
    if (result != ESP_OK) return result;

    portENTER_CRITICAL(&s_clients_lock);
    for (size_t index = 0U; index < WEB_SERVER_CLIENT_LIMIT; ++index) {
        if (s_clients[index].session_id == session_id) {
            memset(&s_clients[index], 0, sizeof(s_clients[index]));
        }
    }
    portEXIT_CRITICAL(&s_clients_lock);
    return ESP_OK;
}

static void prune_revoked_client_sessions(void)
{
    uint32_t session_ids[WEB_SERVER_CLIENT_LIMIT] = {0};
    bool session_active[WEB_SERVER_CLIENT_LIMIT] = {false};

    portENTER_CRITICAL(&s_clients_lock);
    for (size_t index = 0U; index < WEB_SERVER_CLIENT_LIMIT; ++index) {
        if (s_clients[index].authenticated) {
            session_ids[index] = s_clients[index].session_id;
        }
    }
    portEXIT_CRITICAL(&s_clients_lock);

    for (size_t index = 0U; index < WEB_SERVER_CLIENT_LIMIT; ++index) {
        if (session_ids[index] != 0U) {
            session_active[index] = web_auth_session_is_active(session_ids[index]);
        }
    }

    portENTER_CRITICAL(&s_clients_lock);
    for (size_t index = 0U; index < WEB_SERVER_CLIENT_LIMIT; ++index) {
        web_server_client_t *client = &s_clients[index];
        if (!client->authenticated) continue;
        bool still_active = false;
        for (size_t candidate = 0U; candidate < WEB_SERVER_CLIENT_LIMIT; ++candidate) {
            if (session_ids[candidate] != 0U &&
                session_ids[candidate] == client->session_id &&
                session_active[candidate]) {
                still_active = true;
                break;
            }
        }
        if (!still_active) memset(client, 0, sizeof(*client));
    }
    portEXIT_CRITICAL(&s_clients_lock);
}

static void web_server_admin_action_work(void *argument)
{
    web_server_admin_action_request_t *request =
        (web_server_admin_action_request_t *)argument;
    if (request == NULL) return;

    esp_err_t result = ESP_ERR_INVALID_ARG;
    if (request->type == WEB_SERVER_ADMIN_ACTION_REVOKE_SESSION) {
        result = web_server_revoke_client_session_in_httpd(request->session_id);
    } else if (request->type == WEB_SERVER_ADMIN_ACTION_DELETE_USER) {
        result = web_auth_delete_user(request->username);
    }

    if (result == ESP_OK) {
        portENTER_CRITICAL(&s_clients_lock);
        for (size_t index = 0U; index < WEB_SERVER_CLIENT_LIMIT; ++index) {
            web_server_client_t *client = &s_clients[index];
            if (request->type == WEB_SERVER_ADMIN_ACTION_DELETE_USER &&
                       client->authenticated && !client->administrator &&
                       strcmp(client->username, request->username) == 0) {
                memset(client, 0, sizeof(*client));
            }
        }
        portEXIT_CRITICAL(&s_clients_lock);
    }

    portENTER_CRITICAL(&s_admin_action_lock);
    s_admin_action_result.request_id = request->request_id;
    s_admin_action_result.result = result;
    s_admin_action_result_ready = true;
    s_admin_action_pending = false;
    portEXIT_CRITICAL(&s_admin_action_lock);

    memset(request, 0, sizeof(*request));
    heap_caps_free(request);
}

esp_err_t web_server_queue_admin_action(
    const web_server_admin_action_request_t *request)
{
    if (request == NULL || request->request_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if ((request->type == WEB_SERVER_ADMIN_ACTION_REVOKE_SESSION &&
         request->session_id == 0U) ||
        (request->type == WEB_SERVER_ADMIN_ACTION_DELETE_USER &&
         (request->username[0] == '\0' ||
          memchr(request->username, '\0', sizeof(request->username)) == NULL)) ||
        (request->type != WEB_SERVER_ADMIN_ACTION_REVOKE_SESSION &&
         request->type != WEB_SERVER_ADMIN_ACTION_DELETE_USER)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_http_server == NULL) return ESP_ERR_INVALID_STATE;

    web_server_admin_action_request_t *work =
        web_server_alloc_buffer(sizeof(*work));
    if (work == NULL) return ESP_ERR_NO_MEM;
    *work = *request;

    portENTER_CRITICAL(&s_admin_action_lock);
    const bool busy = s_admin_action_pending || s_admin_action_result_ready;
    if (!busy) s_admin_action_pending = true;
    portEXIT_CRITICAL(&s_admin_action_lock);
    if (busy) {
        heap_caps_free(work);
        return ESP_ERR_INVALID_STATE;
    }

    const esp_err_t queue_error =
        httpd_queue_work(s_http_server, web_server_admin_action_work, work);
    if (queue_error != ESP_OK) {
        portENTER_CRITICAL(&s_admin_action_lock);
        s_admin_action_pending = false;
        portEXIT_CRITICAL(&s_admin_action_lock);
        memset(work, 0, sizeof(*work));
        heap_caps_free(work);
        return queue_error;
    }
    return ESP_OK;
}

bool web_server_take_admin_action_result(
    web_server_admin_action_result_t *result)
{
    if (result == NULL) return false;

    bool available = false;
    portENTER_CRITICAL(&s_admin_action_lock);
    if (s_admin_action_result_ready) {
        *result = s_admin_action_result;
        memset(&s_admin_action_result, 0, sizeof(s_admin_action_result));
        s_admin_action_result_ready = false;
        available = true;
    }
    portEXIT_CRITICAL(&s_admin_action_lock);
    return available;
}


static void status_set(web_server_state_t state,
                       esp_err_t error,
                       const char *ip_address)
{
    portENTER_CRITICAL(&s_status_lock);
    s_status.state = state;
    s_status.last_error = error;
    if (ip_address != NULL) {
        (void)strlcpy(s_status.ip_address, ip_address,
                      sizeof(s_status.ip_address));
    } else {
        s_status.ip_address[0] = '\0';
    }
    portEXIT_CRITICAL(&s_status_lock);
}

static const char *server_state_name(web_server_state_t state)
{
    switch (state) {
    case WEB_SERVER_STATE_STOPPED:
        return "stopped";
    case WEB_SERVER_STATE_WAITING_FOR_WIFI:
        return "waiting";
    case WEB_SERVER_STATE_RUNNING:
        return "running";
    case WEB_SERVER_STATE_ERROR:
        return "error";
    case WEB_SERVER_STATE_DISABLED:
    default:
        return "disabled";
    }
}

esp_err_t web_server_get_status(web_server_status_t *status)
{
    if (status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&s_status_lock);
    *status = s_status;
    portEXIT_CRITICAL(&s_status_lock);

    control_manager_status_t control_status = {0};
    if (control_manager_get_status(&control_status) == ESP_OK) {
        status->output_on = control_status.output_on;
        status->switch_on = control_status.switch_on;
        status->switch_valid = control_status.switch_valid;
        status->switch_boot_lockout = control_status.switch_boot_lockout;
        (void)strlcpy(status->output_source,
                      control_manager_source_name(control_status.output_source),
                      sizeof(status->output_source));
    }
    return ESP_OK;
}

esp_err_t web_server_get_auth_status(bool *configured)
{
    if (configured == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    *configured = web_auth_is_configured();
    return ESP_OK;
}

esp_err_t web_server_set_output(bool enabled)
{
    return web_server_set_output_with_result(enabled, NULL);
}

esp_err_t web_server_set_output_with_result(bool enabled, bool *state_changed)
{
    if (state_changed != NULL) {
        *state_changed = false;
    }
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    return control_manager_set_output_with_result(
        enabled, CONTROL_OUTPUT_SOURCE_WEB, state_changed);
}


static const char *wifi_state_name(wifi_manager_state_t state)
{
    switch (state) {
    case WIFI_MANAGER_STATE_DISABLED: return "disabled";
    case WIFI_MANAGER_STATE_UNINITIALIZED: return "uninitialized";
    case WIFI_MANAGER_STATE_DISCONNECTED: return "disconnected";
    case WIFI_MANAGER_STATE_CONNECTING: return "connecting";
    case WIFI_MANAGER_STATE_OBTAINING_IP: return "obtaining_ip";
    case WIFI_MANAGER_STATE_CONNECTED: return "connected";
    case WIFI_MANAGER_STATE_FAILED: return "failed";
    default: return "unknown";
    }
}

void web_server_json_escape_string(const char *input, char *output, size_t output_size)
{
    size_t written = 0;
    if (output == NULL || output_size == 0) {
        return;
    }

    output[0] = '\0';
    if (input == NULL) {
        return;
    }

    for (const unsigned char *cursor = (const unsigned char *)input;
         *cursor != '\0'; ++cursor) {
        const unsigned char value = *cursor;

        if (value == '"' || value == '\\') {
            if (written + 2 >= output_size) break;
            output[written++] = '\\';
            output[written++] = (char)value;
        } else if (value < 0x20) {
            if (written + 6 >= output_size) break;
            (void)snprintf(output + written, output_size - written,
                           "\\u%04x", (unsigned)value);
            written += 6;
        } else {
            if (written + 1 >= output_size) break;
            output[written++] = (char)value;
        }
    }

    output[written] = '\0';
}

static esp_err_t status_send_response(httpd_req_t *request,
                                      bool output_changed)
{
    if (web_auth_require_session(request) != ESP_OK) {
        return ESP_OK;
    }

    web_server_status_t server_status = {0};
    wifi_manager_status_t wifi_status = {0};
    (void)web_server_get_status(&server_status);
    (void)wifi_manager_get_status(&wifi_status);

    char escaped_ssid[(WIFI_MANAGER_SSID_MAX_LEN * 6U) + 1U] = {0};
    char response[512] = {0};
    web_server_json_escape_string(wifi_status.ssid, escaped_ssid, sizeof(escaped_ssid));

    (void)snprintf(response, sizeof(response),
                   "{\"output\":%s,\"output_changed\":%s,\"gpio\":%d,\"server\":\"%s\","
                   "\"port\":%u,\"output_source\":\"%s\","
                   "\"switch\":{\"valid\":%s,\"on\":%s,\"boot_lockout\":%s},"
                   "\"wifi\":{\"state\":\"%s\","
                   "\"ssid\":\"%s\",\"ip\":\"%s\"}}",
                   server_status.output_on ? "true" : "false",
                   output_changed ? "true" : "false",
                   server_status.gpio_num,
                   server_state_name(server_status.state),
                   (unsigned)server_status.port,
                   server_status.output_source,
                   server_status.switch_valid ? "true" : "false",
                   server_status.switch_on ? "true" : "false",
                   server_status.switch_boot_lockout ? "true" : "false",
                   wifi_state_name(wifi_status.state),
                   escaped_ssid,
                   wifi_status.ip_address);

    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    return httpd_resp_sendstr(request, response);
}

static esp_err_t status_get_handler(httpd_req_t *request)
{
    return status_send_response(request, false);
}

static esp_err_t output_post_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_session(request) != ESP_OK) {
        return ESP_OK;
    }
    if (!web_auth_origin_is_same_site(request)) {
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN,
                                   "Same-origin HTTP request required.");
    }
    if (request->content_len != 1) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Send one ASCII character: 1 or 0.");
    }

    char value = '\0';
    const int received = httpd_req_recv(request, &value, 1);
    if (received != 1 || (value != '1' && value != '0')) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Invalid output value.");
    }

    bool output_changed = false;
    const esp_err_t error = web_server_set_output_with_result(
        value == '1', &output_changed);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Could not change board output: %s",
                 esp_err_to_name(error));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "GPIO update failed.");
    }

    return status_send_response(request, output_changed);
}

static esp_err_t status_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return status_get_handler(request);
}

static esp_err_t auth_status_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return web_auth_status_handler(request);
}

static esp_err_t auth_setup_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return web_auth_setup_handler(request);
}

static esp_err_t auth_login_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return web_auth_login_handler(request);
}

static void remove_tracked_client_session(uint32_t session_id)
{
    if (session_id == 0U) return;
    portENTER_CRITICAL(&s_clients_lock);
    for (size_t index = 0U; index < WEB_SERVER_CLIENT_LIMIT; ++index) {
        if (s_clients[index].authenticated &&
            s_clients[index].session_id == session_id) {
            memset(&s_clients[index], 0, sizeof(s_clients[index]));
        }
    }
    portEXIT_CRITICAL(&s_clients_lock);
}

static esp_err_t auth_logout_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    const uint32_t session_id = web_auth_peek_session_id(request);
    const esp_err_t result = web_auth_logout_handler(request);
    if (result == ESP_OK) {
        /* Logout has invalidated the cookie's session. Remove the authenticated
         * monitor row before recording this same browser as a guest again. */
        remove_tracked_client_session(session_id);
        web_server_track_http_client(request);
    }
    return result;
}

static esp_err_t auth_users_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return web_auth_users_handler(request);
}

static esp_err_t auth_user_create_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return web_auth_user_create_handler(request);
}

static esp_err_t auth_user_delete_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    const esp_err_t result = web_auth_user_delete_handler(request);
    prune_revoked_client_sessions();
    return result;
}

static esp_err_t auth_user_password_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    const esp_err_t result = web_auth_user_password_handler(request);
    prune_revoked_client_sessions();
    return result;
}

static esp_err_t auth_user_role_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    const esp_err_t result = web_auth_user_role_handler(request);
    prune_revoked_client_sessions();
    return result;
}

static esp_err_t auth_admin_credentials_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    const esp_err_t result = web_auth_admin_credentials_handler(request);
    prune_revoked_client_sessions();
    web_server_track_http_client(request);
    return result;
}

static esp_err_t auth_nvs_pin_tracked_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return web_auth_nvs_pin_handler(request);
}

static esp_err_t device_restart_post_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (request->content_len != 0U) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Unexpected request body.");
    }
    if (!web_auth_origin_is_same_site(request)) {
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN,
                                   "A same-origin request is required.");
    }
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;

    web_ota_progress_t ota_progress = {0};
    if (web_ota_get_progress(&ota_progress) == ESP_OK &&
        (ota_progress.state == WEB_OTA_PROGRESS_WRITING ||
         ota_progress.state == WEB_OTA_PROGRESS_VALIDATING ||
         ota_progress.state == WEB_OTA_PROGRESS_RESTARTING)) {
        httpd_resp_set_status(request, "409 Conflict");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(request,
            "{\"ok\":false,\"error\":\"ota_operation_active\"}");
    }

    if (s_device_restart_requested) {
        httpd_resp_set_status(request, "409 Conflict");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(request,
            "{\"ok\":false,\"error\":\"restart_already_requested\"}");
    }

    s_device_restart_requested = true;
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    const esp_err_t send_error = httpd_resp_sendstr(
        request, "{\"ok\":true,\"restarting\":true}");
    if (send_error != ESP_OK) {
        s_device_restart_requested = false;
        return send_error;
    }

    ESP_LOGW(TAG, "Authenticated web restart requested; rebooting shortly");
    /* Keep the board online long enough for the browser to display the
     * restart notice before the Wi-Fi and web services go offline. */
    vTaskDelay(pdMS_TO_TICKS(WEB_SERVER_RESTART_DELAY_MS));
    esp_restart();
    return ESP_OK;
}

static esp_err_t ui_icon_test_config_get_handler(httpd_req_t *request)
{
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
#if SIBOS_CFG_WEB_SERVER_ICON_GLYPH_TEST_MODE
    return httpd_resp_sendstr(request, "{\"icon_glyph_test\":true}");
#else
    return httpd_resp_sendstr(request, "{\"icon_glyph_test\":false}");
#endif
}

static esp_err_t http_server_start(void)
{
    if (s_http_server != NULL) {
        return ESP_OK;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = SIBOS_CFG_WEB_SERVER_PORT;
    config.stack_size = SIBOS_CFG_WEB_SERVER_HTTPD_STACK_SIZE;
    config.task_priority = 2U;
    /*
     * Keep headroom for the authenticated account, storage, terminal, weather,
     * and OTA routes, plus future API additions. Remembered Sessions and the
     * flash-file routes already expanded the server beyond its original count.
     */
    config.max_uri_handlers = 64U;
    config.lru_purge_enable = true;
    /* Keep HTTP request handling on Core 0 and below LVGL's swdraw priority. */
    config.core_id = 0;
    /*
     * HTTP handlers access NVS and other flash-backed services. Keep this
     * task's stack in internal SRAM so it remains accessible if flash cache
     * is temporarily disabled by an NVS/flash operation.
     */
    config.task_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG,
             "HTTP server task: core=%d priority=%u stack=%u bytes (internal SRAM)",
             (int)config.core_id, (unsigned)config.task_priority,
             (unsigned)config.stack_size);

    httpd_handle_t server = NULL;
    esp_err_t error = httpd_start(&server, &config);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "HTTP listener could not start: %s",
                 esp_err_to_name(error));
        return error;
    }

    static const httpd_uri_t auth_status_uri = {
        .uri = "/api/auth/status",
        .method = HTTP_GET,
        .handler = auth_status_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t auth_setup_uri = {
        .uri = "/api/auth/setup",
        .method = HTTP_POST,
        .handler = auth_setup_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t auth_login_uri = {
        .uri = "/api/auth/login",
        .method = HTTP_POST,
        .handler = auth_login_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t auth_logout_uri = {
        .uri = "/api/auth/logout",
        .method = HTTP_POST,
        .handler = auth_logout_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t auth_users_uri = {
        .uri = "/api/auth/users",
        .method = HTTP_GET,
        .handler = auth_users_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t auth_user_create_uri = {
        .uri = "/api/auth/users/create",
        .method = HTTP_POST,
        .handler = auth_user_create_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t auth_user_delete_uri = {
        .uri = "/api/auth/users/delete",
        .method = HTTP_POST,
        .handler = auth_user_delete_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t auth_user_password_uri = {
        .uri = "/api/auth/users/password",
        .method = HTTP_POST,
        .handler = auth_user_password_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t auth_user_role_uri = {
        .uri = "/api/auth/users/role",
        .method = HTTP_POST,
        .handler = auth_user_role_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t auth_admin_credentials_uri = {
        .uri = "/api/auth/admin/credentials",
        .method = HTTP_POST,
        .handler = auth_admin_credentials_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t auth_nvs_pin_uri = {
        .uri = "/api/auth/nvs-pin",
        .method = HTTP_POST,
        .handler = auth_nvs_pin_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t status_uri = {
        .uri = "/api/status",
        .method = HTTP_GET,
        .handler = status_tracked_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t ui_icon_test_config_uri = {
        .uri = "/api/ui/icon-test",
        .method = HTTP_GET,
        .handler = ui_icon_test_config_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t output_uri = {
        .uri = "/api/output",
        .method = HTTP_POST,
        .handler = output_post_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t device_restart_uri = {
        .uri = "/api/device/restart",
        .method = HTTP_POST,
        .handler = device_restart_post_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t remembered_sessions_uri = {
        .uri = "/api/auth/remembered",
        .method = HTTP_GET,
        .handler = web_auth_remembered_sessions_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t remembered_revoke_uri = {
        .uri = "/api/auth/remembered/revoke",
        .method = HTTP_POST,
        .handler = web_auth_remembered_revoke_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t remembered_revoke_account_uri = {
        .uri = "/api/auth/remembered/revoke-account",
        .method = HTTP_POST,
        .handler = web_auth_remembered_revoke_account_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t remembered_revoke_all_uri = {
        .uri = "/api/auth/remembered/revoke-all",
        .method = HTTP_POST,
        .handler = web_auth_remembered_revoke_all_handler,
        .user_ctx = NULL,
    };


    error = web_assets_register(server);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_status_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_setup_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_login_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_logout_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_users_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_user_create_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_user_delete_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_user_password_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_user_role_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_admin_credentials_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &auth_nvs_pin_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &remembered_sessions_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &remembered_revoke_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &remembered_revoke_account_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &remembered_revoke_all_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &status_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &ui_icon_test_config_uri);
    if (error == ESP_OK) error = web_telemetry_register(server);
#if defined(CONFIG_OPEN_METEO_WEATHER_ENABLE) && CONFIG_OPEN_METEO_WEATHER_ENABLE
    if (error == ESP_OK) error = web_weather_register(server);
#endif
    if (error == ESP_OK) error = web_storage_register(server);
    if (error == ESP_OK) error = web_flash_files_register(server);
    if (error == ESP_OK) error = web_nvs_register(server);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &output_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &device_restart_uri);
    if (error == ESP_OK) error = web_clients_register(server);
    if (error == ESP_OK) error = web_terminal_register(server);
    if (error == ESP_OK) error = web_ota_register_handlers(server);

    if (error != ESP_OK) {
        (void)httpd_stop(server);
        return error;
    }

    s_http_server = server;
    ESP_LOGI(TAG, "HTTP server listening on port %u",
             (unsigned)SIBOS_CFG_WEB_SERVER_PORT);
    return ESP_OK;
}

static esp_err_t http_server_stop(void)
{
    if (s_http_server == NULL) {
        return ESP_OK;
    }

    const esp_err_t error = httpd_stop(s_http_server);
    if (error == ESP_OK) {
        s_http_server = NULL;
        ESP_LOGI(TAG, "HTTP server stopped");
    }
    return error;
}

static bool server_requested(void)
{
    bool requested;
    portENTER_CRITICAL(&s_status_lock);
    requested = s_requested;
    portEXIT_CRITICAL(&s_status_lock);
    return requested;
}

static void web_server_service_task(void *arg)
{
    (void)arg;

    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        wifi_manager_status_t wifi_status = {0};
        wifi_manager_ap_info_t ap_info = {0};
        const esp_err_t wifi_error = wifi_manager_get_status(&wifi_status);
        const esp_err_t ap_error = wifi_manager_get_ap_info(&ap_info);
        const bool requested = server_requested();
        const bool sta_has_ip =
            wifi_error == ESP_OK &&
            wifi_status.state == WIFI_MANAGER_STATE_CONNECTED &&
            wifi_status.ip_address[0] != '\0';
        const bool recovery_ap_has_ip =
            ap_error == ESP_OK && ap_info.active &&
            ap_info.ip_address[0] != '\0';
        const bool listener_has_ip = sta_has_ip || recovery_ap_has_ip;
        const char *listener_ip = sta_has_ip
            ? wifi_status.ip_address
            : (recovery_ap_has_ip ? ap_info.ip_address : NULL);

        if (!requested) {
            const esp_err_t stop_error = http_server_stop();
            status_set(stop_error == ESP_OK ? WEB_SERVER_STATE_STOPPED
                                            : WEB_SERVER_STATE_ERROR,
                       stop_error, NULL);
            continue;
        }

        if (!listener_has_ip) {
            const esp_err_t stop_error = http_server_stop();
            const esp_err_t state_error =
                (stop_error != ESP_OK) ? stop_error : wifi_error;
            status_set(stop_error == ESP_OK ? WEB_SERVER_STATE_WAITING_FOR_WIFI
                                            : WEB_SERVER_STATE_ERROR,
                       state_error, NULL);
            continue;
        }

        const bool server_was_running = s_http_server != NULL;
        esp_err_t start_error = http_server_start();
        if (start_error == ESP_OK) {
            status_set(WEB_SERVER_STATE_RUNNING, ESP_OK, listener_ip);
            if (!server_was_running) {
                ESP_LOGI(TAG, "Open the device UI at http://%s:%u",
                         listener_ip, (unsigned)SIBOS_CFG_WEB_SERVER_PORT);
            }
        } else {
            ESP_LOGE(TAG, "Could not start HTTP server: %s",
                     esp_err_to_name(start_error));
            status_set(WEB_SERVER_STATE_ERROR, start_error, listener_ip);
        }
    }
}

static void wifi_event_notify_handler(void *arg,
                                      esp_event_base_t event_base,
                                      int32_t event_id,
                                      void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_id;
    (void)event_data;

    if (s_service_task != NULL) {
        xTaskNotifyGive(s_service_task);
    }
}

static esp_err_t web_server_prepare(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    esp_err_t error = web_auth_init();
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Authentication storage initialization failed: %s",
                 esp_err_to_name(error));
        status_set(WEB_SERVER_STATE_ERROR, error, NULL);
        return error;
    }

    ESP_LOGI(TAG, "Administrator account %s",
             web_auth_is_configured() ? "is configured" : "requires first-time setup");

    portENTER_CRITICAL(&s_status_lock);
    s_status.state = WEB_SERVER_STATE_WAITING_FOR_WIFI;
    s_status.last_error = ESP_OK;
    s_status.port = SIBOS_CFG_WEB_SERVER_PORT;
    s_status.gpio_num = BOARD_OPTO_AND_LED;
    s_status.ip_address[0] = '\0';
    s_requested = true;
    portEXIT_CRITICAL(&s_status_lock);

    return ESP_OK;
}

esp_err_t web_server_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    esp_err_t error = web_server_prepare();
    if (error != ESP_OK) {
        return error;
    }

    /* Keep the supervisor stack out of scarce internal RAM while HTTPD and
     * the Wi-Fi driver are active. Its TCB remains in internal RAM. */
    error = xTaskCreatePinnedToCoreWithCaps(
                web_server_service_task, "web_server",
                WEB_SERVER_TASK_STACK_SIZE, NULL,
                WEB_SERVER_TASK_PRIORITY, &s_service_task,
                tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS
                ? ESP_OK : ESP_ERR_NO_MEM;
    if (error != ESP_OK) {
        status_set(WEB_SERVER_STATE_ERROR, error, NULL);
        return error;
    }

    error = esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_notify_handler, NULL,
        &s_wifi_event_instance);
    if (error != ESP_OK) {
        vTaskDelete(s_service_task);
        s_service_task = NULL;
        status_set(WEB_SERVER_STATE_ERROR, error, NULL);
        return error;
    }

    error = esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_notify_handler, NULL,
        &s_ip_event_instance);
    if (error != ESP_OK) {
        (void)esp_event_handler_instance_unregister(
            WIFI_EVENT, ESP_EVENT_ANY_ID, s_wifi_event_instance);
        vTaskDelete(s_service_task);
        s_service_task = NULL;
        status_set(WEB_SERVER_STATE_ERROR, error, NULL);
        return error;
    }

    s_initialized = true;
    xTaskNotifyGive(s_service_task);
    ESP_LOGI(TAG, "Web server initialized; waiting for a STA or recovery-AP address");
    return ESP_OK;
}

esp_err_t web_server_start(void)
{
    if (!s_initialized || s_service_task == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    portENTER_CRITICAL(&s_status_lock);
    s_requested = true;
    portEXIT_CRITICAL(&s_status_lock);
    xTaskNotifyGive(s_service_task);
    return ESP_OK;
}

esp_err_t web_server_stop(void)
{
    if (!s_initialized || s_service_task == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    portENTER_CRITICAL(&s_status_lock);
    s_requested = false;
    portEXIT_CRITICAL(&s_status_lock);
    xTaskNotifyGive(s_service_task);
    return ESP_OK;
}
