#include "web_server_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "web_auth.h"

static const char *TAG = "web_nvs";

#define WEB_SERVER_NVS_ENTRY_LIMIT 64U
#define WEB_SERVER_NVS_STRING_LIMIT 1024U
#define WEB_SERVER_NVS_PREVIEW_SIZE 512U

static const char *web_nvs_type_name(nvs_type_t type)
{
    switch (type) {
    case NVS_TYPE_U8: return "U8";
    case NVS_TYPE_I8: return "I8";
    case NVS_TYPE_U16: return "U16";
    case NVS_TYPE_I16: return "I16";
    case NVS_TYPE_U32: return "U32";
    case NVS_TYPE_I32: return "I32";
    case NVS_TYPE_U64: return "U64";
    case NVS_TYPE_I64: return "I64";
    case NVS_TYPE_FLOAT: return "FLOAT";
    case NVS_TYPE_DOUBLE: return "DOUBLE";
    case NVS_TYPE_STR: return "STRING";
    case NVS_TYPE_BLOB: return "BLOB";
    default: return "UNKNOWN";
    }
}

static uint64_t web_nvs_scalar_size(nvs_type_t type)
{
    switch (type) {
    case NVS_TYPE_U8:
    case NVS_TYPE_I8:
        return 1U;
    case NVS_TYPE_U16:
    case NVS_TYPE_I16:
        return 2U;
    case NVS_TYPE_U32:
    case NVS_TYPE_I32:
    case NVS_TYPE_FLOAT:
        return 4U;
    case NVS_TYPE_U64:
    case NVS_TYPE_I64:
    case NVS_TYPE_DOUBLE:
        return 8U;
    default:
        return 0U;
    }
}

static int web_nvs_namespace_compare(const void *left, const void *right)
{
    const char *const *a = (const char *const *)left;
    const char *const *b = (const char *const *)right;
    return strcmp(*a, *b);
}

