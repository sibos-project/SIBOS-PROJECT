#include "web_server_internal.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "project_config.h"
#include "sd_card.h"
#include "storage_manager.h"
#include "telemetry_logger.h"
#include "web_auth.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "web_storage";

#define WEB_SERVER_FILE_LIST_LIMIT 64U
#define WEB_SERVER_SD_PREVIEW_MAX_BYTES  (64ULL * 1024ULL)
#define WEB_SERVER_SD_PREVIEW_BYTES       1024U
#define WEB_SERVER_SD_HEX_PREVIEW_BYTES    256U
#define WEB_SERVER_SD_HEX_LINE_BYTES        16U
#define WEB_SERVER_SD_TRANSFER_MAX_BYTES (8ULL * 1024ULL * 1024ULL)
#define WEB_SERVER_SD_TRANSFER_CHUNK     1024U

#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
static int sd_url_hex_value(char value)
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

/* ESP-IDF's query helpers copy raw URL bytes; decode the path before using it
 * with FATFS. Reject malformed escapes and encoded NUL to avoid truncation. */
static esp_err_t sd_decode_url_component(const char *encoded,
                                         char *decoded,
                                         size_t decoded_size)
{
    if (encoded == NULL || decoded == NULL || decoded_size == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t used = 0U;
    for (const char *cursor = encoded; *cursor != '\0'; ++cursor) {
        unsigned char value = (unsigned char)*cursor;
        if (value == '%') {
            if (cursor[1] == '\0' || cursor[2] == '\0') {
                decoded[0] = '\0';
                return ESP_ERR_INVALID_ARG;
            }
            const int high = sd_url_hex_value(cursor[1]);
            const int low = sd_url_hex_value(cursor[2]);
            if (high < 0 || low < 0) {
                decoded[0] = '\0';
                return ESP_ERR_INVALID_ARG;
            }
            value = (unsigned char)((high << 4) | low);
            cursor += 2;
        } else if (value == '+') {
            value = ' ';
        }

        if (value == '\0') {
            decoded[0] = '\0';
            return ESP_ERR_INVALID_ARG;
        }
        if (used + 1U >= decoded_size) {
            decoded[0] = '\0';
            return ESP_ERR_INVALID_SIZE;
        }
        decoded[used++] = (char)value;
    }
    decoded[used] = '\0';
    return ESP_OK;
}

static esp_err_t sd_get_relative_path_from_query(httpd_req_t *request,
                                                  char *relative_path,
                                                  size_t path_size)
{
    if (request == NULL || relative_path == NULL || path_size == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    relative_path[0] = '\0';

    /* A maximum 127-byte decoded path can occupy 381 escaped bytes plus the
     * "path=" key, so keep enough room for a fully escaped valid path. */
    char query[448] = {0};
    char encoded_path[384] = {0};
    const size_t query_length = httpd_req_get_url_query_len(request);
    if (query_length == 0U || query_length >= sizeof(query)) {
        return query_length == 0U ? ESP_OK : ESP_ERR_INVALID_SIZE;
    }

    esp_err_t error = httpd_req_get_url_query_str(request, query,
                                                   sizeof(query));
    if (error != ESP_OK) return error;
    error = httpd_query_key_value(query, "path", encoded_path,
                                  sizeof(encoded_path));
    if (error != ESP_OK) return error;
    return sd_decode_url_component(encoded_path, relative_path, path_size);
}
static bool sd_relative_path_is_safe(const char *path)
{
    if (path == NULL || path[0] == '/') {
        return false;
    }

    const size_t length = strlen(path);
    if (length >= 128U) {
        return false;
    }
    if (length == 0U) {
        return true;
    }

    const char *component = path;
    for (const unsigned char *cursor = (const unsigned char *)path; ; ++cursor) {
        const unsigned char value = *cursor;
        /* NUL terminates the final component; it is not an invalid path byte. */
        if (value == '\\' || value == ':' || value == '?' || value == '#' ||
            value == '*' || value == '"' || value == '<' || value == '>' ||
            value == '|' || (value != '\0' && value < 0x20U) ||
            value == 0x7fU) {
            return false;
        }

        if (value == '/' || value == '\0') {
            const size_t component_length =
                (size_t)((const char *)cursor - component);
            if (component_length == 0U ||
                (component_length == 1U && component[0] == '.') ||
                (component_length == 2U && component[0] == '.' &&
                 component[1] == '.')) {
                return false;
            }
            if (value == '\0') {
                break;
            }
            component = (const char *)cursor + 1;
        }
    }
    return true;
}
#endif

#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
/* Small operation wrappers keep each FATFS call serialized with telemetry. */
static int sd_web_stat(const char *path, struct stat *info)
{
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return -1; }
    const int result = stat(path, info); const int saved_errno = errno;
    storage_manager_sd_io_unlock(); errno = saved_errno; return result;
}
static int sd_web_mkdir(const char *path, mode_t mode)
{
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return -1; }
    const int result = mkdir(path, mode); const int saved_errno = errno;
    storage_manager_sd_io_unlock();
    if (result == 0) storage_manager_sd_stats_invalidate();
    errno = saved_errno; return result;
}
static int sd_web_rmdir(const char *path)
{
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return -1; }
    const int result = rmdir(path); const int saved_errno = errno;
    storage_manager_sd_io_unlock();
    if (result == 0) storage_manager_sd_stats_invalidate();
    errno = saved_errno; return result;
}
static int sd_web_unlink(const char *path)
{
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return -1; }
    const int result = unlink(path); const int saved_errno = errno;
    storage_manager_sd_io_unlock();
    if (result == 0) storage_manager_sd_stats_invalidate();
    errno = saved_errno; return result;
}
static int sd_web_remove(const char *path)
{
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return -1; }
    const int result = remove(path); const int saved_errno = errno;
    storage_manager_sd_io_unlock();
    if (result == 0) storage_manager_sd_stats_invalidate();
    errno = saved_errno; return result;
}
static int sd_web_rename(const char *source, const char *destination)
{
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return -1; }
    const int result = rename(source, destination); const int saved_errno = errno;
    storage_manager_sd_io_unlock();
    if (result == 0) storage_manager_sd_stats_invalidate();
    errno = saved_errno; return result;
}
static FILE *sd_web_fopen(const char *path, const char *mode)
{
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return NULL; }
    FILE *file = fopen(path, mode); const int saved_errno = errno;
    storage_manager_sd_io_unlock(); errno = saved_errno; return file;
}
static size_t sd_web_fread(FILE *file, void *buffer, size_t length, bool *read_failed)
{
    if (read_failed != NULL) *read_failed = true;
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return 0U; }
    const size_t result = fread(buffer, 1U, length, file);
    if (read_failed != NULL) *read_failed = ferror(file) != 0;
    storage_manager_sd_io_unlock(); return result;
}
static size_t sd_web_fwrite(const void *buffer, size_t length, FILE *file)
{
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return 0U; }
    const size_t result = fwrite(buffer, 1U, length, file);
    storage_manager_sd_io_unlock(); return result;
}
static int sd_web_fflush(FILE *file)
{
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return -1; }
    const int result = fflush(file); const int saved_errno = errno;
    storage_manager_sd_io_unlock(); errno = saved_errno; return result;
}
static int sd_web_fclose(FILE *file)
{
    if (storage_manager_sd_io_lock(pdMS_TO_TICKS(10000)) != ESP_OK) { errno = EBUSY; return -1; }
    const int result = fclose(file); const int saved_errno = errno;
    storage_manager_sd_io_unlock(); errno = saved_errno; return result;
}
#endif

