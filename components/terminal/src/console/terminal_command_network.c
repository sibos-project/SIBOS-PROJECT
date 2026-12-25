#include "project_config.h"

#if SIBOS_CFG_TERMINAL_COMMAND_ENABLE

#include "terminal_command_internal.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "wifi_manager.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if defined(CONFIG_OPEN_METEO_WEATHER_ENABLE) && CONFIG_OPEN_METEO_WEATHER_ENABLE
#include "telemetry_weather.h"
#endif

static void print_wifi_status(void)
{
    wifi_manager_status_t status = {0};
    const esp_err_t error = wifi_manager_get_status(&status);
    if (error != ESP_OK) {
        terminal_console_printf("Wi-Fi status unavailable: %s\n", esp_err_to_name(error));
        return;
    }
    static const char *const names[] = {
        "DISABLED", "UNINITIALIZED", "DISCONNECTED", "CONNECTING",
        "OBTAINING_IP", "CONNECTED", "FAILED"
    };
    const unsigned index = (unsigned)status.state;
    terminal_console_printf("Wi-Fi STA: %s\n",
        index < sizeof(names) / sizeof(names[0]) ? names[index] : "UNKNOWN");
    terminal_console_printf("  SSID: %s | IP: %s | SoftAP: %s\n",
        status.ssid[0] ? status.ssid : "(none)",
        status.ip_address[0] ? status.ip_address : "(none)",
        status.ap_active ? "ACTIVE" : "INACTIVE");
    if (status.last_error != ESP_OK)
        terminal_console_printf("  Last error: %s\n", esp_err_to_name(status.last_error));
    if (status.disconnect_reason)
        terminal_console_printf("  Disconnect reason: %u\n", (unsigned)status.disconnect_reason);
}

#if defined(CONFIG_OPEN_METEO_WEATHER_ENABLE) && CONFIG_OPEN_METEO_WEATHER_ENABLE
static void print_weather_status(void)
{
    telemetry_weather_status_t s = {0};
    const esp_err_t err = telemetry_weather_get_status(&s);
    if (err != ESP_OK) {
        terminal_console_printf("Weather status unavailable: %s\n", esp_err_to_name(err));
        return;
    }
    const char *state = !s.started ? "NOT_STARTED" :
        !s.configured ? "NOT_CONFIGURED" :
        s.fetching ? "FETCHING" : s.refresh_queued ? "QUEUED" :
        s.available ? (s.last_error[0] ? "STALE" : "READY") :
        s.last_error[0] ? "ERROR" : "WAITING";
    terminal_console_printf("Weather: %s | available=%s fetching=%s queued=%s\n",
        state, s.available ? "yes" : "no", s.fetching ? "yes" : "no",
        s.refresh_queued ? "yes" : "no");
    if (s.configured)
        terminal_console_printf("  Location: %.6f, %.6f (%s)\n",
            s.latitude, s.longitude, s.timezone);
    if (s.attempted)
        terminal_console_printf("  Last attempt: %llu s ago\n",
            (unsigned long long)s.last_attempt_age_seconds);
    else
        terminal_console_printf("  Last attempt: not recorded\n");
    if (s.has_success)
        terminal_console_printf("  Last success: %llu s ago\n",
            (unsigned long long)s.last_success_age_seconds);
    else
        terminal_console_printf("  Last success: not recorded\n");
    terminal_console_printf("  Last error: %s\n", s.last_error[0] ? s.last_error : "(none)");
}

static void execute_weather_apply(const char *lat_text, const char *lon_text,
                                  const char *timezone)
{
    char *lat_end = NULL, *lon_end = NULL;
    const double lat = strtod(lat_text, &lat_end);
    const double lon = strtod(lon_text, &lon_end);
    if (lat_end == lat_text || *lat_end || lon_end == lon_text || *lon_end ||
        !isfinite(lat) || !isfinite(lon)) {
        terminal_console_printf("Usage: weather apply LAT LON TIMEZONE\n");
        return;
    }
    const esp_err_t err = telemetry_weather_set_location(lat, lon, timezone);
    terminal_console_printf("weather apply: %s\n",
        err == ESP_OK ? "location accepted; fetch queued" : esp_err_to_name(err));
    print_weather_status();
}

