/*
 * main.c — Plustek MobileOffice D600 Standalone ESP32-S3 Appliance Firmware
 * Dual-core USB Host + PSRAM Ring Buffer + Chunked HTTP/HTTPS Uploader + Web UI & OTA.
 */

#include <fcntl.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "app_config.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gl843_driver.h"
#include "ring_stream.h"
#include "scanner_app.h"
#include "sdkconfig.h"
#include "status_led.h"
#include "uploader.h"
#include "web_server.h"
#include "wifi_mgr.h"

static const char *TAG = "d600_main";

#define RING_CAP_BYTES      (6U * 1024U * 1024U)
#define LOG_RING_CAP        32768U

static char *s_log_ring = NULL;
static size_t s_log_head = 0;
static size_t s_log_len = 0;
static portMUX_TYPE s_log_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_orig_vprintf = NULL;

static int log_ring_vprintf(const char *fmt, va_list ap)
{
    if (s_log_ring) {
        char tmp[320];
        va_list ap_copy;
        va_copy(ap_copy, ap);
        int n = vsnprintf(tmp, sizeof(tmp), fmt, ap_copy);
        va_end(ap_copy);
        if (n > 0) {
            size_t len = (size_t)n;
            if (len >= sizeof(tmp)) len = sizeof(tmp) - 1;
            portENTER_CRITICAL(&s_log_mux);
            for (size_t i = 0; i < len; i++) {
                s_log_ring[s_log_head] = tmp[i];
                s_log_head = (s_log_head + 1U) % LOG_RING_CAP;
                if (s_log_len < LOG_RING_CAP) s_log_len++;
            }
            portEXIT_CRITICAL(&s_log_mux);
        }
    }
    return s_orig_vprintf ? s_orig_vprintf(fmt, ap) : vprintf(fmt, ap);
}

size_t scanner_app_copy_logs(char *dst, size_t max_len)
{
    if (!dst || !s_log_ring || max_len == 0) return 0;
    portENTER_CRITICAL(&s_log_mux);
    size_t n = s_log_len;
    if (n >= max_len) n = max_len - 1U;
    size_t start = (s_log_head + LOG_RING_CAP - n) % LOG_RING_CAP;
    for (size_t i = 0; i < n; i++) {
        dst[i] = s_log_ring[(start + i) % LOG_RING_CAP];
    }
    dst[n] = '\0';
    portEXIT_CRITICAL(&s_log_mux);
    return n;
}

typedef enum {
    CMD_SCAN = 1,
    CMD_BITE,
    CMD_EJECT,
    CMD_STOP,
    CMD_DBG_CTRL,
    CMD_DBG_PRE_SCAN_REGS,
} app_cmd_type_t;

typedef struct {
    app_cmd_type_t    type;
    gl843_scan_mode_t mode;
    scan_side_t       side;
    scan_color_t      color;
    uint32_t          max_blocks;
    bool              do_eject;
    bool              passthrough;
    bool              do_upload;
    bool              do_stream;
    uint32_t          eject_steps;
    uint8_t           dbg_regs[16];
    uint8_t           dbg_reg_pairs;
    bool              dbg_reg_dump;
    uint32_t          dbg_pause_ms;
    uint32_t          dbg_bulk_drain;
    bool              dbg_stop_watch;
} app_cmd_t;

static QueueHandle_t s_cmd_queue = NULL;
static SemaphoreHandle_t s_st_mux = NULL;
static scanner_app_status_t s_st = {0};

static uint8_t s_pre_scan_regs[16] = {0};
static uint8_t s_pre_scan_reg_pairs = 0;

static volatile bool s_stop_requested = false;
static volatile bool s_active_upload = false;
static volatile bool s_active_stream = false;
static volatile int64_t s_last_activity_us = 0;
static volatile bool s_admin_ondemand = false;
static volatile bool s_probe_now = false;

static void touch_activity(void)
{
    s_last_activity_us = esp_timer_get_time();
}

const char *scanner_state_name(scanner_state_t st)
{
    switch (st) {
        case SCANNER_STATE_DISCONNECTED:  return "DISCONNECTED";
        case SCANNER_STATE_IDLE_EMPTY:    return "IDLE_EMPTY";
        case SCANNER_STATE_BITING:        return "BITING";
        case SCANNER_STATE_PAPER_CLAMPED: return "PAPER_CLAMPED";
        case SCANNER_STATE_SCANNING:      return "SCANNING";
        case SCANNER_STATE_UPLOADING:     return "UPLOADING";
        case SCANNER_STATE_EJECTING:      return "EJECTING";
        case SCANNER_STATE_ERROR:         return "ERROR";
        default:                          return "UNKNOWN";
    }
}

static void set_state_detail(scanner_state_t st, const char *fmt, ...)
{
    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    s_st.state = st;
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(s_st.detail, sizeof(s_st.detail), fmt, ap);
        va_end(ap);
    } else {
        s_st.detail[0] = '\0';
    }
    xSemaphoreGive(s_st_mux);
}

static void set_ready_state(bool paper_present)
{
    set_state_detail(paper_present ? SCANNER_STATE_PAPER_CLAMPED : SCANNER_STATE_IDLE_EMPTY, "");
}

void scanner_app_get_status(scanner_app_status_t *out)
{
    if (!out || !s_st_mux) return;
    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    *out = s_st;
    xSemaphoreGive(s_st_mux);
}

