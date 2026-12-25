#include "web_server_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_http_server.h"

/* Static browser assets embedded from the project-level website/ directory. */
extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_end");
extern const uint8_t style_css_start[] asm("_binary_style_css_start");
extern const uint8_t style_css_end[] asm("_binary_style_css_end");
extern const uint8_t app_js_start[] asm("_binary_app_js_start");
extern const uint8_t app_js_end[] asm("_binary_app_js_end");
extern const uint8_t favicon_png_start[] asm("_binary_favicon_png_start");
extern const uint8_t favicon_png_end[] asm("_binary_favicon_png_end");
extern const uint8_t fa_solid_900_woff2_start[]
    asm("_binary_fa_solid_900_woff2_start");
extern const uint8_t fa_solid_900_woff2_end[]
    asm("_binary_fa_solid_900_woff2_end");
extern const uint8_t fa_brands_400_woff2_start[]
    asm("_binary_fa_brands_400_woff2_start");
extern const uint8_t fa_brands_400_woff2_end[]
    asm("_binary_fa_brands_400_woff2_end");
extern const uint8_t qrcode_github_smooth_svg_start[]
    asm("_binary_qrcode_github_smooth_svg_start");
extern const uint8_t qrcode_github_smooth_svg_end[]
    asm("_binary_qrcode_github_smooth_svg_end");
extern const uint8_t qrcode_gdrive_smooth_svg_start[]
    asm("_binary_qrcode_gdrive_smooth_svg_start");
extern const uint8_t qrcode_gdrive_smooth_svg_end[]
    asm("_binary_qrcode_gdrive_smooth_svg_end");
extern const uint8_t github_docs_icon_svg_start[]
    asm("_binary_github_docs_icon_svg_start");
extern const uint8_t github_docs_icon_svg_end[]
    asm("_binary_github_docs_icon_svg_end");
extern const uint8_t google_drive_icon_svg_start[]
    asm("_binary_google_drive_icon_svg_start");
extern const uint8_t google_drive_icon_svg_end[]
    asm("_binary_google_drive_icon_svg_end");


static esp_err_t send_embedded_asset(httpd_req_t *request,
                                      const uint8_t *start,
                                      const uint8_t *end,
                                      const char *content_type,
                                      const char *cache_control,
                                      bool strip_trailing_nul)
{
    if (start == NULL || end == NULL || end < start) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Static asset is unavailable.");
    }

    /*
     * ESP-IDF EMBED_TXTFILES appends a NUL terminator before the *_end
     * symbol. Strip it from text assets only. Binary assets such as WOFF2
     * fonts may legitimately end in 0x00 and must be sent byte-for-byte.
     */
    size_t asset_length = (size_t)(end - start);
    if (strip_trailing_nul && asset_length > 0U &&
        start[asset_length - 1U] == '\0') {
        asset_length--;
    }

    httpd_resp_set_type(request, content_type);
    httpd_resp_set_hdr(request, "Cache-Control", cache_control);
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(request, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(request, "Content-Security-Policy",
                       "default-src 'self'; style-src 'self'; script-src 'self'; "
                       "img-src 'self' data:; connect-src 'self'; object-src 'none'; "
                       "base-uri 'self'; form-action 'self'; frame-ancestors 'none'");
    return httpd_resp_send(request, (const char *)start,
                           (ssize_t)asset_length);
}

static esp_err_t index_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return send_embedded_asset(request, index_html_start, index_html_end,
                               "text/html; charset=utf-8", "no-cache", true);
}

static esp_err_t stylesheet_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return send_embedded_asset(request, style_css_start, style_css_end,
                               "text/css; charset=utf-8", "no-cache", true);
}

static esp_err_t javascript_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return send_embedded_asset(request, app_js_start, app_js_end,
                               "application/javascript; charset=utf-8",
                               "no-cache", true);
}

static esp_err_t favicon_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return send_embedded_asset(request,
                               favicon_png_start, favicon_png_end,
                               "image/png", "public, max-age=86400", false);
}

static esp_err_t fontawesome_solid_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return send_embedded_asset(request,
                               fa_solid_900_woff2_start,
                               fa_solid_900_woff2_end,
                               "font/woff2",
                               "public, max-age=31536000, immutable", false);
}