static esp_err_t files_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_session(request) != ESP_OK) {
        return ESP_OK;
    }

#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
    if (!sd_card_is_mounted()) {
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(request,
                                  "{\"available\":false,\"reason\":\"not_mounted\"}");
    }

    char relative_path[128] = {0};
    if (sd_get_relative_path_from_query(request, relative_path,
                                        sizeof(relative_path)) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Invalid file-list path.");
    }
    if (!sd_relative_path_is_safe(relative_path)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "The requested path is not a safe relative SD-card path.");
    }

    char directory_path[160] = {0};
    const int directory_length = snprintf(
        directory_path, sizeof(directory_path), "/sdcard%s%s",
        relative_path[0] == '\0' ? "" : "/", relative_path);
    if (directory_length < 0 ||
        (size_t)directory_length >= sizeof(directory_path)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "The requested path is too long.");
    }

    typedef struct {
        char name[STORAGE_MANAGER_ENTRY_NAME_MAX];
        uint64_t size_bytes;
        bool is_directory;
    } web_server_file_list_item_t;
    typedef struct {
        char escaped_path[(130U * 6U) + 1U];
        char response_header[900];
        char escaped_name[(STORAGE_MANAGER_ENTRY_NAME_MAX * 6U) + 1U];
        char item_json[1900];
        web_server_file_list_item_t items[WEB_SERVER_FILE_LIST_LIMIT];
    } web_server_file_list_workspace_t;

    web_server_file_list_workspace_t *workspace =
        web_server_alloc_buffer(sizeof(*workspace));
    if (workspace == NULL) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Not enough memory for the directory response.");
    }

    char display_path[130] = {0};
    (void)snprintf(display_path, sizeof(display_path), "/%s", relative_path);
    web_server_json_escape_string(display_path, workspace->escaped_path,
                       sizeof(workspace->escaped_path));

    /* Snapshot directory metadata under the shared FATFS mutex, then send HTTP
     * chunks after releasing it so a slow client cannot stall SD telemetry. */
    esp_err_t error = storage_manager_sd_io_lock(pdMS_TO_TICKS(10000));
    if (error != ESP_OK) {
        heap_caps_free(workspace);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "The SD card is busy.");
    }
    errno = 0;
    DIR *directory = opendir(directory_path);
    if (directory == NULL) {
        const int open_errno = errno;
        ESP_LOGE(TAG, "SD web list: opendir failed path='%s' errno=%d (%s)",
                 directory_path, open_errno, strerror(open_errno));
        storage_manager_sd_io_unlock();
        heap_caps_free(workspace);
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                   "The requested directory was not found.");
    }

    size_t count = 0U;
    size_t raw_entries = 0U;
    size_t stat_failures = 0U;
    size_t path_failures = 0U;
    int readdir_errno = 0;
    bool truncated = false;
    while (count < WEB_SERVER_FILE_LIST_LIMIT) {
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (entry == NULL) { readdir_errno = errno; break; }
        raw_entries++;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0 ||
            strncmp(entry->d_name, ".yotta-upload-", 14U) == 0) {
            continue;
        }

        char full_path[416] = {0};
        const int path_length = snprintf(full_path, sizeof(full_path),
                                         "%s/%s", directory_path, entry->d_name);
        if (path_length < 0 || (size_t)path_length >= sizeof(full_path)) {
            path_failures++;
            continue;
        }
        struct stat info = {0};
        if (stat(full_path, &info) != 0) {
            stat_failures++;
            ESP_LOGW(TAG, "SD web list: stat failed entry='%s' errno=%d (%s)",
                     full_path, errno, strerror(errno));
            continue;
        }

        web_server_file_list_item_t *item = &workspace->items[count];
        (void)strlcpy(item->name, entry->d_name, sizeof(item->name));
        item->is_directory = S_ISDIR(info.st_mode);
        item->size_bytes = item->is_directory ? 0U : (uint64_t)info.st_size;
        count++;
    }

    if (count == WEB_SERVER_FILE_LIST_LIMIT) {
        struct dirent *entry;
        while ((entry = readdir(directory)) != NULL) {
            if (strcmp(entry->d_name, ".") != 0 &&
                strcmp(entry->d_name, "..") != 0 &&
                strncmp(entry->d_name, ".yotta-upload-", 14U) != 0) {
                truncated = true;
                break;
            }
        }
    }
    closedir(directory);
    storage_manager_sd_io_unlock();
    ESP_LOGI(TAG,
             "SD web list: path='%s' raw=%u accepted=%u stat_fail=%u path_fail=%u readdir_errno=%d truncated=%d",
             directory_path, (unsigned)raw_entries, (unsigned)count,
             (unsigned)stat_failures, (unsigned)path_failures,
             readdir_errno, truncated);

    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    const int header_length = snprintf(
        workspace->response_header, sizeof(workspace->response_header),
        "{\"available\":true,\"path\":\"%s\",\"items\":[",
        workspace->escaped_path);
    if (header_length < 0 ||
        (size_t)header_length >= sizeof(workspace->response_header)) {
        heap_caps_free(workspace);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not build the directory response.");
    }

    error = httpd_resp_send_chunk(request, workspace->response_header,
                                  header_length);
    for (size_t index = 0U; error == ESP_OK && index < count; ++index) {
        const web_server_file_list_item_t *item = &workspace->items[index];
        web_server_json_escape_string(item->name, workspace->escaped_name,
                           sizeof(workspace->escaped_name));
        const int item_length = snprintf(
            workspace->item_json, sizeof(workspace->item_json),
            "%s{\"name\":\"%s\",\"type\":\"%s\",\"size_bytes\":%llu}",
            index == 0U ? "" : ",", workspace->escaped_name,
            item->is_directory ? "directory" : "file",
            (unsigned long long)item->size_bytes);
        if (item_length < 0 ||
            (size_t)item_length >= sizeof(workspace->item_json)) {
            error = ESP_FAIL;
            break;
        }
        error = httpd_resp_send_chunk(request, workspace->item_json, item_length);
    }

    if (error == ESP_OK) {
        char closing[96];
        const int closing_length = snprintf(
            closing, sizeof(closing),
            "],\"count\":%u,\"truncated\":%s}",
            (unsigned)count, truncated ? "true" : "false");
        error = (closing_length > 0 && (size_t)closing_length < sizeof(closing))
                    ? httpd_resp_send_chunk(request, closing, closing_length)
                    : ESP_FAIL;
    }
    if (error == ESP_OK) error = httpd_resp_send_chunk(request, NULL, 0);
    heap_caps_free(workspace);
    return error;