esp_err_t scanner_app_cmd_scan_stream(scan_side_t side, uint16_t dpi, scan_color_t color,
                                      uint32_t max_blocks, bool do_eject, bool passthrough,
                                      gl843_scan_mode_t *out_hw_mode)
{
    gl843_scan_mode_t hw_mode = app_config_resolve_hw_mode(side, dpi, color);
    if (out_hw_mode) *out_hw_mode = hw_mode;

    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    scanner_state_t st = s_st.state;
    if (st == SCANNER_STATE_DISCONNECTED || st == SCANNER_STATE_SCANNING ||
        st == SCANNER_STATE_UPLOADING || st == SCANNER_STATE_BITING || st == SCANNER_STATE_EJECTING) {
        xSemaphoreGive(s_st_mux);
        return ESP_ERR_INVALID_STATE;
    }
    ring_stream_reset();
    s_stop_requested = false;
    s_active_stream = true;
    app_cmd_t cmd = {
        .type = CMD_SCAN,
        .mode = hw_mode,
        .side = side,
        .color = color,
        .max_blocks = max_blocks ? max_blocks : 3200U,
        .do_eject = do_eject,
        .passthrough = passthrough,
        .do_upload = false,
        .do_stream = true,
    };
    if (xQueueSend(s_cmd_queue, &cmd, 0) != pdTRUE) {
        s_active_stream = false;
        xSemaphoreGive(s_st_mux);
        return ESP_ERR_TIMEOUT;
    }
    s_st.state = SCANNER_STATE_SCANNING;
    xSemaphoreGive(s_st_mux);
    return ESP_OK;
}

esp_err_t scanner_app_cmd_scan_profile(scan_side_t side, uint16_t dpi, scan_color_t color,
                                       uint32_t max_blocks, bool do_eject, bool passthrough,
                                       bool do_upload)
{
    gl843_scan_mode_t hw_mode = app_config_resolve_hw_mode(side, dpi, color);
    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    scanner_state_t st = s_st.state;
    if (st == SCANNER_STATE_DISCONNECTED || st == SCANNER_STATE_SCANNING ||
        st == SCANNER_STATE_UPLOADING || st == SCANNER_STATE_BITING || st == SCANNER_STATE_EJECTING) {
        xSemaphoreGive(s_st_mux);
        return ESP_ERR_INVALID_STATE;
    }
    app_cmd_t cmd = {
        .type = CMD_SCAN,
        .mode = hw_mode,
        .side = side,
        .color = color,
        .max_blocks = max_blocks ? max_blocks : 3200U,
        .do_eject = do_eject,
        .passthrough = true,
        .do_upload = do_upload,
    };
    if (xQueueSend(s_cmd_queue, &cmd, 0) != pdTRUE) {
        xSemaphoreGive(s_st_mux);
        return ESP_ERR_TIMEOUT;
    }
    s_st.state = SCANNER_STATE_SCANNING;
    xSemaphoreGive(s_st_mux);
    return ESP_OK;
}

esp_err_t scanner_app_cmd_scan(gl843_scan_mode_t mode, uint32_t max_blocks, bool do_eject,
                               bool passthrough, bool do_upload)
{
    const gl843_mode_profile_t *prof = gl843_get_mode_profile(mode);
    scan_side_t side = (prof && prof->is_duplex) ? SCAN_SIDE_DUPLEX : SCAN_SIDE_FRONT;
    bool is_gray = (mode == GL843_MODE_SIMPLEX_300_GRAY ||
                    mode == GL843_MODE_DUPLEX_300_GRAY ||
                    mode == GL843_MODE_DUPLEX_600_GRAY);
    scan_color_t color = is_gray ? SCAN_COLOR_GRAY : SCAN_COLOR_RGB;

    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    scanner_state_t st = s_st.state;
    if (st == SCANNER_STATE_DISCONNECTED || st == SCANNER_STATE_SCANNING ||
        st == SCANNER_STATE_UPLOADING || st == SCANNER_STATE_BITING || st == SCANNER_STATE_EJECTING) {
        xSemaphoreGive(s_st_mux);
        return ESP_ERR_INVALID_STATE;
    }
    app_cmd_t cmd = {
        .type = CMD_SCAN,
        .mode = mode,
        .side = side,
        .color = color,
        .max_blocks = max_blocks ? max_blocks : 3200U,
        .do_eject = do_eject,
        .passthrough = true,
        .do_upload = do_upload,
    };
    if (xQueueSend(s_cmd_queue, &cmd, 0) != pdTRUE) {
        xSemaphoreGive(s_st_mux);
        return ESP_ERR_TIMEOUT;
    }
    s_st.state = SCANNER_STATE_SCANNING;
    xSemaphoreGive(s_st_mux);
    return ESP_OK;
}

esp_err_t scanner_app_cmd_bite(void)
{
    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    scanner_state_t st = s_st.state;
    if (st == SCANNER_STATE_DISCONNECTED || st == SCANNER_STATE_SCANNING ||
        st == SCANNER_STATE_UPLOADING || st == SCANNER_STATE_BITING || st == SCANNER_STATE_EJECTING) {
        xSemaphoreGive(s_st_mux);
        return ESP_ERR_INVALID_STATE;
    }
    app_cmd_t cmd = { .type = CMD_BITE };
    if (xQueueSend(s_cmd_queue, &cmd, 0) != pdTRUE) {
        xSemaphoreGive(s_st_mux);
        return ESP_ERR_TIMEOUT;
    }
    s_st.state = SCANNER_STATE_BITING;
    xSemaphoreGive(s_st_mux);
    return ESP_OK;
}

esp_err_t scanner_app_cmd_eject(uint32_t reverse_steps, bool passthrough)
{
    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    scanner_state_t st = s_st.state;
    if (st == SCANNER_STATE_DISCONNECTED || st == SCANNER_STATE_SCANNING ||
        st == SCANNER_STATE_UPLOADING || st == SCANNER_STATE_BITING || st == SCANNER_STATE_EJECTING) {
        xSemaphoreGive(s_st_mux);
        return ESP_ERR_INVALID_STATE;
    }
    app_cmd_t cmd = { .type = CMD_EJECT, .eject_steps = reverse_steps, .passthrough = passthrough };
    if (xQueueSend(s_cmd_queue, &cmd, 0) != pdTRUE) {
        xSemaphoreGive(s_st_mux);
        return ESP_ERR_TIMEOUT;
    }
    s_st.state = SCANNER_STATE_EJECTING;
    xSemaphoreGive(s_st_mux);
    return ESP_OK;
}