static void execute_weather_wait(const char *seconds_text)
{
    char *end = NULL;
    const unsigned long seconds = strtoul(seconds_text, &end, 10);
    if (end == seconds_text || *end || seconds < 1UL || seconds > 30UL) {
        terminal_console_printf("Usage: weather wait SECONDS (1..30)\n");
        return;
    }
    const int64_t deadline = esp_timer_get_time() + (int64_t)seconds * 1000000LL;
    telemetry_weather_status_t s = {0};
    do {
        if (telemetry_weather_get_status(&s) != ESP_OK) {
            terminal_console_printf("Weather status unavailable.\n");
            return;
        }
        if (!s.fetching && !s.refresh_queued) {
            terminal_console_printf("Weather worker is idle.\n");
            print_weather_status();
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    } while (esp_timer_get_time() < deadline);
    terminal_console_printf("Weather wait timed out after %lu s.\n", seconds);
    print_weather_status();
}

static void execute_socket_probe(void);
static void execute_dns_probe(const char *hostname);

static void execute_weather_diag(void)
{
    terminal_console_printf("\n=== WEATHER DIAGNOSTIC ===\n");
    print_wifi_status();
    print_weather_status();
    terminal_console_printf("\n=== OPEN-METEO DNS / SOCKET PROBES ===\n");
    execute_dns_probe("api.open-meteo.com");
    execute_socket_probe();
    terminal_console_printf("\n=== MEMORY DIAGNOSTIC ===\n");
    terminal_command_execute_memory_diagnostic();
}
#endif

static void execute_socket_probe(void)
{
    errno = 0;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    const int socket_errno = errno;
    if (fd < 0) {
        terminal_console_printf("TCP socket allocation FAILED: errno=%d (%s)\n",
                       socket_errno, strerror(socket_errno));
        return;
    }
    terminal_console_printf("TCP socket allocation OK: fd=%d\n", fd);
    if (close(fd) != 0) {
        const int close_errno = errno;
        terminal_console_printf("Socket close FAILED: errno=%d (%s)\n",
                       close_errno, strerror(close_errno));
    } else {
        terminal_console_printf("Socket closed successfully.\n");
    }
}

static void execute_dns_probe(const char *hostname)
{
    struct addrinfo hints = {0};
    struct addrinfo *results = NULL;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = 0;

    errno = 0;
    const int result = getaddrinfo(hostname, NULL, &hints, &results);
    const int dns_errno = errno;
    if (result != 0) {
        terminal_console_printf("DNS FAILED for %s: getaddrinfo=%d, errno=%d\n",
                       hostname, result, dns_errno);
        return;
    }

    unsigned count = 0U;
    for (const struct addrinfo *entry = results; entry != NULL; entry = entry->ai_next) {
        char address[64] = {0};
        if (entry->ai_family == AF_INET) {
            const struct sockaddr_in *ip = (const struct sockaddr_in *)entry->ai_addr;
            (void)inet_ntop(AF_INET, &ip->sin_addr, address, sizeof(address));
        } else if (entry->ai_family == AF_INET6) {
            const struct sockaddr_in6 *ip = (const struct sockaddr_in6 *)entry->ai_addr;
            (void)inet_ntop(AF_INET6, &ip->sin6_addr, address, sizeof(address));
        }
        terminal_console_printf("  DNS address %u: family=%d %s\n", ++count,
                       entry->ai_family, address[0] ? address : "(unprintable)");
    }
    freeaddrinfo(results);
    terminal_console_printf("DNS resolution OK: %u address(es).\n", count);
}

bool terminal_command_handle_network(char **tokens, size_t token_count)
{
    if (tokens == NULL || token_count == 0U) return false;
    if (strcasecmp(tokens[0], "wifi") == 0) {
        if (token_count == 2U && strcasecmp(tokens[1], "status") == 0) print_wifi_status();
        else terminal_console_printf("Usage: wifi status\n");
        return true;
    }
    if (strcasecmp(tokens[0], "net") == 0) {
        if (token_count == 2U && strcasecmp(tokens[1], "socket") == 0) {
            execute_socket_probe();
        } else if (token_count == 3U && strcasecmp(tokens[1], "resolve") == 0) {
            execute_dns_probe(tokens[2]);
        } else if (token_count == 3U && strcasecmp(tokens[1], "diag") == 0) {
            print_wifi_status();
            execute_dns_probe(tokens[2]);
            execute_socket_probe();
        } else {
            terminal_console_printf("Usage: net socket | net resolve HOST | net diag HOST\n");
        }
        return true;
    }
    if (strcasecmp(tokens[0], "weather") == 0) {
#if defined(CONFIG_OPEN_METEO_WEATHER_ENABLE) && CONFIG_OPEN_METEO_WEATHER_ENABLE
        if (token_count == 2U && strcasecmp(tokens[1], "status") == 0) {
            print_weather_status();
        } else if (token_count == 2U && strcasecmp(tokens[1], "refresh") == 0) {
            const esp_err_t error = telemetry_weather_request_refresh();
            terminal_console_printf("weather refresh: %s\n",
                error == ESP_OK ? "refresh queued" : esp_err_to_name(error));
            print_weather_status();
        } else if (token_count == 2U && strcasecmp(tokens[1], "diag") == 0) {
            execute_weather_diag();
        } else if (token_count == 3U && strcasecmp(tokens[1], "wait") == 0) {
            execute_weather_wait(tokens[2]);
        } else if (token_count == 5U && strcasecmp(tokens[1], "apply") == 0) {
            execute_weather_apply(tokens[2], tokens[3], tokens[4]);
        } else {
            terminal_console_printf("Usage: weather status | refresh | diag | wait SECONDS | apply LAT LON TIMEZONE\n");
        }
#else
        terminal_console_printf("Weather telemetry is not included in this build.\n");
#endif
        return true;
    }
    return false;
}

#endif /* SIBOS_CFG_TERMINAL_COMMAND_ENABLE */
