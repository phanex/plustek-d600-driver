/*
 * ring_stream.h — Thread-safe PSRAM ring buffer for producer (USB Host) -> consumer (HTTPS Uploader).
 */

#ifndef RING_STREAM_H
#define RING_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t ring_stream_init(size_t capacity_bytes);

/**
 * Reset ring state before starting a new scan stream.
 */
void ring_stream_reset(void);

/**
 * Write bytes from producer (blocks if ring is full, throttling GL843 naturally).
 * Returns ESP_ERR_INVALID_STATE if aborted by consumer/stop.
 */
esp_err_t ring_stream_write(const uint8_t *data, size_t len, uint32_t timeout_ms);

/**
 * Signal end-of-stream (eof=true) or producer abort (aborted=true).
 */
void ring_stream_finish(bool aborted);

/**
 * Signal consumer abort (e.g. HTTP upload failed, unblocks producer).
 */
void ring_stream_abort(void);

/**
 * Read up to max_len bytes for consumer.
 * Returns ESP_OK with *out_len > 0, or *out_len == 0 when EOF reached cleanly,
 * or ESP_ERR_INVALID_STATE if aborted, or ESP_ERR_TIMEOUT on read timeout.
 */
esp_err_t ring_stream_read(uint8_t *dst, size_t max_len, size_t *out_len, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* RING_STREAM_H */
