/*
 * uploader.h — Core-1 chunked HTTP/HTTPS scan stream uploader & connection tester.
 */

#ifndef UPLOADER_H
#define UPLOADER_H

#include <stddef.h>
#include <stdint.h>
#include "app_config.h"
#include "esp_err.h"
#include "gl843_sequences.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    esp_err_t err;
    int       http_status;
    size_t    bytes_sent;
    char      msg[96];
} uploader_result_t;

esp_err_t uploader_init(void);

/**
 * Start asynchronous HTTP/HTTPS chunked POST streaming from ring_stream.
 */
esp_err_t uploader_start(gl843_scan_mode_t mode, scan_side_t side, scan_color_t color);

/**
 * Wait for the active upload task to finish consuming the stream.
 */
esp_err_t uploader_wait_done(uint32_t timeout_ms, uploader_result_t *out_res);

/**
 * Test connectivity, TLS verification, and auth headers against configured upload_url (GET).
 */
esp_err_t uploader_test_connection(int *out_http_status, char *out_msg, size_t msg_len);

/**
 * Returns true while an upload task is actively streaming to the server.
 */
bool uploader_is_busy(void);

/**
 * Return cached server reachability (updated by uploads and periodic health probes).
 */
bool uploader_is_server_ok(void);
void uploader_probe_health(void);

#ifdef __cplusplus
}
#endif

#endif /* UPLOADER_H */
