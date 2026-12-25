/*
 * uploader.c — Core-1 chunked HTTP/HTTPS uploader using esp_http_client + mbedTLS.
 */

#include "uploader.h"
#include "app_config.h"
#include "ring_stream.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "uploader";

#define UPLOAD_CHUNK_SZ 16384

static SemaphoreHandle_t s_start_sem = NULL;
static SemaphoreHandle_t s_done_sem = NULL;
static volatile gl843_scan_mode_t s_mode = GL843_MODE_SIMPLEX_300_COLOR;
static volatile scan_side_t s_side = SCAN_SIDE_FRONT;
static volatile scan_color_t s_color = SCAN_COLOR_RGB;
static uploader_result_t s_res = {0};
static volatile bool s_server_ok = false;
static volatile bool s_uploading = false;

static void build_upload_url(char *dst, size_t dst_sz, const char *raw)
{
    const char *scheme = strstr(raw, "://");
    const char *path = scheme ? strchr(scheme + 3, '/') : NULL;
    if (!path || path[1] == '\0') {
        size_t base_len = path ? (size_t)(path - raw) : strlen(raw);
        snprintf(dst, dst_sz, "%.*s/upload", (int)base_len, raw);
    } else {
        snprintf(dst, dst_sz, "%s", raw);
    }
}

static void configure_http_client(esp_http_client_config_t *hcfg, const char *url,
                                  const app_config_t *cfg, esp_http_client_method_t method)
{
    memset(hcfg, 0, sizeof(*hcfg));
    hcfg->url = url;
    hcfg->method = method;
    hcfg->timeout_ms = 15000;
    hcfg->buffer_size = 4096;
    hcfg->buffer_size_tx = 4096;
    hcfg->keep_alive_enable = true;
    hcfg->keep_alive_idle = 15;
    hcfg->keep_alive_interval = 5;
    hcfg->keep_alive_count = 3;

    if (strncmp(url, "https://", 8) == 0) {
        if (cfg->tls_skip_verify) {
            hcfg->skip_cert_common_name_check = true;
        } else {
            hcfg->crt_bundle_attach = esp_crt_bundle_attach;
        }
    }
}

static esp_err_t write_all(esp_http_client_handle_t client, const char *data, int len)
{
    int off = 0;
    while (off < len) {
        int w = esp_http_client_write(client, data + off, len - off);
        if (w <= 0) return ESP_FAIL;
        off += w;
    }
    return ESP_OK;
}

static esp_err_t write_http_chunk(esp_http_client_handle_t client, const uint8_t *data, size_t len)
{
    char hdr[16];
    int hlen = snprintf(hdr, sizeof(hdr), "%zX\r\n", len);
    if (write_all(client, hdr, hlen) != ESP_OK) return ESP_FAIL;
    if (len > 0) {
        if (write_all(client, (const char *)data, (int)len) != ESP_OK) return ESP_FAIL;
    }
    if (write_all(client, "\r\n", 2) != ESP_OK) return ESP_FAIL;
    return ESP_OK;
}