esp_err_t scanner_app_cmd_stop(void)
{
    s_stop_requested = true;
    ring_stream_abort();
    app_cmd_t cmd = { .type = CMD_STOP };
    xQueueSend(s_cmd_queue, &cmd, 0);
    return ESP_OK;
}

esp_err_t scanner_app_cmd_dbg(const uint8_t *reg_pairs_data, uint8_t reg_pairs,
                              bool reg_dump, uint32_t pause_poll_ms,
                              uint32_t bulk_drain, bool stop_watch)
{
    app_cmd_t cmd = {
        .type = CMD_DBG_CTRL,
        .dbg_reg_pairs = (reg_pairs > 8U) ? 8U : reg_pairs,
        .dbg_reg_dump = reg_dump,
        .dbg_pause_ms = (pause_poll_ms > 20000U) ? 20000U : pause_poll_ms,
        .dbg_bulk_drain = (bulk_drain > 65536U) ? 65536U : bulk_drain,
        .dbg_stop_watch = stop_watch,
    };
    if (reg_pairs_data && cmd.dbg_reg_pairs > 0) {
        memcpy(cmd.dbg_regs, reg_pairs_data, cmd.dbg_reg_pairs * 2U);
    }
    return (xQueueSend(s_cmd_queue, &cmd, 0) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t scanner_app_cmd_dbg_pre_scan(const uint8_t *reg_pairs_data, uint8_t reg_pairs)
{
    app_cmd_t cmd = {
        .type = CMD_DBG_PRE_SCAN_REGS,
        .dbg_reg_pairs = (reg_pairs > 8U) ? 8U : reg_pairs,
    };
    if (reg_pairs_data && cmd.dbg_reg_pairs > 0) {
        memcpy(cmd.dbg_regs, reg_pairs_data, cmd.dbg_reg_pairs * 2U);
    }
    return (xQueueSend(s_cmd_queue, &cmd, 0) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

static bool on_scan_block(uint32_t block_idx, const uint8_t *pix_data, size_t pix_len,
                          const uint8_t *st_data, size_t st_len, void *user_ctx)
{
    (void)block_idx;
    size_t *total_bytes = (size_t *)user_ctx;
    if (s_stop_requested) return false;

    size_t total = pix_len + st_len;
    if (total_bytes) *total_bytes += total;

    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    s_st.cur_blocks = block_idx;
    s_st.cur_bytes = total_bytes ? *total_bytes : 0;
    snprintf(s_st.detail, sizeof(s_st.detail), "Block %" PRIu32 " · %u KB",
             block_idx, (unsigned)(s_st.cur_bytes / 1024U));
    xSemaphoreGive(s_st_mux);

    if (s_active_upload || s_active_stream) {
        if (ring_stream_write(pix_data, pix_len, 15000) != ESP_OK) return false;
        if (ring_stream_write(st_data, st_len, 15000) != ESP_OK) return false;
    }
    return !s_stop_requested;
}

static void execute_scan_job(gl843_scan_mode_t mode, scan_side_t side, scan_color_t color,
                             uint32_t max_blocks, bool do_eject, bool passthrough,
                             bool do_upload, bool do_stream)
{
    const gl843_mode_profile_t *prof = gl843_get_mode_profile(mode);
    if (!prof) return;

    s_stop_requested = false;
    s_active_upload = do_upload;
    s_active_stream = do_stream;
    if (!do_stream) {
        ring_stream_reset();
    }

    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    s_st.cur_blocks = 0;
    s_st.cur_bytes = 0;
    s_st.state = SCANNER_STATE_SCANNING;
    snprintf(s_st.detail, sizeof(s_st.detail), "Calibrating %s", prof->name);
    xSemaphoreGive(s_st_mux);

    int64_t t0 = esp_timer_get_time();
    if (do_upload) {
        uploader_start(mode, side, color);
    }

    esp_err_t rc = gl843_replay_pre_stream(mode);
    uint32_t blocks_read = 0;
    size_t bytes_scanned = 0;

    if (rc == ESP_OK && s_pre_scan_reg_pairs > 0) {
        /* Post-replay overrides: replay would overwrite these registers,
         * so FS experiments (ACDCDIS/BUFSEL/MAXWD) must land here. */
        rc = gl843_write_reg_pairs(s_pre_scan_regs, s_pre_scan_reg_pairs);
        ESP_LOGI(TAG, "[DBG] pre-scan overrides (%u pairs) -> %s",
                 (unsigned)s_pre_scan_reg_pairs, esp_err_to_name(rc));
    }

    if (rc == ESP_OK) {
        set_state_detail(SCANNER_STATE_SCANNING, "%s", prof->name);
        rc = gl843_run_block_scan(mode, max_blocks, 2500, GL843_EJECT_NONE,
                                  on_scan_block, &bytes_scanned, &blocks_read);
    } else {
        gl843_safe_stop();
    }

    ring_stream_finish(rc != ESP_OK || s_stop_requested);
    s_active_stream = false;
    ESP_LOGI(TAG, "[DBG] after ring_stream_finish rc=%s blocks=%" PRIu32 " do_eject=%d",
             esp_err_to_name(rc), blocks_read, (int)do_eject);

    if (rc == ESP_OK && do_eject) {
        set_state_detail(SCANNER_STATE_EJECTING, passthrough ? "Passthrough" : "Return");
        gl843_execute_eject_steps(prof, blocks_read, 0, passthrough);
    }

    static const uint8_t dbg_regs[] = { 0x41, 0x01, 0x02, 0x03, 0x04, 0x0F, 0x5B, 0x6C, 0xA6 };
    {
        uint8_t pre[sizeof(dbg_regs)];
        memset(pre, 0xEE, sizeof(pre));
        for (size_t k = 0; k < sizeof(dbg_regs); k++) {
            if (gl843_write_indirect(dbg_regs[k]) == ESP_OK &&
                gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL) == ESP_OK) {
                gl843_read_indirect(&pre[k]);
            }
        }
        ESP_LOGI(TAG, "[DBG] pre-stop  R41=%02X 01=%02X 02=%02X 03=%02X 04=%02X 0F=%02X 5B=%02X 6C=%02X A6=%02X",
                 pre[0], pre[1], pre[2], pre[3], pre[4], pre[5], pre[6], pre[7], pre[8]);
    }
    gl843_safe_stop();
    {
        uint8_t cur[sizeof(dbg_regs)];
        memset(cur, 0xEE, sizeof(cur));
        for (size_t k = 0; k < sizeof(dbg_regs); k++) {
            if (gl843_write_indirect(dbg_regs[k]) == ESP_OK &&
                gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL) == ESP_OK) {
                gl843_read_indirect(&cur[k]);
            }
        }
        uint8_t dbg21 = 0xEE;
        gl843_read_ext(GL843_EXTBANK_GPIOB, &dbg21);
        ESP_LOGI(TAG, "[DBG] post-stop R41=%02X 01=%02X 02=%02X 03=%02X 04=%02X 0F=%02X 5B=%02X 6C=%02X A6=%02X B21=%02X",
                 cur[0], cur[1], cur[2], cur[3], cur[4], cur[5], cur[6], cur[7], cur[8], dbg21);
    }

    uploader_result_t up_res = { .err = ESP_OK };
    if (do_upload) {
        set_state_detail(SCANNER_STATE_UPLOADING, "");
        if (uploader_wait_done(30000, &up_res) == ESP_ERR_TIMEOUT) {
            up_res.err = ESP_ERR_TIMEOUT;
            snprintf(up_res.msg, sizeof(up_res.msg), "Uploader timeout");
        }
    }

    uint32_t dur_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    s_st.last_mode = mode;
    s_st.last_blocks = blocks_read;
    s_st.last_bytes = bytes_scanned;
    s_st.last_duration_ms = dur_ms;
    s_st.last_http_status = up_res.http_status;
    s_st.last_err = (rc != ESP_OK) ? rc : up_res.err;
    if (rc != ESP_OK) {
        snprintf(s_st.last_msg, sizeof(s_st.last_msg), "Scan err: %s", esp_err_to_name(rc));
    } else if (do_upload) {
        snprintf(s_st.last_msg, sizeof(s_st.last_msg), "%s", up_res.msg);
    } else if (do_stream) {
        snprintf(s_st.last_msg, sizeof(s_st.last_msg), "Streamed %u KB to browser",
                 (unsigned)(bytes_scanned / 1024U));
    } else {
        snprintf(s_st.last_msg, sizeof(s_st.last_msg), "Scan OK (%u KB)",
                 (unsigned)(bytes_scanned / 1024U));
    }
    xSemaphoreGive(s_st_mux);

    ESP_LOGI(TAG, "Scan done: mode='%s' blocks=%" PRIu32 " bytes=%u dur=%" PRIu32 "ms | %s",
             prof->name, blocks_read, (unsigned)bytes_scanned, dur_ms, s_st.last_msg);
    touch_activity();
    status_led_flash_result(s_st.last_err == ESP_OK);
}

static void serial_cli_task(void *arg)
{
    (void)arg;
    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);

    char line[384];
    size_t pos = 0;
    while (true) {
        int ch = getchar();
        if (ch == EOF) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            if (pos == 0) continue;
            line[pos] = '\0';
            pos = 0;

            if (strncmp(line, "WIFI ", 5) == 0) {
                char *p = line + 5;
                char *sp = strchr(p, ' ');
                if (sp) {
                    *sp = '\0';
                    app_config_set_wifi(p, sp + 1);
                } else {
                    app_config_set_wifi(p, "");
                }
                wifi_mgr_reconnect();
                ESP_LOGI(TAG, "CLI: Wi-Fi updated & reconnecting");
            } else if (strncmp(line, "URL ", 4) == 0) {
                app_config_set_upload(line + 4, NULL, NULL, false);
                ESP_LOGI(TAG, "CLI: Upload URL updated to '%s'", line + 4);
            } else if (strcmp(line, "STATUS") == 0) {
                scanner_app_status_t st;
                wifi_mgr_status_t wst;
                scanner_app_get_status(&st);
                wifi_mgr_get_status(&wst);
                ESP_LOGI(TAG, "CLI STATUS: state=%s usb=%d R41=0x%02X B21=0x%02X sta=%d(%s) ap=%d(%s)",
                         scanner_state_name(st.state), st.usb_connected, st.reg41, st.bank21,
                         wst.sta_connected, wst.sta_ip, wst.ap_active, wst.ap_ip);
            } else if (strncmp(line, "SCAN ", 5) == 0) {
                int m = 0, mb = 400, ej = 1;
                sscanf(line + 5, "%d %d %d", &m, &mb, &ej);
                if (m >= 0 && m < GL843_MODE_COUNT) {
                    scanner_app_cmd_scan((gl843_scan_mode_t)m, (uint32_t)mb, ej != 0, false, true);
                }
            } else if (strncmp(line, "EJECT ", 6) == 0) {
                uint32_t steps = (uint32_t)strtoul(line + 6, NULL, 10);
                scanner_app_cmd_eject(steps, false);
            }
        } else if (pos < sizeof(line) - 1) {
            line[pos++] = (char)ch;
        }
    }
}