#else
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request,
                              "{\"available\":false,\"reason\":\"disabled\"}");
#endif
}

static esp_err_t send_json_escaped_stream(httpd_req_t *request,
                                               const char *value,
                                               size_t length)
{
    static const char hex[] = "0123456789abcdef";
    char chunk[128];
    size_t used = 0U;

    for (size_t index = 0U; index < length; ++index) {
        const unsigned char ch = (unsigned char)value[index];
        char escaped[6];
        size_t escaped_length = 1U;
        escaped[0] = (char)ch;
        if (ch == '"' || ch == '\\') {
            escaped[0] = '\\';
            escaped[1] = (char)ch;
            escaped_length = 2U;
        } else if (ch < 0x20U) {
            escaped[0] = '\\';
            escaped[1] = 'u';
            escaped[2] = '0';
            escaped[3] = '0';
            escaped[4] = hex[ch >> 4];
            escaped[5] = hex[ch & 0x0fU];
            escaped_length = 6U;
        }

        if (used + escaped_length > sizeof(chunk)) {
            const esp_err_t send_error = httpd_resp_send_chunk(
                request, chunk, (ssize_t)used);
            if (send_error != ESP_OK) return send_error;
            used = 0U;
        }
        memcpy(chunk + used, escaped, escaped_length);
        used += escaped_length;
    }

    if (used > 0U) {
        return httpd_resp_send_chunk(request, chunk, (ssize_t)used);
    }
    return ESP_OK;
}