static bool web_nvs_identifier_is_safe(const char *value, size_t max_length)
{
    if (value == NULL || value[0] == '\0') return false;
    const size_t length = strlen(value);
    if (length >= max_length) return false;
    for (size_t i = 0U; i < length; ++i) {
        const unsigned char ch = (unsigned char)value[i];
        const bool allowed =
            (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '.';
        if (!allowed) return false;
    }
    return true;
}

static esp_err_t web_nvs_query_parameter(httpd_req_t *request,
                                         const char *name,
                                         char *value,
                                         size_t value_size)
{
    if (request == NULL || name == NULL || value == NULL || value_size == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t query_length = httpd_req_get_url_query_len(request);
    if (query_length == 0U || query_length >= 320U) {
        return ESP_ERR_INVALID_SIZE;
    }
    char query[320] = {0};
    if (httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, name, value, value_size) != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

static void web_nvs_prepare_json(httpd_req_t *request)
{
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
}

static esp_err_t nvs_namespaces_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;

    nvs_stats_t stats = {0};
    esp_err_t error = nvs_get_stats("nvs", &stats);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Could not read NVS statistics: %s", esp_err_to_name(error));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "NVS statistics are unavailable.");
    }

    char namespaces[WEB_SERVER_NVS_ENTRY_LIMIT][NVS_NS_NAME_MAX_SIZE] = {{0}};
    char *namespace_sort[WEB_SERVER_NVS_ENTRY_LIMIT] = {0};
    size_t count = 0U;
    bool truncated = false;
    nvs_iterator_t iterator = NULL;
    error = nvs_entry_find("nvs", NULL, NVS_TYPE_ANY, &iterator);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        error = ESP_OK;
    }

    while (error == ESP_OK && iterator != NULL) {
        nvs_entry_info_t info = {0};
        error = nvs_entry_info(iterator, &info);
        if (error != ESP_OK) break;

        bool found = false;
        for (size_t i = 0U; i < count; ++i) {
            if (strcmp(namespaces[i], info.namespace_name) == 0) {
                found = true;
                break;
            }
        }
        if (!found) {
            if (count >= WEB_SERVER_NVS_ENTRY_LIMIT) {
                truncated = true;
                break;
            }
            (void)strlcpy(namespaces[count], info.namespace_name,
                          sizeof(namespaces[count]));
            count++;
        }

        error = nvs_entry_next(&iterator);
        if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
    }
    nvs_release_iterator(iterator);
    if (error != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not enumerate NVS namespaces.");
    }

    for (size_t i = 0U; i < count; ++i) {
        namespace_sort[i] = namespaces[i];
    }
    qsort(namespace_sort, count, sizeof(namespace_sort[0]),
          web_nvs_namespace_compare);

    web_nvs_prepare_json(request);
    char header[256] = {0};
    const int header_length = snprintf(
        header, sizeof(header),
        "{\"available\":true,\"kind\":\"namespaces\","
        "\"count\":%u,"
        "\"stats\":{\"used_entries\":%u,\"free_entries\":%u,"
        "\"available_entries\":%u,\"total_entries\":%u,"
        "\"namespace_count\":%u},\"items\":[",
        (unsigned)count,
        (unsigned)stats.used_entries, (unsigned)stats.free_entries,
        (unsigned)stats.available_entries, (unsigned)stats.total_entries,
        (unsigned)stats.namespace_count);
    if (header_length < 0 || (size_t)header_length >= sizeof(header)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "NVS response is too large.");
    }

    error = httpd_resp_send_chunk(request, header, header_length);
    for (size_t i = 0U; error == ESP_OK && i < count; ++i) {
        char escaped_name[(NVS_NS_NAME_MAX_SIZE * 6U) + 1U] = {0};
        char item[160] = {0};
        web_server_json_escape_string(namespace_sort[i], escaped_name, sizeof(escaped_name));
        const int item_length = snprintf(
            item, sizeof(item), "%s{\"name\":\"%s\",\"type\":\"namespace\"}",
            i == 0U ? "" : ",", escaped_name);
        if (item_length < 0 || (size_t)item_length >= sizeof(item)) {
            error = ESP_FAIL;
            break;
        }
        error = httpd_resp_send_chunk(request, item, item_length);
    }

    if (error == ESP_OK) {
        char closing[64] = {0};
        const int closing_length = snprintf(
            closing, sizeof(closing), "],\"truncated\":%s}",
            truncated ? "true" : "false");
        error = (closing_length > 0 && (size_t)closing_length < sizeof(closing))
                    ? httpd_resp_send_chunk(request, closing, closing_length)
                    : ESP_FAIL;
    }
    if (error == ESP_OK) error = httpd_resp_send_chunk(request, NULL, 0);
    return error;
}