typedef enum {
    GESTURE_NONE = 0,
    GESTURE_SINGLE,
    GESTURE_DOUBLE,
    GESTURE_TRIPLE,
} btn_gesture_t;

static void handle_button_gesture(btn_gesture_t gest, bool paper_clamped, bool *prev_paper)
{
    const char *gname = (gest == GESTURE_SINGLE) ? "1x" :
                        (gest == GESTURE_DOUBLE) ? "2x" : "3x";

    xSemaphoreTake(s_st_mux, portMAX_DELAY);
    snprintf(s_st.last_gesture, sizeof(s_st.last_gesture), "%s", gname);
    s_st.gesture_count++;
    xSemaphoreGive(s_st_mux);

    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    if (!cfg) return;
    app_config_get(cfg);

    const btn_rule_t *rule = (gest == GESTURE_SINGLE) ? &cfg->btn_single :
                             (gest == GESTURE_DOUBLE) ? &cfg->btn_double : &cfg->btn_triple;

    ESP_LOGI(TAG, "Button gesture: %s -> action=%s (dry_run=%d, passthrough=%d, clamped=%d)",
             gname, app_config_btn_action_str(rule->action), cfg->btn_dry_run, rule->passthrough, paper_clamped);

    if (cfg->btn_dry_run) {
        free(cfg);
        return;
    }

    if (rule->action == BTN_ACT_WIFI_AP) {
        web_server_start();
        s_admin_ondemand = true;
        wifi_mgr_force_ap();
    } else if (rule->action == BTN_ACT_EJECT) {
        if (paper_clamped) {
            set_state_detail(SCANNER_STATE_EJECTING, rule->passthrough ? "Passthrough" : "Return");
            gl843_scan_mode_t emode = app_config_resolve_hw_mode(
                rule->side, rule->dpi, rule->color);
            const gl843_mode_profile_t *prof = gl843_get_mode_profile(emode);
            gl843_execute_eject_steps(prof, 80, 0, rule->passthrough);
            gl843_safe_stop();
            set_ready_state(false);
            *prev_paper = false;
        } else {
            ESP_LOGW(TAG, "Button Eject ignored (no paper clamped)");
        }
    } else if (rule->action == BTN_ACT_SCAN) {
        if (paper_clamped) {
            gl843_scan_mode_t bmode = app_config_resolve_hw_mode(
                rule->side, rule->dpi, rule->color);
            execute_scan_job(bmode, rule->side, rule->color,
                             3200, cfg->auto_eject, rule->passthrough, cfg->auto_upload, false);
            uint8_t r41 = 0xFF;
            gl843_poll_status_reg(&r41);
            *prev_paper = ((r41 & GL843_REG41_PAPER_EMPTY) == 0);
            set_ready_state(*prev_paper);
        } else {
            ESP_LOGW(TAG, "Button Scan ignored (insert paper first)");
        }
    }
    touch_activity();
    free(cfg);
}