static bool sd_preview_is_printable_utf8(const uint8_t *bytes, size_t length)
{
    size_t index = 0U;
    while (index < length) {
        const uint8_t first = bytes[index++];
        if (first < 0x80U) {
            if (first == 0U ||
                (first < 0x20U && first != '\n' && first != '\r' && first != '\t') ||
                first == 0x7fU) return false;
            continue;
        }

        uint32_t codepoint = 0U;
        size_t continuation_count = 0U;
        if (first >= 0xc2U && first <= 0xdfU) {
            codepoint = first & 0x1fU;
            continuation_count = 1U;
        } else if (first >= 0xe0U && first <= 0xefU) {
            codepoint = first & 0x0fU;
            continuation_count = 2U;
        } else if (first >= 0xf0U && first <= 0xf4U) {
            codepoint = first & 0x07U;
            continuation_count = 3U;
        } else {
            return false;
        }
        if (index + continuation_count > length) return false;
        for (size_t part = 0U; part < continuation_count; ++part) {
            const uint8_t next = bytes[index++];
            if ((next & 0xc0U) != 0x80U) return false;
            if (part == 0U) {
                if (first == 0xe0U && next < 0xa0U) return false;
                if (first == 0xedU && next >= 0xa0U) return false;
                if (first == 0xf0U && next < 0x90U) return false;
                if (first == 0xf4U && next >= 0x90U) return false;
            }
            codepoint = (codepoint << 6) | (uint32_t)(next & 0x3fU);
        }
        /* C1 control characters are not suitable for the text preview. */
        if (codepoint >= 0x80U && codepoint <= 0x9fU) return false;
    }
    return true;
}

static size_t sd_build_hex_preview(const uint8_t *bytes, size_t length,
                                   char *output, size_t output_size)
{
    if (output == NULL || output_size == 0U) return 0U;
    output[0] = '\0';
    size_t used = 0U;
    for (size_t offset = 0U; offset < length; offset += WEB_SERVER_SD_HEX_LINE_BYTES) {
        const size_t line_bytes =
            (length - offset) > WEB_SERVER_SD_HEX_LINE_BYTES
                ? WEB_SERVER_SD_HEX_LINE_BYTES : length - offset;
        int written = snprintf(output + used, output_size - used,
                               "%08lx  ", (unsigned long)offset);
        if (written < 0 || (size_t)written >= output_size - used) break;
        used += (size_t)written;

        for (size_t column = 0U; column < WEB_SERVER_SD_HEX_LINE_BYTES; ++column) {
            const char *separator = (column == 8U) ? " " : "";
            if (column < line_bytes) {
                written = snprintf(output + used, output_size - used,
                                   "%s%02x ", separator,
                                   (unsigned)bytes[offset + column]);
            } else {
                written = snprintf(output + used, output_size - used,
                                   "%s   ", separator);
            }
            if (written < 0 || (size_t)written >= output_size - used) {
                output[used] = '\0';
                return used;
            }
            used += (size_t)written;
        }

        written = snprintf(output + used, output_size - used, " |");
        if (written < 0 || (size_t)written >= output_size - used) break;
        used += (size_t)written;
        for (size_t column = 0U; column < line_bytes; ++column) {
            const uint8_t value = bytes[offset + column];
            const char printable = (value >= 0x20U && value <= 0x7eU)
                                       ? (char)value : '.';
            if (used + 1U >= output_size) break;
            output[used++] = printable;
        }
        if (used + 3U >= output_size) break;
        output[used++] = '|';
        output[used++] = '\n';
        output[used] = '\0';
    }
    return used;
}

static esp_err_t files_read_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_session(request) != ESP_OK) return ESP_OK;

#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
    if (!sd_card_is_mounted()) {
        httpd_resp_set_status(request, "409 Conflict");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(request,
                                  "{\"available\":false,\"reason\":\"not_mounted\"}");
    }

    char relative_path[128] = {0};
    if (sd_get_relative_path_from_query(request, relative_path,
                                        sizeof(relative_path)) != ESP_OK ||
        !sd_relative_path_is_safe(relative_path) || relative_path[0] == '\0') {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "A valid relative SD-card file path is required.");
    }

    char full_path[160] = {0};
    const int full_length = snprintf(full_path, sizeof(full_path),
                                     "/sdcard/%s", relative_path);
    if (full_length < 0 || (size_t)full_length >= sizeof(full_path)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "The requested file path is too long.");
    }

    esp_err_t error = storage_manager_sd_io_lock(pdMS_TO_TICKS(10000));
    if (error != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "The SD card is busy.");
    }
    struct stat info = {0};
    if (stat(full_path, &info) != 0 || S_ISDIR(info.st_mode)) {
        storage_manager_sd_io_unlock();
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                   "The requested file was not found.");
    }
    if ((uint64_t)info.st_size > WEB_SERVER_SD_PREVIEW_MAX_BYTES) {
        storage_manager_sd_io_unlock();
        httpd_resp_set_status(request, "413 Payload Too Large");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        char response[160];
        (void)snprintf(
            response, sizeof(response),
            "{\"available\":false,\"reason\":\"preview_too_large\","
            "\"size_bytes\":%llu,\"max_preview_bytes\":%llu}",
            (unsigned long long)info.st_size,
            (unsigned long long)WEB_SERVER_SD_PREVIEW_MAX_BYTES);
        return httpd_resp_sendstr(request, response);
    }

    FILE *file = fopen(full_path, "rb");
    if (file == NULL) {
        storage_manager_sd_io_unlock();
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "The requested file could not be opened.");
    }

    char content[WEB_SERVER_SD_PREVIEW_BYTES + 1U] = {0};
    const size_t bytes_read = fread(content, 1U, WEB_SERVER_SD_PREVIEW_BYTES, file);
    const bool read_failed = ferror(file) != 0;
    const int close_result = fclose(file);
    storage_manager_sd_io_unlock();
    if (read_failed || close_result != 0) {
        memset(content, 0, sizeof(content));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "The requested file could not be read.");
    }

    const bool binary = !sd_preview_is_printable_utf8(
        (const uint8_t *)content, bytes_read);
    char hex_preview[WEB_SERVER_SD_HEX_PREVIEW_BYTES * 6U + 128U] = {0};
    const char *preview = content;
    size_t preview_length = bytes_read;
    const char *preview_mode = "text";
    bool preview_truncated = (uint64_t)bytes_read < (uint64_t)info.st_size;
    if (binary) {
        const size_t hex_bytes = bytes_read > WEB_SERVER_SD_HEX_PREVIEW_BYTES
                                     ? WEB_SERVER_SD_HEX_PREVIEW_BYTES : bytes_read;
        preview_length = sd_build_hex_preview(
            (const uint8_t *)content, hex_bytes, hex_preview, sizeof(hex_preview));
        preview = hex_preview;
        preview_mode = "hex";
        preview_truncated = hex_bytes < (uint64_t)info.st_size;
    }

    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");

    const char *display_name = strrchr(relative_path, '/') != NULL
        ? strrchr(relative_path, '/') + 1 : relative_path;
    char header[192] = {0};
    const int header_length = snprintf(
        header, sizeof(header), "{\"available\":true,\"name\":\"");
    if (header_length < 0 || (size_t)header_length >= sizeof(header)) {
        memset(content, 0, sizeof(content));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "File preview response exceeded its buffer.");
    }

    error = httpd_resp_send_chunk(request, header, header_length);
    if (error == ESP_OK) {
        error = send_json_escaped_stream(request, display_name, strlen(display_name));
    }
    char metadata[128] = {0};
    const int metadata_length = snprintf(
        metadata, sizeof(metadata),
        "\",\"size_bytes\":%llu,\"binary\":%s,"
        "\"preview_mode\":\"%s\",\"truncated\":%s,\"preview\":\"",
        (unsigned long long)info.st_size,
        binary ? "true" : "false", preview_mode,
        preview_truncated ? "true" : "false");
    if (metadata_length < 0 || (size_t)metadata_length >= sizeof(metadata)) {
        memset(content, 0, sizeof(content));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "File preview response exceeded its buffer.");
    }
    if (error == ESP_OK) error = httpd_resp_send_chunk(request, metadata, metadata_length);
    if (error == ESP_OK) {
        error = send_json_escaped_stream(request, preview, preview_length);
    }
    if (error == ESP_OK) error = httpd_resp_send_chunk(request, "\"}", 2);
    if (error == ESP_OK) error = httpd_resp_send_chunk(request, NULL, 0);
    memset(content, 0, sizeof(content));
    memset(hex_preview, 0, sizeof(hex_preview));
    return error;
