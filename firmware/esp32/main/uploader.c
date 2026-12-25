/*
 * uploader.c — Core-1 chunked HTTP/HTTPS uploader with persistent keep-alive TLS client
 *              and streaming zlib (Content-Encoding: deflate) compression in PSRAM.
 */

#include "uploader.h"
#include "app_config.h"
#include "ring_stream.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "zlib.h"

static const char *TAG = "uploader";

#define UPLOAD_CHUNK_SZ 32768
#define UPLOAD_FRAME_HDR_MAX 16
#define UPLOAD_FRAME_SZ (UPLOAD_FRAME_HDR_MAX + UPLOAD_CHUNK_SZ + 2)

static SemaphoreHandle_t s_start_sem = NULL;
static SemaphoreHandle_t s_done_sem = NULL;
static SemaphoreHandle_t s_cli_mux = NULL;

static esp_http_client_handle_t s_client = NULL;
static char s_cli_url[288] = {0};
static bool s_cli_skip_verify = false;

static volatile gl843_scan_mode_t s_mode = GL843_MODE_SIMPLEX_300_COLOR;
static volatile scan_side_t s_side = SCAN_SIDE_FRONT;
static volatile scan_color_t s_color = SCAN_COLOR_RGB;
static uploader_result_t s_res = {0};
static volatile bool s_server_ok = false;
static volatile bool s_uploading = false;