static void supervisor_task(void *arg)
{
    (void)arg;
    const int boot_gpio = CONFIG_D600_BOOT_BTN_GPIO;
    if (boot_gpio >= 0) {
        gpio_config_t io = {
            .pin_bit_mask = (1ULL << boot_gpio),
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&io);
    }

    bool btn_down = false;
    int64_t btn_down_us = 0;
    int64_t last_probe_us = 0;
    app_config_t *cfg = calloc(1, sizeof(app_config_t));

    while (true) {
        int64_t now_us = esp_timer_get_time();

        /* 1. BOOT / Setup button (active-low) */
        if (boot_gpio >= 0) {
            bool pressed = (gpio_get_level(boot_gpio) == 0);
            if (pressed && !btn_down) {
                btn_down = true;
                btn_down_us = now_us;
            } else if (pressed && btn_down) {
                if ((now_us - btn_down_us) >= 10000000LL) {
                    ESP_LOGW(TAG, "BOOT held 10s -> Factory Reset!");
                    app_config_reset();
                    status_led_flash_result(false);
                    vTaskDelay(pdMS_TO_TICKS(1000));
                    esp_restart();
                }
            } else if (!pressed && btn_down) {
                int64_t held_ms = (now_us - btn_down_us) / 1000LL;
                btn_down = false;
                touch_activity();
                if (held_ms >= 3000) {
                    ESP_LOGI(TAG, "BOOT held 3s -> Force Admin Web UI + SoftAP");
                    web_server_start();
                    wifi_mgr_force_ap();
                    s_admin_ondemand = true;
                } else if (held_ms >= 50) {
                    if (web_server_is_running() && cfg && cfg->outbound_only && s_admin_ondemand) {
                        ESP_LOGI(TAG, "BOOT short press -> Stopping on-demand Admin Web UI");
                        web_server_stop();
                        s_admin_ondemand = false;
                    } else {
                        ESP_LOGI(TAG, "BOOT short press -> Starting Admin Web UI + SoftAP");
                        web_server_start();
                        wifi_mgr_force_ap();
                        s_admin_ondemand = true;
                    }
                }
            }
        }

        if (cfg) app_config_get(cfg);
        wifi_mgr_status_t wst = {0};
        wifi_mgr_get_status(&wst);

        /* 2. On-demand Admin Web UI inactivity auto-shutoff */
        if (cfg && cfg->outbound_only && s_admin_ondemand && web_server_is_running()) {
            int64_t last_http = web_server_last_activity_us();
            int64_t timeout_us = (int64_t)(cfg->admin_timeout_min ? cfg->admin_timeout_min : 10) * 60LL * 1000000LL;
            if (last_http > 0 && (now_us - last_http) >= timeout_us) {
                ESP_LOGI(TAG, "Admin UI idle timeout (%u min) -> stopping httpd", cfg->admin_timeout_min);
                web_server_stop();
                s_admin_ondemand = false;
            }
        }

        /* 3. Periodic lightweight server health probe (every 20s while idle) */
        xSemaphoreTake(s_st_mux, portMAX_DELAY);
        scanner_state_t st = s_st.state;
        bool usb_ok = s_st.usb_connected;
        bool last_err_bad = (s_st.last_err != ESP_OK && s_st.last_blocks > 0);
        xSemaphoreGive(s_st_mux);

        bool busy = (st == SCANNER_STATE_BITING || st == SCANNER_STATE_SCANNING ||
                     st == SCANNER_STATE_UPLOADING || st == SCANNER_STATE_EJECTING);
        if (!busy && wst.sta_connected &&
            (s_probe_now || last_probe_us == 0 || (now_us - last_probe_us) >= 20000000LL)) {
            s_probe_now = false;
            last_probe_us = now_us;
            uploader_probe_health();
        }
        bool srv_ok = uploader_is_server_ok();

        /* 4. Idle reminder ("turn me off") & LED pattern */
        int64_t http_act = web_server_is_running() ? web_server_last_activity_us() : 0;
        int64_t last_act = (http_act > s_last_activity_us) ? http_act : s_last_activity_us;
        bool idle_reminded = false;
        if (!busy && cfg && cfg->idle_remind_min > 0 && last_act > 0) {
            int64_t remind_us = (int64_t)cfg->idle_remind_min * 60LL * 1000000LL;
            if ((now_us - last_act) >= remind_us) {
                idle_reminded = true;
            }
        }

        xSemaphoreTake(s_st_mux, portMAX_DELAY);
        s_st.server_ok = srv_ok;
        s_st.admin_active = web_server_is_running();
        s_st.idle_reminded = idle_reminded;
        xSemaphoreGive(s_st_mux);

        led_pattern_t pat = LED_PAT_IDLE;
        if (busy) {
            pat = LED_PAT_BUSY;
        } else if (wst.ap_active || (cfg && cfg->outbound_only && s_admin_ondemand)) {
            pat = LED_PAT_ADMIN_AP;
        } else if (!usb_ok || !wst.sta_connected || !srv_ok || st == SCANNER_STATE_ERROR || last_err_bad) {
            pat = LED_PAT_ERROR;
        } else if (st == SCANNER_STATE_PAPER_CLAMPED) {
            pat = LED_PAT_READY;
        } else if (idle_reminded) {
            pat = LED_PAT_IDLE_REMIND;
        }
        status_led_set_pattern(pat);

        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

void app_main(void)
{
    s_log_ring = heap_caps_calloc(1, LOG_RING_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_orig_vprintf = esp_log_set_vprintf(log_ring_vprintf);
    ESP_LOGI(TAG, "=== Plustek D600 ESP32-S3 Standalone Appliance ===");
    ESP_LOGI(TAG, "PSRAM size: %u bytes, free PSRAM: %u bytes",
             (unsigned)esp_psram_get_size(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    s_cmd_queue = xQueueCreate(4, sizeof(app_cmd_t));
    s_st_mux = xSemaphoreCreateMutex();

    ESP_ERROR_CHECK(app_config_init());

    size_t ring_cap = RING_CAP_BYTES;
    if (ring_stream_init(ring_cap) != ESP_OK) {
        ring_cap = 4U * 1024U * 1024U;
        ESP_ERROR_CHECK(ring_stream_init(ring_cap));
    }
    ESP_LOGI(TAG, "PSRAM ring buffer ready: %u MB (snapshot/log_ring removed)",
             (unsigned)(ring_cap / (1024U * 1024U)));

    /* Check if BOOT button is held at boot/reset -> force AP + Config Web UI */
    bool force_config_boot = false;
    const int boot_gpio = CONFIG_D600_BOOT_BTN_GPIO;
    if (boot_gpio >= 0) {
        gpio_config_t io = {
            .pin_bit_mask = (1ULL << boot_gpio),
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&io);
        if (gpio_get_level(boot_gpio) == 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            if (gpio_get_level(boot_gpio) == 0) {
                force_config_boot = true;
                ESP_LOGI(TAG, "BOOT held at reset -> forcing Config AP + Web UI");
            }
        }
    }

    ESP_ERROR_CHECK(status_led_init());
    touch_activity();

    ESP_ERROR_CHECK(wifi_mgr_init());
    ESP_ERROR_CHECK(uploader_init());

    app_config_t *boot_cfg = calloc(1, sizeof(app_config_t));
    bool start_web = true;
    if (boot_cfg) {
        app_config_get(boot_cfg);
        if (!force_config_boot && boot_cfg->outbound_only && boot_cfg->wifi_ssid[0] != '\0') {
            start_web = false;
            ESP_LOGI(TAG, "Outbound-Only mode active: Web UI off until BOOT button");
        }
        free(boot_cfg);
    }
    if (force_config_boot) {
        s_admin_ondemand = true;
        wifi_mgr_force_ap();
    }
    if (start_web) {
        ESP_ERROR_CHECK(web_server_start());
    }
    ESP_ERROR_CHECK(gl843_host_init());

    /* Mark OTA firmware image valid once core services are running */
    esp_ota_mark_app_valid_cancel_rollback();

    xTaskCreatePinnedToCore(serial_cli_task, "serial_cli", 4096, NULL, 2, NULL, 1);
    xTaskCreatePinnedToCore(supervisor_task, "supervisor", 4096, NULL, 2, NULL, 1);

    while (true) {
        if (!gl843_is_connected()) {
            set_state_detail(SCANNER_STATE_DISCONNECTED, "");
            xSemaphoreTake(s_st_mux, portMAX_DELAY);
            s_st.usb_connected = false;
            xSemaphoreGive(s_st_mux);
            ESP_LOGI(TAG, "Waiting for Plustek D600 USB connection...");
            gl843_wait_connected(UINT32_MAX);
        }

        if (gl843_arm_sensors() != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        uint8_t r41 = 0xFF, b21 = 0x00;
        gl843_poll_status_reg(&r41);
        gl843_read_ext(GL843_EXTBANK_GPIOB, &b21);
        bool paper = ((r41 & GL843_REG41_PAPER_EMPTY) == 0);
        set_ready_state(paper);
        ESP_LOGI(TAG, "D600 ready: Reg 0x41=0x%02X (%s), Bank 0x21=0x%02X",
                 r41, paper ? "PAPER_CLAMPED" : "IDLE_EMPTY", b21);

        bool prev_paper = paper;
        bool prev_btn = false;
        uint8_t last_b21 = b21;
        uint8_t click_count = 0;
        int64_t last_click_us = 0;
        gl843_start_int_watch();

        while (gl843_is_connected()) {
            if (gl843_poll_status_reg(&r41) != ESP_OK ||
                gl843_read_ext(GL843_EXTBANK_GPIOB, &b21) != ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(50));
                continue;
            }

            if (b21 != last_b21) {
                ESP_LOGI(TAG, "Bank 0x21 changed: 0x%02X -> 0x%02X (R41=0x%02X)", last_b21, b21, r41);
                last_b21 = b21;
            }

            bool ep83_btn = false;
            uint8_t int_ev = 0;
            while (gl843_pop_int_event(&int_ev)) {
                ESP_LOGI(TAG, "Idle EP 0x83 event: 0x%02X (B21=0x%02X R41=0x%02X)", int_ev, b21, r41);
                if ((int_ev & GL843_INT_BUTTON) != 0) {
                    ep83_btn = true;
                }
            }

            paper = ((r41 & GL843_REG41_PAPER_EMPTY) == 0);
            bool btn = ((b21 & GL843_BANK21_BUTTON) != 0);
            bool adf = ((b21 & GL843_BANK21_ADF_SENSOR) != 0);

            xSemaphoreTake(s_st_mux, portMAX_DELAY);
            s_st.usb_connected = true;
            s_st.reg41 = r41;
            s_st.bank21 = b21;
            s_st.paper_present = paper;
            s_st.button_pressed = btn || ep83_btn;
            s_st.adf_sensor = adf;
            scanner_state_t cur_st = s_st.state;
            xSemaphoreGive(s_st_mux);

            /* Transition: paper newly inserted while idle -> 718 ms settle + bite */
            if (!prev_paper && paper && cur_st == SCANNER_STATE_IDLE_EMPTY) {
                touch_activity();
                set_state_detail(SCANNER_STATE_BITING, "Settling");
                ESP_LOGI(TAG, "Paper detected (Reg 0x41=0x%02X)! Waiting %dms...", r41, GL843_LOAD_SETTLE_DELAY_MS);
                vTaskDelay(pdMS_TO_TICKS(GL843_LOAD_SETTLE_DELAY_MS));
                set_state_detail(SCANNER_STATE_BITING, "Feeding rollers");
                if (gl843_execute_bite() == ESP_OK) {
                    set_ready_state(true);
                    s_probe_now = true;
                    click_count = 0;
                } else {
                    gl843_safe_stop();
                    set_state_detail(SCANNER_STATE_ERROR, "Bite failed");
                }
                prev_paper = true;
                continue;
            }
            if (prev_paper && !paper && cur_st == SCANNER_STATE_PAPER_CLAMPED) {
                set_ready_state(false);
                click_count = 0;
            }
            prev_paper = paper;

            /* Multi-click detector: 1x / 2x / 3x from EP 0x83 or Bank 0x21 rising edge */
            bool press_edge = (btn && !prev_btn) || (!btn && ep83_btn);
            prev_btn = btn;
            if (cur_st == SCANNER_STATE_PAPER_CLAMPED || cur_st == SCANNER_STATE_IDLE_EMPTY) {
                int64_t now_us = esp_timer_get_time();
                int64_t win_us = (int64_t)app_config_get_btn_window_ms() * 1000LL;
                btn_gesture_t fired = GESTURE_NONE;
                if (press_edge && (now_us - last_click_us) >= 70000LL) {
                    last_click_us = now_us;
                    click_count++;
                    if (click_count >= 3) {
                        fired = GESTURE_TRIPLE;
                        click_count = 0;
                    }
                } else if (click_count > 0 && (now_us - last_click_us) >= win_us) {
                    fired = (click_count == 1) ? GESTURE_SINGLE : GESTURE_DOUBLE;
                    click_count = 0;
                }
                if (fired != GESTURE_NONE) {
                    handle_button_gesture(fired, (cur_st == SCANNER_STATE_PAPER_CLAMPED), &prev_paper);
                    continue;
                }
            } else {
                click_count = 0;
            }

            /* Remote commands from Web UI / REST API / Serial CLI */
            app_cmd_t cmd;
            if (xQueueReceive(s_cmd_queue, &cmd, 0) == pdTRUE) {
                touch_activity();
                if (cmd.type == CMD_SCAN) {
                    execute_scan_job(cmd.mode, cmd.side, cmd.color, cmd.max_blocks,
                                     cmd.do_eject, cmd.passthrough, cmd.do_upload, cmd.do_stream);
                    gl843_poll_status_reg(&r41);
                    prev_paper = ((r41 & GL843_REG41_PAPER_EMPTY) == 0);
                    ESP_LOGI(TAG, "[DBG] post-job idle R41=0x%02X prev_paper=%d", r41, (int)prev_paper);
                    set_ready_state(prev_paper);
                } else if (cmd.type == CMD_BITE) {
                    set_state_detail(SCANNER_STATE_BITING, "Feeding rollers");
                    if (gl843_execute_bite() == ESP_OK) set_ready_state(true);
                    else { gl843_safe_stop(); set_ready_state(false); }
                } else if (cmd.type == CMD_EJECT) {
                    set_state_detail(SCANNER_STATE_EJECTING, cmd.passthrough ? "Passthrough" : "Return");
                    app_config_t *cfg = calloc(1, sizeof(app_config_t));
                    gl843_scan_mode_t emode = cfg ? (app_config_get(cfg), app_config_resolve_hw_mode(
                        cfg->default_side, cfg->default_dpi, cfg->default_color)) : GL843_MODE_SIMPLEX_300_COLOR;
                    free(cfg);
                    const gl843_mode_profile_t *prof = gl843_get_mode_profile(emode);
                    uint32_t blks = s_st.last_blocks ? s_st.last_blocks : 80U;
                    gl843_execute_eject_steps(prof, blks, cmd.eject_steps, cmd.passthrough);
                    gl843_safe_stop();
                    gl843_poll_status_reg(&r41);
                    prev_paper = ((r41 & GL843_REG41_PAPER_EMPTY) == 0);
                    set_ready_state(prev_paper);
                } else if (cmd.type == CMD_STOP) {
                    gl843_safe_stop();
                } else if (cmd.type == CMD_DBG_PRE_SCAN_REGS) {
                    s_pre_scan_reg_pairs = cmd.dbg_reg_pairs;
                    if (s_pre_scan_reg_pairs > 0) {
                        memcpy(s_pre_scan_regs, cmd.dbg_regs, s_pre_scan_reg_pairs * 2U);
                    }
                    ESP_LOGI(TAG, "[DBG] pre-scan overrides set: %u pairs",
                             (unsigned)s_pre_scan_reg_pairs);
                    for (uint8_t i = 0; i < s_pre_scan_reg_pairs; i++) {
                        ESP_LOGI(TAG, "[DBG]   next scans: reg 0x%02X = 0x%02X",
                                 s_pre_scan_regs[i * 2U], s_pre_scan_regs[i * 2U + 1U]);
                    }
                } else if (cmd.type == CMD_DBG_CTRL) {
                    if (cmd.dbg_reg_pairs > 0) {
                        esp_err_t we = gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0,
                                                      cmd.dbg_regs, (uint16_t)(cmd.dbg_reg_pairs * 2U));
                        ESP_LOGI(TAG, "[DBG] write %u reg pairs -> %s",
                                 (unsigned)cmd.dbg_reg_pairs, esp_err_to_name(we));
                        for (uint8_t i = 0; i < cmd.dbg_reg_pairs; i++) {
                            uint8_t reg = cmd.dbg_regs[i * 2U];
                            uint8_t rv = 0xEE;
                            if (gl843_write_indirect(reg) == ESP_OK &&
                                gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL) == ESP_OK) {
                                gl843_read_indirect(&rv);
                            }
                            ESP_LOGI(TAG, "[DBG] reg 0x%02X: wrote 0x%02X readback 0x%02X",
                                     reg, cmd.dbg_regs[i * 2U + 1U], rv);
                        }
                    }
                    if (cmd.dbg_bulk_drain > 0) {
                        uint8_t *db = heap_caps_malloc(cmd.dbg_bulk_drain, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                        if (db) {
                            size_t got = 0;
                            esp_err_t be = gl843_bulk_in_exact(db, cmd.dbg_bulk_drain, 500, &got);
                            ESP_LOGI(TAG, "[DBG] bulk_drain req=%" PRIu32 " got=%u err=%s",
                                     cmd.dbg_bulk_drain, (unsigned)got, esp_err_to_name(be));
                            free(db);
                        }
                    }
                    if (cmd.dbg_reg_dump) {
                        ESP_LOGI(TAG, "[DBG] === GL843 REG DUMP 0x00..0xAF ===");
                        for (uint16_t base = 0; base < 0xB0; base += 16) {
                            uint8_t row[16];
                            memset(row, 0xEE, sizeof(row));
                            for (uint16_t j = 0; j < 16; j++) {
                                uint8_t reg = (uint8_t)(base + j);
                                if (gl843_write_indirect(reg) == ESP_OK &&
                                    gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL) == ESP_OK) {
                                    gl843_read_indirect(&row[j]);
                                }
                            }
                            ESP_LOGI(TAG, "[DBG] %02X: %02X %02X %02X %02X %02X %02X %02X %02X  %02X %02X %02X %02X %02X %02X %02X %02X",
                                     base, row[0], row[1], row[2], row[3], row[4], row[5], row[6], row[7],
                                     row[8], row[9], row[10], row[11], row[12], row[13], row[14], row[15]);
                        }
                    }
                    if (cmd.dbg_stop_watch) {
                        gl843_stop_int_watch();
                        ESP_LOGI(TAG, "[DBG] EP 0x83 watch stopped");
                    }
                    if (cmd.dbg_pause_ms > 0) {
                        gl843_stop_int_watch();
                        ESP_LOGI(TAG, "[DBG] pausing USB polling + EP83 for %" PRIu32 " ms...", cmd.dbg_pause_ms);
                        vTaskDelay(pdMS_TO_TICKS(cmd.dbg_pause_ms));
                        gl843_start_int_watch();
                        ESP_LOGI(TAG, "[DBG] USB polling + EP83 resumed");
                    }
                }
            }

            vTaskDelay(pdMS_TO_TICKS(15));
        }

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