#else
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request,
                              "{\"available\":false,\"reason\":\"disabled\"}");
#endif
}

/*
 * SD-card download is streamed from the card in bounded chunks. This route
 * permits authenticated reads; only future mutation routes may edit files,
 * and those must independently require Owner/Co-owner/Admin authorization.
 */
static esp_err_t files_download_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_session(request) != ESP_OK) return ESP_OK;

#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
    if (!sd_card_is_mounted()) {
        httpd_resp_set_status(request, "409 Conflict");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(request,
                                  "{\"available\":false,\"reason\":\"not_mounted\"}");
    }

    char relative_path[128] = {0};
    if (sd_get_relative_path_from_query(request, relative_path,
                                        sizeof(relative_path)) != ESP_OK ||
        !sd_relative_path_is_safe(relative_path) || relative_path[0] == '\0') {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "A valid relative SD-card file path is required.");
    }

    char full_path[160] = {0};
    const int full_length = snprintf(full_path, sizeof(full_path),
                                     "/sdcard/%s", relative_path);
    if (full_length < 0 || (size_t)full_length >= sizeof(full_path)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "The requested file path is too long.");
    }

    struct stat info = {0};
    if (sd_web_stat(full_path, &info) != 0 || !S_ISREG(info.st_mode)) {
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                   "The requested regular file was not found.");
    }
    if (info.st_size < 0 ||
        (uint64_t)info.st_size > WEB_SERVER_SD_TRANSFER_MAX_BYTES) {
        httpd_resp_set_status(request, "413 Payload Too Large");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        char response[160] = {0};
        (void)snprintf(
            response, sizeof(response),
            "{\"available\":false,\"reason\":\"download_too_large\","
            "\"size_bytes\":%llu,\"max_transfer_bytes\":%llu}",
            (unsigned long long)(info.st_size < 0 ? 0 : info.st_size),
            (unsigned long long)WEB_SERVER_SD_TRANSFER_MAX_BYTES);
        return httpd_resp_sendstr(request, response);
    }

    FILE *file = sd_web_fopen(full_path, "rb");
    if (file == NULL) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "The requested file could not be opened.");
    }

    const char *file_name = strrchr(relative_path, '/');
    file_name = file_name != NULL ? file_name + 1 : relative_path;
    char disposition[192] = {0};
    const int disposition_length = snprintf(
        disposition, sizeof(disposition),
        "attachment; filename=\"%s\"", file_name);
    if (disposition_length < 0 ||
        (size_t)disposition_length >= sizeof(disposition)) {
        sd_web_fclose(file);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "The requested filename is too long.");
    }

    httpd_resp_set_type(request, "application/octet-stream");
    httpd_resp_set_hdr(request, "Content-Disposition", disposition);
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");

    uint8_t chunk[WEB_SERVER_SD_TRANSFER_CHUNK] = {0};
    uint64_t remaining = (uint64_t)info.st_size;
    esp_err_t error = ESP_OK;
    while (remaining > 0U && error == ESP_OK) {
        const size_t requested = remaining > sizeof(chunk)
            ? sizeof(chunk) : (size_t)remaining;
        bool read_failed = false;
        const size_t received = sd_web_fread(file, chunk, requested, &read_failed);
        if (received == 0U) {
            ESP_LOGW(TAG, "SD download ended before the initial file size (%llu bytes remain)",
                     (unsigned long long)remaining);
            error = ESP_FAIL;
            break;
        }
        error = httpd_resp_send_chunk(request, (const char *)chunk,
                                      (ssize_t)received);
        remaining -= received;
        if (received < requested && read_failed) {
            ESP_LOGW(TAG, "SD download read error for %s", relative_path);
            error = ESP_FAIL;
        }
    }

    memset(chunk, 0, sizeof(chunk));
    sd_web_fclose(file);
    if (error == ESP_OK && remaining == 0U) {
        error = httpd_resp_send_chunk(request, NULL, 0);
    }
    return error;