static esp_err_t fontawesome_brands_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return send_embedded_asset(request,
                               fa_brands_400_woff2_start,
                               fa_brands_400_woff2_end,
                               "font/woff2",
                               "public, max-age=31536000, immutable", false);
}

static esp_err_t qrcode_github_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return send_embedded_asset(request, qrcode_github_smooth_svg_start,
                               qrcode_github_smooth_svg_end, "image/svg+xml",
                               "no-cache", true);
}

static esp_err_t qrcode_gdrive_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return send_embedded_asset(request, qrcode_gdrive_smooth_svg_start,
                               qrcode_gdrive_smooth_svg_end, "image/svg+xml",
                               "no-cache", true);
}

static esp_err_t github_docs_icon_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return send_embedded_asset(request, github_docs_icon_svg_start,
                               github_docs_icon_svg_end, "image/svg+xml",
                               "public, max-age=86400", true);
}

static esp_err_t google_drive_icon_get_handler(httpd_req_t *request)
{
    web_server_track_http_client(request);
    return send_embedded_asset(request, google_drive_icon_svg_start,
                               google_drive_icon_svg_end, "image/svg+xml",
                               "public, max-age=86400", true);
}

esp_err_t web_assets_register(httpd_handle_t server)
{
    static const httpd_uri_t index_uri = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = index_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t stylesheet_uri = {
        .uri = "/css/style.css",
        .method = HTTP_GET,
        .handler = stylesheet_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t javascript_uri = {
        .uri = "/js/app.js",
        .method = HTTP_GET,
        .handler = javascript_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t favicon_uri = {
        .uri = "/favicon.png",
        .method = HTTP_GET,
        .handler = favicon_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t fontawesome_solid_uri = {
        .uri = "/webfonts/fa-solid-900-v2.woff2",
        .method = HTTP_GET,
        .handler = fontawesome_solid_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t fontawesome_brands_uri = {
        .uri = "/webfonts/fa-brands-400.woff2",
        .method = HTTP_GET,
        .handler = fontawesome_brands_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t qrcode_github_uri = {
        .uri = "/assets/qrcode-github-smooth.svg",
        .method = HTTP_GET,
        .handler = qrcode_github_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t qrcode_gdrive_uri = {
        .uri = "/assets/qrcode-gdrive-smooth.svg",
        .method = HTTP_GET,
        .handler = qrcode_gdrive_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t github_docs_icon_uri = {
        .uri = "/assets/github-docs-icon.svg",
        .method = HTTP_GET,
        .handler = github_docs_icon_get_handler,
        .user_ctx = NULL,
    };
    static const httpd_uri_t google_drive_icon_uri = {
        .uri = "/assets/google-drive-icon.svg",
        .method = HTTP_GET,
        .handler = google_drive_icon_get_handler,
        .user_ctx = NULL,
    };

    esp_err_t error = ESP_OK;
    error = httpd_register_uri_handler(server, &index_uri);
    if (error != ESP_OK) return error;
    error = httpd_register_uri_handler(server, &stylesheet_uri);
    if (error != ESP_OK) return error;
    error = httpd_register_uri_handler(server, &javascript_uri);
    if (error != ESP_OK) return error;
    error = httpd_register_uri_handler(server, &favicon_uri);
    if (error != ESP_OK) return error;
    error = httpd_register_uri_handler(server, &fontawesome_solid_uri);
    if (error != ESP_OK) return error;
    error = httpd_register_uri_handler(server, &fontawesome_brands_uri);
    if (error != ESP_OK) return error;
    error = httpd_register_uri_handler(server, &qrcode_github_uri);
    if (error != ESP_OK) return error;
    error = httpd_register_uri_handler(server, &qrcode_gdrive_uri);
    if (error != ESP_OK) return error;
    error = httpd_register_uri_handler(server, &github_docs_icon_uri);
    if (error != ESP_OK) return error;
    error = httpd_register_uri_handler(server, &google_drive_icon_uri);
    if (error != ESP_OK) return error;
    return ESP_OK;
}