static esp_err_t nvs_keys_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;

    char namespace_name[NVS_NS_NAME_MAX_SIZE] = {0};
    if (web_nvs_query_parameter(request, "namespace",
                                namespace_name, sizeof(namespace_name)) != ESP_OK ||
        !web_nvs_identifier_is_safe(namespace_name, sizeof(namespace_name))) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "A valid NVS namespace is required.");
    }

    nvs_handle_t handle = 0;
    esp_err_t error = nvs_open_from_partition("nvs", namespace_name,
                                               NVS_READONLY, &handle);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                   "The NVS namespace was not found.");
    }
    if (error != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "The NVS namespace could not be opened.");
    }

    nvs_iterator_t iterator = NULL;
    error = nvs_entry_find("nvs", namespace_name, NVS_TYPE_ANY, &iterator);
    if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;

    web_nvs_prepare_json(request);
    char escaped_namespace[(NVS_NS_NAME_MAX_SIZE * 6U) + 1U] = {0};
    char header[192] = {0};
    web_server_json_escape_string(namespace_name, escaped_namespace,
                       sizeof(escaped_namespace));
    const int header_length = snprintf(
        header, sizeof(header),
        "{\"available\":true,\"kind\":\"keys\","
        "\"namespace\":\"%s\",\"items\":[",
        escaped_namespace);
    if (header_length < 0 || (size_t)header_length >= sizeof(header)) {
        nvs_release_iterator(iterator);
        nvs_close(handle);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "NVS response is too large.");
    }

    esp_err_t send_error = httpd_resp_send_chunk(request, header, header_length);
    size_t count = 0U;
    bool truncated = false;
    while (error == ESP_OK && iterator != NULL &&
           send_error == ESP_OK) {
        nvs_entry_info_t info = {0};
        error = nvs_entry_info(iterator, &info);
        if (error != ESP_OK) break;
        if (count >= WEB_SERVER_NVS_ENTRY_LIMIT) {
            truncated = true;
            break;
        }

        uint64_t size_bytes = web_nvs_scalar_size(info.type);
        if (info.type == NVS_TYPE_STR) {
            size_t required = 0U;
            if (nvs_get_str(handle, info.key, NULL, &required) == ESP_OK) {
                size_bytes = required > 0U ? required - 1U : 0U;
            }
        } else if (info.type == NVS_TYPE_BLOB) {
            size_t required = 0U;
            if (nvs_get_blob(handle, info.key, NULL, &required) == ESP_OK) {
                size_bytes = required;
            }
        }

        char escaped_name[(NVS_KEY_NAME_MAX_SIZE * 6U) + 1U] = {0};
        char item[192] = {0};
        web_server_json_escape_string(info.key, escaped_name, sizeof(escaped_name));
        const int item_length = snprintf(
            item, sizeof(item),
            "%s{\"name\":\"%s\",\"type\":\"%s\",\"size_bytes\":%llu}",
            count == 0U ? "" : ",", escaped_name, web_nvs_type_name(info.type),
            (unsigned long long)size_bytes);
        if (item_length < 0 || (size_t)item_length >= sizeof(item)) {
            send_error = ESP_FAIL;
            break;
        }
        send_error = httpd_resp_send_chunk(request, item, item_length);
        if (send_error == ESP_OK) count++;

        error = nvs_entry_next(&iterator);
        if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
    }
    nvs_release_iterator(iterator);
    nvs_close(handle);

    if (error != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not enumerate NVS keys.");
    }
    if (send_error == ESP_OK) {
        char closing[96] = {0};
        const int closing_length = snprintf(
            closing, sizeof(closing),
            "],\"count\":%u,\"truncated\":%s}",
            (unsigned)count, truncated ? "true" : "false");
        send_error = (closing_length > 0 && (size_t)closing_length < sizeof(closing))
                         ? httpd_resp_send_chunk(request, closing, closing_length)
                         : ESP_FAIL;
    }
    if (send_error == ESP_OK) send_error = httpd_resp_send_chunk(request, NULL, 0);
    return send_error;
}