#else
    httpd_resp_set_status(request, "501 Not Implemented");
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request,
                              "{\"available\":false,\"reason\":\"disabled\"}");
#endif
}

/*
 * SD uploads are deliberately create-only: a target that already exists is
 * never overwritten. The request body is received and written in fixed-size
 * chunks to a temporary file in the same directory, then renamed only after
 * every byte has arrived and the file has been flushed and closed.
 */
static esp_err_t files_upload_send_error(httpd_req_t *request,
                                         const char *status,
                                         const char *reason)
{
    /* This helper intentionally returns ESP_FAIL after sending an error when
     * the request body may remain unread. Keep the real rejection reason in
     * the application log; ESP-IDF's generic httpd_uri warning alone is not
     * enough to diagnose an upload failure. */
    ESP_LOGW(TAG, "SD upload rejected: HTTP %s (%s)", status, reason);

    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    char response[128] = {0};
    const int length = snprintf(response, sizeof(response),
                                "{\"available\":false,\"reason\":\"%s\"}",
                                reason);
    if (length < 0 || (size_t)length >= sizeof(response)) {
        (void)httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Could not build upload error response.");
        return ESP_FAIL;
    }
    const esp_err_t send_error = httpd_resp_sendstr(request, response);
    /* Closing the request session avoids draining an untrusted, potentially
     * large upload body after rejecting the request. */
    return send_error == ESP_OK ? ESP_FAIL : send_error;
}

static esp_err_t files_upload_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if ((uint64_t)request->content_len > WEB_SERVER_SD_TRANSFER_MAX_BYTES) {
        return files_upload_send_error(request, "413 Payload Too Large",
                                       "upload_too_large");
    }
    const esp_err_t auth_error = web_auth_require_admin_session(request);
    if (auth_error != ESP_OK) {
        ESP_LOGW(TAG,
                 "SD upload rejected: authorization failed "
                 "(authenticated=%s administrator=%s error=%s)",
                 web_auth_request_authenticated(request) ? "yes" : "no",
                 web_auth_request_is_admin(request) ? "yes" : "no",
                 esp_err_to_name(auth_error));
        return ESP_FAIL;
    }
    if (!web_auth_origin_is_same_site(request)) {
        ESP_LOGW(TAG,
                 "SD upload rejected: Origin/Host same-origin validation failed");
        return files_upload_send_error(request, "403 Forbidden",
                                       "same_origin_required");
    }