static voidpf zlib_psram_alloc(voidpf opaque, uInt items, uInt size)
{
    (void)opaque;
    size_t total = (size_t)items * (size_t)size;
    void *p = heap_caps_calloc(1, total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(1, total);
}

static void zlib_psram_free(voidpf opaque, voidpf address)
{
    (void)opaque;
    free(address);
}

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

static void reset_client_locked(void)
{
    if (s_client) {
        esp_http_client_close(s_client);
        esp_http_client_cleanup(s_client);
        s_client = NULL;
    }
    s_cli_url[0] = '\0';
}

static esp_http_client_handle_t ensure_client_locked(const char *url, const app_config_t *cfg)
{
    if (s_client &&
        strcmp(s_cli_url, url) == 0 &&
        s_cli_skip_verify == cfg->tls_skip_verify) {
        return s_client;
    }
    reset_client_locked();

    esp_http_client_config_t hcfg = {0};
    hcfg.url = url;
    hcfg.method = HTTP_METHOD_GET;
    hcfg.timeout_ms = 15000;
    hcfg.buffer_size = 4096;
    hcfg.buffer_size_tx = 32768; /* Large TX buffer minimizes TLS record overhead */
    hcfg.keep_alive_enable = true;
    hcfg.keep_alive_idle = 15;
    hcfg.keep_alive_interval = 5;
    hcfg.keep_alive_count = 3;

    if (strncmp(url, "https://", 8) == 0) {
        if (cfg->tls_skip_verify) {
            hcfg.skip_cert_common_name_check = true;
        } else {
            hcfg.crt_bundle_attach = esp_crt_bundle_attach;
        }
    }

    s_client = esp_http_client_init(&hcfg);
    if (s_client) {
        snprintf(s_cli_url, sizeof(s_cli_url), "%s", url);
        s_cli_skip_verify = cfg->tls_skip_verify;
    }
    return s_client;
}

static void clear_post_headers_locked(esp_http_client_handle_t client)
{
    esp_http_client_delete_header(client, "Content-Type");
    esp_http_client_delete_header(client, "Content-Encoding");
    esp_http_client_delete_header(client, "X-D600-Side");
    esp_http_client_delete_header(client, "X-D600-Color");
    esp_http_client_delete_header(client, "X-D600-Mode");
    esp_http_client_delete_header(client, "X-D600-Mode-Id");
    esp_http_client_delete_header(client, "X-D600-Pix-Len");
    esp_http_client_delete_header(client, "X-D600-St-Len");
    esp_http_client_delete_header(client, "X-D600-Duplex");
    esp_http_client_delete_header(client, "X-D600-DPI");
}

static void apply_auth_header_locked(esp_http_client_handle_t client, const app_config_t *cfg)
{
    if (cfg->auth_header[0] != '\0' && cfg->auth_token[0] != '\0') {
        esp_http_client_set_header(client, cfg->auth_header, cfg->auth_token);
    } else if (cfg->auth_header[0] != '\0') {
        esp_http_client_delete_header(client, cfg->auth_header);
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

static esp_err_t write_http_chunk_framed(esp_http_client_handle_t client, uint8_t *frame, size_t len)
{
    /* Write header + payload + CRLF in one contiguous buffer -> 1 TLS record instead of 3 */
    char hdr[UPLOAD_FRAME_HDR_MAX];
    int hlen = snprintf(hdr, sizeof(hdr), "%zX\r\n", len);
    if (hlen <= 0 || hlen > UPLOAD_FRAME_HDR_MAX) return ESP_FAIL;
    uint8_t *start = frame + (UPLOAD_FRAME_HDR_MAX - hlen);
    memcpy(start, hdr, (size_t)hlen);
    frame[UPLOAD_FRAME_HDR_MAX + len] = '\r';
    frame[UPLOAD_FRAME_HDR_MAX + len + 1] = '\n';
    return write_all(client, (const char *)start, hlen + (int)len + 2);
}

static void drain_response_locked(esp_http_client_handle_t client)
{
    char tmp[256];
    while (esp_http_client_read(client, tmp, sizeof(tmp)) > 0) {
        /* Drain body so HTTP/1.1 keep-alive connection stays clean */
    }
}

static void run_upload(gl843_scan_mode_t mode, scan_side_t side, scan_color_t color)
{
    s_uploading = true;
    memset(&s_res, 0, sizeof(s_res));
    s_res.err = ESP_OK;

    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    uint8_t *in_buf = malloc(UPLOAD_CHUNK_SZ);
    uint8_t *frame = malloc(UPLOAD_FRAME_SZ);
    uint8_t *out_buf = frame ? (frame + UPLOAD_FRAME_HDR_MAX) : NULL;
    z_stream *zs = calloc(1, sizeof(z_stream));
    if (!cfg || !in_buf || !frame || !zs) {
        free(cfg);
        free(in_buf);
        free(frame);
        free(zs);
        s_res.err = ESP_ERR_NO_MEM;
        snprintf(s_res.msg, sizeof(s_res.msg), "Upload OOM");
        s_uploading = false;
        return;
    }
    app_config_get(cfg);

    if (cfg->upload_url[0] == '\0') {
        size_t got = 0;
        while (ring_stream_read(in_buf, UPLOAD_CHUNK_SZ, &got, 5000) == ESP_OK && got > 0) {
            s_res.bytes_sent += got;
        }
        snprintf(s_res.msg, sizeof(s_res.msg), "Saved locally (no server URL configured)");
        free(cfg);
        free(in_buf);
        free(frame);
        free(zs);
        s_uploading = false;
        return;
    }

    zs->zalloc = zlib_psram_alloc;
    zs->zfree = zlib_psram_free;
    /* windowBits=13 (8 KB sliding window -> >2 full 300 DPI RGB lines), memLevel=7, Z_BEST_SPEED */
    int zrc = deflateInit2(zs, Z_BEST_SPEED, Z_DEFLATED, 13, 7, Z_DEFAULT_STRATEGY);
    bool use_deflate = (zrc == Z_OK);
    if (!use_deflate) {
        ESP_LOGW(TAG, "deflateInit2 failed (%d) -> falling back to uncompressed stream", zrc);
    }

    const gl843_mode_profile_t *prof = gl843_get_mode_profile(mode);
    char url_buf[288];
    build_upload_url(url_buf, sizeof(url_buf), cfg->upload_url);

    xSemaphoreTake(s_cli_mux, portMAX_DELAY);

    esp_err_t err = ESP_FAIL;
    esp_http_client_handle_t client = NULL;
    for (int attempt = 0; attempt < 2; attempt++) {
        client = ensure_client_locked(url_buf, cfg);
        if (!client) break;

        esp_http_client_set_method(client, HTTP_METHOD_POST);
        esp_http_client_set_timeout_ms(client, 15000);
        esp_http_client_set_header(client, "Content-Type", "application/octet-stream");
        if (use_deflate) {
            esp_http_client_set_header(client, "Content-Encoding", "deflate");
        } else {
            esp_http_client_delete_header(client, "Content-Encoding");
        }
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
        apply_auth_header_locked(client, cfg);

        if (attempt == 0) {
            ESP_LOGI(TAG, "Opening chunked upload to %s (side=%s, color=%s, deflate=%d, warm=%d)...",
                     url_buf, app_config_side_str(side), app_config_color_str(color), use_deflate, s_server_ok);
        } else {
            ESP_LOGW(TAG, "Retrying upload on fresh connection...");
        }
        err = esp_http_client_open(client, -1);
        if (err == ESP_OK) break;
        reset_client_locked();
    }

    if (err != ESP_OK || !client) {
        s_server_ok = false;
        s_res.err = (err != ESP_OK) ? err : ESP_FAIL;
        snprintf(s_res.msg, sizeof(s_res.msg), "Connection failed: %s", esp_err_to_name(s_res.err));
        ESP_LOGE(TAG, "%s", s_res.msg);
        ring_stream_abort();
        if (use_deflate) deflateEnd(zs);
        xSemaphoreGive(s_cli_mux);
        free(cfg);
        free(in_buf);
        free(frame);
        free(zs);
        s_uploading = false;
        return;
    }

    size_t raw_bytes = 0;
    size_t wire_bytes = 0;
    size_t got = 0;
    while (true) {
        err = ring_stream_read(in_buf, UPLOAD_CHUNK_SZ, &got, 15000);
        if (err != ESP_OK) {
            s_res.err = err;
            snprintf(s_res.msg, sizeof(s_res.msg), "Stream aborted: %s", esp_err_to_name(err));
            ring_stream_abort();
            break;
        }
        if (got == 0) {
            if (raw_bytes == 0) {
                /* Do not send an empty chunked POST if scan produced 0 bytes */
                s_res.err = ESP_FAIL;
                snprintf(s_res.msg, sizeof(s_res.msg), "Empty scan aborted");
                break;
            }
            if (use_deflate) {
                zs->next_in = Z_NULL;
                zs->avail_in = 0;
                int fstatus;
                do {
                    zs->next_out = out_buf;
                    zs->avail_out = UPLOAD_CHUNK_SZ;
                    fstatus = deflate(zs, Z_FINISH);
                    size_t produced = UPLOAD_CHUNK_SZ - zs->avail_out;
                    if (produced > 0) {
                        if (write_http_chunk_framed(client, frame, produced) != ESP_OK) {
                            s_res.err = ESP_FAIL;
                            snprintf(s_res.msg, sizeof(s_res.msg), "HTTP deflate flush write failed");
                            break;
                        }
                        wire_bytes += produced;
                    }
                } while (fstatus == Z_OK && s_res.err == ESP_OK);
                if (s_res.err == ESP_OK && fstatus != Z_STREAM_END) {
                    s_res.err = ESP_FAIL;
                    snprintf(s_res.msg, sizeof(s_res.msg), "deflate finish err=%d", fstatus);
                }
            }
            if (s_res.err == ESP_OK && write_all(client, "0\r\n\r\n", 5) != ESP_OK) {
                s_res.err = ESP_FAIL;
                snprintf(s_res.msg, sizeof(s_res.msg), "HTTP EOF chunk write failed");
            }
            break;
        }

        raw_bytes += got;
        if (use_deflate) {
            zs->next_in = in_buf;
            zs->avail_in = (uInt)got;
            while (zs->avail_in > 0 && s_res.err == ESP_OK) {
                zs->next_out = out_buf;
                zs->avail_out = UPLOAD_CHUNK_SZ;
                int rc = deflate(zs, Z_NO_FLUSH);
                if (rc != Z_OK) {
                    s_res.err = ESP_FAIL;
                    snprintf(s_res.msg, sizeof(s_res.msg), "deflate err=%d", rc);
                    ring_stream_abort();
                    break;
                }
                size_t produced = UPLOAD_CHUNK_SZ - zs->avail_out;
                if (produced > 0) {
                    if (write_http_chunk_framed(client, frame, produced) != ESP_OK) {
                        s_res.err = ESP_FAIL;
                        snprintf(s_res.msg, sizeof(s_res.msg), "HTTP chunk write failed");
                        ring_stream_abort();
                        break;
                    }
                    wire_bytes += produced;
                }
            }
        } else {
            memcpy(out_buf, in_buf, got);
            if (write_http_chunk_framed(client, frame, got) != ESP_OK) {
                s_res.err = ESP_FAIL;
                snprintf(s_res.msg, sizeof(s_res.msg), "HTTP chunk write failed");
                ring_stream_abort();
                break;
            }
            wire_bytes += got;
        }
        if (s_res.err != ESP_OK) break;
    }

    if (use_deflate) deflateEnd(zs);
    s_res.bytes_sent = wire_bytes;

    if (s_res.err == ESP_OK) {
        esp_http_client_fetch_headers(client);
        s_res.http_status = esp_http_client_get_status_code(client);
        drain_response_locked(client);
        clear_post_headers_locked(client);
        if (s_res.http_status >= 200 && s_res.http_status < 300) {
            s_server_ok = true;
            if (use_deflate && raw_bytes > 0) {
                unsigned pct = (unsigned)((wire_bytes * 100ULL) / raw_bytes);
                snprintf(s_res.msg, sizeof(s_res.msg), "Sent %u KB of %u KB (%u%%, HTTP %d)",
                         (unsigned)(wire_bytes / 1024U), (unsigned)(raw_bytes / 1024U), pct, s_res.http_status);
            } else {
                snprintf(s_res.msg, sizeof(s_res.msg), "Sent %u KB (HTTP %d)",
                         (unsigned)(wire_bytes / 1024U), s_res.http_status);
            }
            ESP_LOGI(TAG, "%s", s_res.msg);
        } else {
            s_server_ok = false;
            s_res.err = ESP_FAIL;
            snprintf(s_res.msg, sizeof(s_res.msg), "Server error: HTTP %d", s_res.http_status);
            ESP_LOGE(TAG, "%s", s_res.msg);
            if (s_res.http_status == 0) {
                reset_client_locked();
            }
        }
    } else {
        s_server_ok = false;
        reset_client_locked();
        ESP_LOGE(TAG, "%s", s_res.msg);
    }

    xSemaphoreGive(s_cli_mux);
    free(cfg);
    free(in_buf);
    free(frame);
    free(zs);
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
    s_cli_mux = xSemaphoreCreateMutex();
    if (!s_start_sem || !s_done_sem || !s_cli_mux) return ESP_ERR_NO_MEM;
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

    if (xSemaphoreTake(s_cli_mux, pdMS_TO_TICKS(500)) != pdTRUE) {
        free(cfg);
        if (out_msg) snprintf(out_msg, msg_len, "Uploader busy");
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t err = ESP_FAIL;
    int code = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        esp_http_client_handle_t client = ensure_client_locked(url_buf, cfg);
        if (!client) break;

        clear_post_headers_locked(client);
        esp_http_client_set_method(client, HTTP_METHOD_GET);
        esp_http_client_set_timeout_ms(client, 8000);
        apply_auth_header_locked(client, cfg);

        err = esp_http_client_perform(client);
        if (err == ESP_OK) {
            code = esp_http_client_get_status_code(client);
            break;
        }
        reset_client_locked();
    }

    xSemaphoreGive(s_cli_mux);

    if (out_http_status) *out_http_status = code;
    if (err == ESP_OK) {
        bool ok = (code >= 200 && code < 400);
        s_server_ok = ok;
        if (out_msg) snprintf(out_msg, msg_len, ok ? "Connected (HTTP %d)" : "Rejected (HTTP %d)", code);
    } else {
        s_server_ok = false;
        if (out_msg) snprintf(out_msg, msg_len, "Failed: %s", esp_err_to_name(err));
    }

    free(cfg);
    return err;
}

bool uploader_is_server_ok(void)
{
    return s_server_ok;
}

bool uploader_is_busy(void)
{
    return s_uploading;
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