static esp_err_t nvs_value_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    if (web_auth_require_admin_session(request) != ESP_OK) return ESP_OK;

    char namespace_name[NVS_NS_NAME_MAX_SIZE] = {0};
    char key[NVS_KEY_NAME_MAX_SIZE] = {0};
    if (web_nvs_query_parameter(request, "namespace",
                                namespace_name, sizeof(namespace_name)) != ESP_OK ||
        web_nvs_query_parameter(request, "key", key, sizeof(key)) != ESP_OK ||
        !web_nvs_identifier_is_safe(namespace_name, sizeof(namespace_name)) ||
        !web_nvs_identifier_is_safe(key, sizeof(key))) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "A valid namespace and key are required.");
    }

    nvs_iterator_t iterator = NULL;
    esp_err_t error = nvs_entry_find("nvs", namespace_name,
                                     NVS_TYPE_ANY, &iterator);
    if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
    nvs_type_t value_type = NVS_TYPE_ANY;
    bool found = false;
    while (error == ESP_OK && iterator != NULL) {
        nvs_entry_info_t info = {0};
        error = nvs_entry_info(iterator, &info);
        if (error != ESP_OK) break;
        if (strcmp(info.key, key) == 0) {
            value_type = info.type;
            found = true;
            break;
        }
        error = nvs_entry_next(&iterator);
        if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
    }
    nvs_release_iterator(iterator);
    if (error != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not inspect the NVS key.");
    }
    if (!found) {
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                   "The NVS key was not found.");
    }

    nvs_handle_t handle = 0;
    error = nvs_open_from_partition("nvs", namespace_name,
                                    NVS_READONLY, &handle);
    if (error != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "The NVS namespace could not be opened.");
    }

    char value[WEB_SERVER_NVS_PREVIEW_SIZE] = {0};
    uint64_t stored_size = web_nvs_scalar_size(value_type);
    char *string_value = NULL;
    size_t string_value_size = 0U;
    switch (value_type) {
    case NVS_TYPE_U8: {
        uint8_t v = 0U; error = nvs_get_u8(handle, key, &v);
        if (error == ESP_OK) (void)snprintf(value, sizeof(value), "%u", (unsigned)v);
        break;
    }
    case NVS_TYPE_I8: {
        int8_t v = 0; error = nvs_get_i8(handle, key, &v);
        if (error == ESP_OK) (void)snprintf(value, sizeof(value), "%d", (int)v);
        break;
    }
    case NVS_TYPE_U16: {
        uint16_t v = 0U; error = nvs_get_u16(handle, key, &v);
        if (error == ESP_OK) (void)snprintf(value, sizeof(value), "%u", (unsigned)v);
        break;
    }
    case NVS_TYPE_I16: {
        int16_t v = 0; error = nvs_get_i16(handle, key, &v);
        if (error == ESP_OK) (void)snprintf(value, sizeof(value), "%d", (int)v);
        break;
    }
    case NVS_TYPE_U32: {
        uint32_t v = 0U; error = nvs_get_u32(handle, key, &v);
        if (error == ESP_OK) (void)snprintf(value, sizeof(value), "%lu", (unsigned long)v);
        break;
    }
    case NVS_TYPE_I32: {
        int32_t v = 0; error = nvs_get_i32(handle, key, &v);
        if (error == ESP_OK) (void)snprintf(value, sizeof(value), "%ld", (long)v);
        break;
    }
    case NVS_TYPE_U64: {
        uint64_t v = 0U; error = nvs_get_u64(handle, key, &v);
        if (error == ESP_OK) (void)snprintf(value, sizeof(value), "%llu", (unsigned long long)v);
        break;
    }
    case NVS_TYPE_I64: {
        int64_t v = 0; error = nvs_get_i64(handle, key, &v);
        if (error == ESP_OK) (void)snprintf(value, sizeof(value), "%lld", (long long)v);
        break;
    }
    case NVS_TYPE_FLOAT: {
        float v = 0.0f; error = nvs_get_float(handle, key, &v);
        if (error == ESP_OK) (void)snprintf(value, sizeof(value), "%.7g", (double)v);
        break;
    }
    case NVS_TYPE_DOUBLE: {
        double v = 0.0; error = nvs_get_double(handle, key, &v);
        if (error == ESP_OK) (void)snprintf(value, sizeof(value), "%.12g", v);
        break;
    }
    case NVS_TYPE_STR: {
        size_t required = 0U;
        error = nvs_get_str(handle, key, NULL, &required);
        if (error == ESP_OK) {
            stored_size = required > 0U ? required - 1U : 0U;
            if (required > WEB_SERVER_NVS_STRING_LIMIT) {
                (void)snprintf(value, sizeof(value),
                               "String is %llu bytes; preview limit is %u bytes.",
                               (unsigned long long)stored_size,
                               (unsigned)WEB_SERVER_NVS_STRING_LIMIT);
            } else if (required > 0U) {
                string_value = (char *)calloc(required, sizeof(char));
                if (string_value == NULL) {
                    error = ESP_ERR_NO_MEM;
                } else {
                    string_value_size = required;
                    error = nvs_get_str(handle, key, string_value, &required);
                    if (error == ESP_OK) {
                        (void)strlcpy(value, string_value, sizeof(value));
                        if (strlen(string_value) >= sizeof(value)) {
                            const size_t used = sizeof(value) - 1U;
                            memcpy(value + used - 3U, "...", 3U);
                            value[used] = '\0';
                        }
                    }
                }
            }
        }
        break;
    }
    case NVS_TYPE_BLOB: {
        size_t required = 0U;
        error = nvs_get_blob(handle, key, NULL, &required);
        if (error == ESP_OK) {
            stored_size = required;
            (void)snprintf(value, sizeof(value),
                           "Binary blob (%llu bytes); contents are not previewed.",
                           (unsigned long long)required);
        }
        break;
    }
    default:
        error = ESP_ERR_NOT_SUPPORTED;
        (void)snprintf(value, sizeof(value), "Unsupported NVS type.");
        break;
    }

    if (string_value != NULL) {
        memset(string_value, 0, string_value_size);
        free(string_value);
    }
    nvs_close(handle);
    if (error != ESP_OK) {
        memset(value, 0, sizeof(value));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not read the NVS value.");
    }

    char escaped_namespace[(NVS_NS_NAME_MAX_SIZE * 6U) + 1U] = {0};
    char escaped_key[(NVS_KEY_NAME_MAX_SIZE * 6U) + 1U] = {0};
    const size_t escaped_value_size = (WEB_SERVER_NVS_PREVIEW_SIZE * 6U) + 1U;
    char *escaped_value = web_server_alloc_buffer(escaped_value_size);
    char response_header[384] = {0};
    if (escaped_value == NULL) {
        memset(value, 0, sizeof(value));
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Not enough memory for the NVS value response.");
    }
    web_server_json_escape_string(namespace_name, escaped_namespace, sizeof(escaped_namespace));
    web_server_json_escape_string(key, escaped_key, sizeof(escaped_key));
    web_server_json_escape_string(value, escaped_value, escaped_value_size);
    const int header_length = snprintf(
        response_header, sizeof(response_header),
        "{\"available\":true,\"namespace\":\"%s\","
        "\"key\":\"%s\",\"type\":\"%s\","
        "\"size_bytes\":%llu,\"value\":\"",
        escaped_namespace, escaped_key, web_nvs_type_name(value_type),
        (unsigned long long)stored_size);
    memset(value, 0, sizeof(value));
    if (header_length < 0 || (size_t)header_length >= sizeof(response_header)) {
        memset(escaped_value, 0, escaped_value_size);
        heap_caps_free(escaped_value);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "NVS value response header exceeded its buffer.");
    }

    web_nvs_prepare_json(request);
    error = httpd_resp_send_chunk(request, response_header, header_length);
    if (error == ESP_OK) {
        error = httpd_resp_send_chunk(request, escaped_value,
                                      (ssize_t)strlen(escaped_value));
    }
    if (error == ESP_OK) error = httpd_resp_send_chunk(request, "\"}", 2);
    memset(escaped_value, 0, escaped_value_size);
    heap_caps_free(escaped_value);
    if (error == ESP_OK) error = httpd_resp_send_chunk(request, NULL, 0);
    return error;
}


esp_err_t web_nvs_register(httpd_handle_t server)
{
    static const httpd_uri_t nvs_namespaces_uri = {
        .uri = "/api/nvs",
        .method = HTTP_GET,
        .handler = nvs_namespaces_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t nvs_keys_uri = {
        .uri = "/api/nvs/keys",
        .method = HTTP_GET,
        .handler = nvs_keys_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t nvs_value_uri = {
        .uri = "/api/nvs/value",
        .method = HTTP_GET,
        .handler = nvs_value_get_handler,
        .user_ctx = NULL,
    };

    esp_err_t error = httpd_register_uri_handler(server, &nvs_namespaces_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &nvs_keys_uri);
    if (error == ESP_OK) error = httpd_register_uri_handler(server, &nvs_value_uri);
    return error;
}