#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
    if (!sd_card_is_mounted()) {
        return files_upload_send_error(request, "409 Conflict", "not_mounted");
    }

    char relative_path[128] = {0};
    const size_t query_length = httpd_req_get_url_query_len(request);
    char query[400] = {0};
    char encoded_path[384] = {0};
    esp_err_t query_result = ESP_ERR_NOT_FOUND;
    esp_err_t path_result = ESP_ERR_NOT_FOUND;
    bool path_is_safe = false;

    if (query_length > 0U && query_length < sizeof(query)) {
        query_result = httpd_req_get_url_query_str(request, query,
                                                   sizeof(query));
        if (query_result == ESP_OK) {
            path_result = httpd_query_key_value(query, "path", encoded_path,
                                                sizeof(encoded_path));
            if (path_result == ESP_OK) {
                path_result = sd_decode_url_component(
                    encoded_path, relative_path, sizeof(relative_path));
            }
            if (path_result == ESP_OK) {
                path_is_safe = sd_relative_path_is_safe(relative_path) &&
                               relative_path[0] != '\0';
            }
        }
    } else if (query_length >= sizeof(query)) {
        query_result = ESP_ERR_INVALID_SIZE;
    }

    if (query_result != ESP_OK || path_result != ESP_OK || !path_is_safe) {
        ESP_LOGW(TAG,
                 "SD upload rejected: query_len=%u query_result=%s "
                 "query=\"%s\" path_result=%s path=\"%s\" safe=%s",
                 (unsigned)query_length, esp_err_to_name(query_result), query,
                 esp_err_to_name(path_result), relative_path,
                 path_is_safe ? "yes" : "no");
        return files_upload_send_error(request, "400 Bad Request",
                                       "invalid_path");
    }

    char full_path[160] = {0};
    const int full_length = snprintf(full_path, sizeof(full_path),
                                     "/sdcard/%s", relative_path);
    if (full_length < 0 || (size_t)full_length >= sizeof(full_path)) {
        ESP_LOGW(TAG, "SD upload rejected: full path is too long (%d bytes)",
                 full_length);
        return files_upload_send_error(request, "400 Bad Request",
                                       "invalid_path");
    }

    struct stat target_info = {0};
    if (sd_web_stat(full_path, &target_info) == 0) {
        return files_upload_send_error(request, "409 Conflict", "file_exists");
    }
    if (errno != ENOENT) {
        return files_upload_send_error(request, "500 Internal Server Error",
                                       "target_check_failed");
    }

    char parent_path[160] = {0};
    (void)strlcpy(parent_path, full_path, sizeof(parent_path));
    char *last_separator = strrchr(parent_path, '/');
    if (last_separator == NULL) {
        return files_upload_send_error(request, "400 Bad Request",
                                       "invalid_path");
    }
    *last_separator = '\0';
    struct stat parent_info = {0};
    if (sd_web_stat(parent_path, &parent_info) != 0 ||
        !S_ISDIR(parent_info.st_mode)) {
        return files_upload_send_error(request, "409 Conflict",
                                       "directory_missing");
    }

    char temporary_path[208] = {0};
    const uint32_t nonce = (uint32_t)esp_timer_get_time();
    const int temporary_length = snprintf(
        temporary_path, sizeof(temporary_path),
        "%s/.yotta-upload-%08lx.tmp", parent_path, (unsigned long)nonce);
    if (temporary_length < 0 ||
        (size_t)temporary_length >= sizeof(temporary_path)) {
        return files_upload_send_error(request, "400 Bad Request",
                                       "invalid_path");
    }

    struct stat temporary_info = {0};
    if (sd_web_stat(temporary_path, &temporary_info) == 0) {
        return files_upload_send_error(request, "409 Conflict",
                                       "temporary_path_busy");
    }
    if (errno != ENOENT) {
        return files_upload_send_error(request, "500 Internal Server Error",
                                       "temporary_path_check_failed");
    }

    FILE *file = sd_web_fopen(temporary_path, "wb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Could not create SD upload temporary file: %s",
                 temporary_path);
        return files_upload_send_error(request, "500 Internal Server Error",
                                       "temporary_file_create_failed");
    }

    uint8_t chunk[WEB_SERVER_SD_TRANSFER_CHUNK] = {0};
    size_t remaining = request->content_len;
    unsigned timeout_retries = 0U;
    bool receive_failed = false;
    bool write_failed = false;

    while (remaining > 0U) {
        const size_t requested = remaining > sizeof(chunk)
            ? sizeof(chunk) : remaining;
        const int received = httpd_req_recv(request, (char *)chunk,
                                            (size_t)requested);
        if (received == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeout_retries <= 5U) continue;
            receive_failed = true;
            break;
        }
        if (received <= 0) {
            receive_failed = true;
            break;
        }
        timeout_retries = 0U;

        const size_t written = sd_web_fwrite(chunk, (size_t)received, file);
        if (written != (size_t)received) {
            write_failed = true;
            break;
        }
        remaining -= (size_t)received;
    }

    memset(chunk, 0, sizeof(chunk));
    bool flush_failed = false;
    if (!receive_failed && !write_failed && sd_web_fflush(file) != 0) {
        flush_failed = true;
    }
    if (sd_web_fclose(file) != 0) {
        flush_failed = true;
    }

    if (receive_failed) {
        (void)sd_web_remove(temporary_path);
        ESP_LOGW(TAG, "SD upload body ended early; temporary file removed");
        return ESP_FAIL;
    }
    if (write_failed || flush_failed) {
        (void)sd_web_remove(temporary_path);
        ESP_LOGE(TAG, "SD upload write/flush failed for %s", relative_path);
        return files_upload_send_error(request, "500 Internal Server Error",
                                       "upload_write_failed");
    }

    /* Recheck immediately before rename so an existing destination is never
     * intentionally replaced, even if another local writer created it. */
    if (sd_web_stat(full_path, &target_info) == 0) {
        (void)sd_web_remove(temporary_path);
        return files_upload_send_error(request, "409 Conflict", "file_exists");
    }
    if (errno != ENOENT || sd_web_rename(temporary_path, full_path) != 0) {
        (void)sd_web_remove(temporary_path);
        ESP_LOGE(TAG, "Could not finalize SD upload %s (errno=%d)",
                 relative_path, errno);
        return files_upload_send_error(request, "500 Internal Server Error",
                                       "upload_finalize_failed");
    }

    ESP_LOGI(TAG, "SD upload completed: %s (%u bytes)", relative_path,
             (unsigned)request->content_len);
    httpd_resp_set_status(request, "201 Created");
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    return httpd_resp_sendstr(request,
                              "{\"available\":true,\"uploaded\":true}");
#else
    return files_upload_send_error(request, "501 Not Implemented", "disabled");
#endif
}

static esp_err_t files_manage_send_error(httpd_req_t *request,
                                         const char *status,
                                         const char *reason)
{
    ESP_LOGW(TAG, "SD filesystem operation rejected: HTTP %s (%s)",
             status, reason);
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    char response[144] = {0};
    const int length = snprintf(response, sizeof(response),
                                "{\"available\":false,\"reason\":\"%s\"}",
                                reason);
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not build filesystem error response.");
    }
    return httpd_resp_sendstr(request, response);
}

/* Privileged SD-card mutations. Folder removal is intentionally non-recursive:
 * rmdir only succeeds for empty folders, preventing accidental tree deletion. */
static esp_err_t files_manage_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (request->content_len != 0) {
        (void)files_manage_send_error(request, "400 Bad Request",
                                      "unexpected_request_body");
        return ESP_FAIL;
    }
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;
    if (!web_auth_origin_is_same_site(request)) {
        return files_manage_send_error(request, "403 Forbidden",
                                       "same_origin_required");
    }