static void run_upload(gl843_scan_mode_t mode, scan_side_t side, scan_color_t color)
{
    s_uploading = true;
    memset(&s_res, 0, sizeof(s_res));
    s_res.err = ESP_OK;

    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    uint8_t *chunk = malloc(UPLOAD_CHUNK_SZ);
    if (!cfg || !chunk) {
        free(cfg);
        free(chunk);
        s_res.err = ESP_ERR_NO_MEM;
        snprintf(s_res.msg, sizeof(s_res.msg), "Upload OOM");
        return;
    }
    app_config_get(cfg);

    if (cfg->upload_url[0] == '\0') {
        size_t got = 0;
        while (ring_stream_read(chunk, UPLOAD_CHUNK_SZ, &got, 5000) == ESP_OK && got > 0) {
            s_res.bytes_sent += got;
        }
        snprintf(s_res.msg, sizeof(s_res.msg), "Saved locally (no server URL configured)");
        free(cfg);
        free(chunk);
        return;
    }

    const gl843_mode_profile_t *prof = gl843_get_mode_profile(mode);
    char url_buf[288];
    build_upload_url(url_buf, sizeof(url_buf), cfg->upload_url);
    esp_http_client_config_t hcfg;
    configure_http_client(&hcfg, url_buf, cfg, HTTP_METHOD_POST);

    esp_http_client_handle_t client = esp_http_client_init(&hcfg);
    if (!client) {
        s_res.err = ESP_FAIL;
        snprintf(s_res.msg, sizeof(s_res.msg), "HTTP client init failed");
        free(cfg);
        free(chunk);
        return;
    }

    esp_http_client_set_header(client, "Content-Type", "application/octet-stream");
    esp_http_client_set_header(client, "X-D600-Side", app_config_side_str(side));
    esp_http_client_set_header(client, "X-D600-Color", app_config_color_str(color));
    if (prof) {
        char num[16];
        esp_http_client_set_header(client, "X-D600-Mode", prof->name);
        snprintf(num, sizeof(num), "%d", (int)mode);
        esp_http_client_set_header(client, "X-D600-Mode-Id", num);
        snprintf(num, sizeof(num), "%" PRIu32, prof->pix_len);
        esp_http_client_set_header(client, "X-D600-Pix-Len", num);
        snprintf(num, sizeof(num), "%u", prof->st_len);
        esp_http_client_set_header(client, "X-D600-St-Len", num);
        esp_http_client_set_header(client, "X-D600-Duplex", prof->is_duplex ? "1" : "0");
        esp_http_client_set_header(client, "X-D600-DPI", prof->is_600dpi ? "600" : "300");
    }
    if (cfg->auth_header[0] != '\0' && cfg->auth_token[0] != '\0') {
        esp_http_client_set_header(client, cfg->auth_header, cfg->auth_token);
    }

    ESP_LOGI(TAG, "Opening chunked upload to %s (side=%s, color=%s)...",
             url_buf, app_config_side_str(side), app_config_color_str(color));
    esp_err_t err = esp_http_client_open(client, -1);
    if (err != ESP_OK) {
        s_server_ok = false;
        s_res.err = err;
        snprintf(s_res.msg, sizeof(s_res.msg), "Connection failed: %s", esp_err_to_name(err));
        ESP_LOGE(TAG, "%s", s_res.msg);
        ring_stream_abort();
        esp_http_client_cleanup(client);
        free(cfg);
        free(chunk);
        s_uploading = false;
        return;
    }

    size_t got = 0;
    while (true) {
        err = ring_stream_read(chunk, UPLOAD_CHUNK_SZ, &got, 15000);
        if (err != ESP_OK) {
            s_res.err = err;
            snprintf(s_res.msg, sizeof(s_res.msg), "Stream aborted: %s", esp_err_to_name(err));
            ring_stream_abort();
            break;
        }
        if (got == 0) {
            if (write_all(client, "0\r\n\r\n", 5) != ESP_OK) {
                s_res.err = ESP_FAIL;
                snprintf(s_res.msg, sizeof(s_res.msg), "HTTP EOF chunk write failed");
            }
            break;
        }
        if (write_http_chunk(client, chunk, got) != ESP_OK) {
            s_res.err = ESP_FAIL;
            snprintf(s_res.msg, sizeof(s_res.msg), "HTTP chunk write failed");
            ring_stream_abort();
            break;
        }
        s_res.bytes_sent += got;
    }

    if (s_res.err == ESP_OK) {
        esp_http_client_fetch_headers(client);
        s_res.http_status = esp_http_client_get_status_code(client);
        if (s_res.http_status >= 200 && s_res.http_status < 300) {
            s_server_ok = true;
            snprintf(s_res.msg, sizeof(s_res.msg), "Sent %u KB (HTTP %d)",
                     (unsigned)(s_res.bytes_sent / 1024U), s_res.http_status);
            ESP_LOGI(TAG, "%s", s_res.msg);
        } else {
            s_server_ok = (s_res.http_status > 0 && s_res.http_status < 500);
            s_res.err = ESP_FAIL;
            snprintf(s_res.msg, sizeof(s_res.msg), "Server error: HTTP %d", s_res.http_status);
            ESP_LOGE(TAG, "%s", s_res.msg);
        }
    } else {
        s_server_ok = false;
        ESP_LOGE(TAG, "%s", s_res.msg);
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    free(cfg);
    free(chunk);
    s_uploading = false;
}

static void uploader_task(void *arg)
{
    (void)arg;
    while (true) {
        xSemaphoreTake(s_start_sem, portMAX_DELAY);
        run_upload(s_mode, s_side, s_color);
        xSemaphoreGive(s_done_sem);
    }
}

esp_err_t uploader_init(void)
{
    s_start_sem = xSemaphoreCreateBinary();
    s_done_sem = xSemaphoreCreateBinary();
    if (!s_start_sem || !s_done_sem) return ESP_ERR_NO_MEM;
    xTaskCreatePinnedToCore(uploader_task, "uploader", 8192, NULL, 4, NULL, 1);
    return ESP_OK;
}

esp_err_t uploader_start(gl843_scan_mode_t mode, scan_side_t side, scan_color_t color)
{
    xSemaphoreTake(s_done_sem, 0);
    s_mode = mode;
    s_side = side;
    s_color = color;
    xSemaphoreGive(s_start_sem);
    return ESP_OK;
}

esp_err_t uploader_wait_done(uint32_t timeout_ms, uploader_result_t *out_res)
{
    if (xSemaphoreTake(s_done_sem, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (out_res) *out_res = s_res;
    return s_res.err;
}

esp_err_t uploader_test_connection(int *out_http_status, char *out_msg, size_t msg_len)
{
    if (out_http_status) *out_http_status = 0;
    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    if (!cfg) {
        if (out_msg) snprintf(out_msg, msg_len, "Out of memory");
        return ESP_ERR_NO_MEM;
    }
    app_config_get(cfg);

    if (cfg->upload_url[0] == '\0') {
        free(cfg);
        if (out_msg) snprintf(out_msg, msg_len, "No server URL configured");
        return ESP_ERR_INVALID_ARG;
    }

    char url_buf[288];
    build_upload_url(url_buf, sizeof(url_buf), cfg->upload_url);
    esp_http_client_config_t hcfg;
    configure_http_client(&hcfg, url_buf, cfg, HTTP_METHOD_GET);
    hcfg.timeout_ms = 8000;

    esp_http_client_handle_t client = esp_http_client_init(&hcfg);
    if (!client) {
        free(cfg);
        if (out_msg) snprintf(out_msg, msg_len, "Invalid URL or HTTP init failed");
        return ESP_FAIL;
    }
    if (cfg->auth_header[0] != '\0' && cfg->auth_token[0] != '\0') {
        esp_http_client_set_header(client, cfg->auth_header, cfg->auth_token);
    }

    esp_err_t err = esp_http_client_perform(client);
    int code = (err == ESP_OK) ? esp_http_client_get_status_code(client) : 0;
    if (out_http_status) *out_http_status = code;

    if (err == ESP_OK) {
        bool ok = (code >= 200 && code < 400);
        s_server_ok = ok;
        if (out_msg) snprintf(out_msg, msg_len, ok ? "Connected (HTTP %d)" : "Rejected (HTTP %d)", code);
    } else {
        s_server_ok = false;
        if (out_msg) snprintf(out_msg, msg_len, "Failed: %s", esp_err_to_name(err));
    }

    esp_http_client_cleanup(client);
    free(cfg);
    return err;
}

bool uploader_is_server_ok(void)
{
    return s_server_ok;
}

void uploader_probe_health(void)
{
    if (s_uploading) return;
    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    if (!cfg) return;
    app_config_get(cfg);
    bool has_url = (cfg->upload_url[0] != '\0');
    free(cfg);

    if (!has_url) {
        s_server_ok = true;
        return;
    }
    int code = 0;
    uploader_test_connection(&code, NULL, 0);
}
