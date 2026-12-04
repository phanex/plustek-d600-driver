/*
 * ring_stream.c — Thread-safe PSRAM ring buffer for concurrent scan + upload.
 */

#include "ring_stream.h"

#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static uint8_t *s_buf = NULL;
static size_t s_cap = 0;
static size_t s_head = 0;
static size_t s_tail = 0;
static size_t s_used = 0;
static bool s_eof = false;
static bool s_aborted = false;

static SemaphoreHandle_t s_mux = NULL;
static SemaphoreHandle_t s_data_sem = NULL;
static SemaphoreHandle_t s_space_sem = NULL;

esp_err_t ring_stream_init(size_t capacity_bytes)
{
    s_buf = heap_caps_malloc(capacity_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_buf) return ESP_ERR_NO_MEM;
    s_cap = capacity_bytes;
    s_mux = xSemaphoreCreateMutex();
    s_data_sem = xSemaphoreCreateBinary();
    s_space_sem = xSemaphoreCreateBinary();
    if (!s_mux || !s_data_sem || !s_space_sem) return ESP_ERR_NO_MEM;
    ring_stream_reset();
    return ESP_OK;
}

void ring_stream_reset(void)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_head = 0;
    s_tail = 0;
    s_used = 0;
    s_eof = false;
    s_aborted = false;
    xSemaphoreTake(s_data_sem, 0);
    xSemaphoreTake(s_space_sem, 0);
    xSemaphoreGive(s_mux);
}

esp_err_t ring_stream_write(const uint8_t *data, size_t len, uint32_t timeout_ms)
{
    size_t off = 0;
    int64_t deadline_us = esp_timer_get_time() + ((int64_t)timeout_ms * 1000);

    while (off < len) {
        xSemaphoreTake(s_mux, portMAX_DELAY);
        if (s_aborted) {
            xSemaphoreGive(s_mux);
            return ESP_ERR_INVALID_STATE;
        }
        size_t free_bytes = s_cap - s_used;
        if (free_bytes > 0) {
            size_t to_write = len - off;
            if (to_write > free_bytes) to_write = free_bytes;
            size_t first = s_cap - s_head;
            if (first > to_write) first = to_write;
            memcpy(s_buf + s_head, data + off, first);
            if (to_write > first) {
                memcpy(s_buf, data + off + first, to_write - first);
            }
            s_head = (s_head + to_write) % s_cap;
            s_used += to_write;
            off += to_write;
            xSemaphoreGive(s_mux);
            xSemaphoreGive(s_data_sem);
            continue;
        }
        xSemaphoreGive(s_mux);

        int64_t rem_ms = (deadline_us - esp_timer_get_time()) / 1000;
        if (rem_ms <= 0) return ESP_ERR_TIMEOUT;
        uint32_t wait_ms = (rem_ms > 100) ? 100 : (uint32_t)rem_ms;
        xSemaphoreTake(s_space_sem, pdMS_TO_TICKS(wait_ms));
    }
    return ESP_OK;
}

void ring_stream_finish(bool aborted)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (aborted) s_aborted = true;
    else s_eof = true;
    xSemaphoreGive(s_mux);
    xSemaphoreGive(s_data_sem);
}

void ring_stream_abort(void)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_aborted = true;
    xSemaphoreGive(s_mux);
    xSemaphoreGive(s_data_sem);
    xSemaphoreGive(s_space_sem);
}

esp_err_t ring_stream_read(uint8_t *dst, size_t max_len, size_t *out_len, uint32_t timeout_ms)
{
    if (out_len) *out_len = 0;
    int64_t deadline_us = esp_timer_get_time() + ((int64_t)timeout_ms * 1000);

    while (true) {
        xSemaphoreTake(s_mux, portMAX_DELAY);
        if (s_aborted) {
            xSemaphoreGive(s_mux);
            return ESP_ERR_INVALID_STATE;
        }
        if (s_used > 0) {
            size_t to_read = (s_used < max_len) ? s_used : max_len;
            size_t first = s_cap - s_tail;
            if (first > to_read) first = to_read;
            memcpy(dst, s_buf + s_tail, first);
            if (to_read > first) {
                memcpy(dst + first, s_buf, to_read - first);
            }
            s_tail = (s_tail + to_read) % s_cap;
            s_used -= to_read;
            if (out_len) *out_len = to_read;
            xSemaphoreGive(s_mux);
            xSemaphoreGive(s_space_sem);
            return ESP_OK;
        }
        if (s_eof) {
            xSemaphoreGive(s_mux);
            return ESP_OK; /* *out_len == 0 -> clean EOF */
        }
        xSemaphoreGive(s_mux);

        int64_t rem_ms = (deadline_us - esp_timer_get_time()) / 1000;
        if (rem_ms <= 0) return ESP_ERR_TIMEOUT;
        uint32_t wait_ms = (rem_ms > 100) ? 100 : (uint32_t)rem_ms;
        xSemaphoreTake(s_data_sem, pdMS_TO_TICKS(wait_ms));
    }
}