#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
    if (!sd_card_is_mounted()) {
        return files_manage_send_error(request, "409 Conflict", "not_mounted");
    }

    char query[448] = {0};
    char action[16] = {0};
    char relative_path[128] = {0};
    const size_t query_length = httpd_req_get_url_query_len(request);
    if (query_length == 0U || query_length >= sizeof(query) ||
        httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "action", action, sizeof(action)) != ESP_OK ||
        sd_get_relative_path_from_query(request, relative_path,
                                        sizeof(relative_path)) != ESP_OK ||
        relative_path[0] == '\0' || !sd_relative_path_is_safe(relative_path)) {
        return files_manage_send_error(request, "400 Bad Request",
                                       "invalid_path_or_action");
    }

    const char *leaf_name = strrchr(relative_path, '/');
    leaf_name = leaf_name != NULL ? leaf_name + 1 : relative_path;
    if (strncmp(leaf_name, ".yotta-upload-", 14U) == 0) {
        return files_manage_send_error(request, "409 Conflict",
                                       "reserved_upload_staging_name");
    }

    char full_path[160] = {0};
    const int full_length = snprintf(full_path, sizeof(full_path),
                                     "/sdcard/%s", relative_path);
    if (full_length < 0 || (size_t)full_length >= sizeof(full_path)) {
        return files_manage_send_error(request, "400 Bad Request",
                                       "path_too_long");
    }

    if (strcmp(action, "mkdir") == 0) {
        struct stat target_info = {0};
        if (sd_web_stat(full_path, &target_info) == 0) {
            return files_manage_send_error(request, "409 Conflict",
                                           "entry_exists");
        }
        if (errno != ENOENT) {
            return files_manage_send_error(request, "500 Internal Server Error",
                                           "target_check_failed");
        }

        char parent_path[160] = {0};
        (void)strlcpy(parent_path, full_path, sizeof(parent_path));
        char *separator = strrchr(parent_path, '/');
        if (separator == NULL) {
            return files_manage_send_error(request, "400 Bad Request",
                                           "invalid_path");
        }
        *separator = '\0';
        struct stat parent_info = {0};
        if (sd_web_stat(parent_path, &parent_info) != 0 ||
            !S_ISDIR(parent_info.st_mode)) {
            return files_manage_send_error(request, "409 Conflict",
                                           "directory_missing");
        }
        if (sd_web_mkdir(full_path, 0775) != 0) {
            ESP_LOGE(TAG, "Could not create SD directory %s (errno=%d)",
                     relative_path, errno);
            return files_manage_send_error(
                request, errno == EEXIST ? "409 Conflict" : "500 Internal Server Error",
                errno == EEXIST ? "entry_exists" : "directory_create_failed");
        }

        ESP_LOGI(TAG, "SD directory created: %s", relative_path);
        httpd_resp_set_status(request, "201 Created");
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
        return httpd_resp_sendstr(request,
                                  "{\"available\":true,\"created\":true}");
    }

    if (strcmp(action, "delete") == 0) {
        struct stat target_info = {0};
        if (sd_web_stat(full_path, &target_info) != 0) {
            return files_manage_send_error(
                request, errno == ENOENT ? "404 Not Found" : "500 Internal Server Error",
                errno == ENOENT ? "entry_not_found" : "target_check_failed");
        }

        if (S_ISDIR(target_info.st_mode)) {
            if (sd_web_rmdir(full_path) != 0) {
                const bool not_empty = errno == ENOTEMPTY || errno == EEXIST;
                ESP_LOGW(TAG, "Could not remove SD directory %s (errno=%d)",
                         relative_path, errno);
                return files_manage_send_error(
                    request, not_empty ? "409 Conflict" : "500 Internal Server Error",
                    not_empty ? "directory_not_empty" : "directory_delete_failed");
            }
        } else if (S_ISREG(target_info.st_mode)) {
            if (sd_web_unlink(full_path) != 0) {
                ESP_LOGE(TAG, "Could not delete SD file %s (errno=%d)",
                         relative_path, errno);
                return files_manage_send_error(request, "500 Internal Server Error",
                                               "file_delete_failed");
            }
        } else {
            return files_manage_send_error(request, "409 Conflict",
                                           "unsupported_entry_type");
        }

        ESP_LOGI(TAG, "SD entry deleted: %s", relative_path);
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
        return httpd_resp_sendstr(request,
                                  "{\"available\":true,\"deleted\":true}");
    }

    return files_manage_send_error(request, "400 Bad Request", "unsupported_action");
#else
    return files_manage_send_error(request, "501 Not Implemented", "disabled");
#endif
}


esp_err_t web_storage_register(httpd_handle_t server)
{
    static const httpd_uri_t files_uri = {
        .uri = "/api/files",
        .method = HTTP_GET,
        .handler = files_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t files_read_uri = {
        .uri = "/api/files/read",
        .method = HTTP_GET,
        .handler = files_read_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t files_download_uri = {
        .uri = "/api/files/download",
        .method = HTTP_GET,
        .handler = files_download_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t files_upload_uri = {
        .uri = "/api/files/upload",
        .method = HTTP_POST,
        .handler = files_upload_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t files_manage_uri = {
        .uri = "/api/files/manage",
        .method = HTTP_POST,
        .handler = files_manage_handler,
        .user_ctx = NULL,
    };

    esp_err_t error = httpd_register_uri_handler(server, &files_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &files_read_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &files_download_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &files_upload_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &files_manage_uri);
    return error;
}
