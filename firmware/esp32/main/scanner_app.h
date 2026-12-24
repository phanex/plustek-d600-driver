/*
 * scanner_app.h — Shared state & command interface between scanner task, uploader, and web server.
 */

#ifndef SCANNER_APP_H
#define SCANNER_APP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_config.h"
#include "esp_err.h"
#include "gl843_sequences.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SCANNER_STATE_DISCONNECTED = 0,
    SCANNER_STATE_IDLE_EMPTY,
    SCANNER_STATE_BITING,
    SCANNER_STATE_PAPER_CLAMPED,
    SCANNER_STATE_SCANNING,
    SCANNER_STATE_UPLOADING,
    SCANNER_STATE_EJECTING,
    SCANNER_STATE_ERROR,
} scanner_state_t;

typedef struct {
    scanner_state_t state;
    bool            usb_connected;
    bool            paper_present;
    bool            button_pressed;
    bool            adf_sensor;
    uint8_t         reg41;
    uint8_t         bank21;
    char            detail[64];
    uint32_t        cur_blocks;
    size_t          cur_bytes;

    /* Last scan summary */
    gl843_scan_mode_t last_mode;
    uint32_t          last_blocks;
    size_t            last_bytes;
    uint32_t          last_duration_ms;
    int               last_http_status;
    esp_err_t         last_err;
    char              last_msg[96];

    /* Last button gesture detected */
    char              last_gesture[16];
    uint32_t          gesture_count;

    /* Phase 4: Health, Admin UI & Idle reminder state */
    bool              server_ok;
    bool              admin_active;
    bool              idle_reminded;
} scanner_app_status_t;

void scanner_app_get_status(scanner_app_status_t *out);

/**
 * Enqueue remote commands from the Web UI / REST API.
 */
esp_err_t scanner_app_cmd_scan(gl843_scan_mode_t mode, uint32_t max_blocks, bool do_eject,
                               bool passthrough, bool do_upload);
esp_err_t scanner_app_cmd_scan_profile(scan_side_t side, uint16_t dpi, scan_color_t color,
                                       uint32_t max_blocks, bool do_eject, bool passthrough,
                                       bool do_upload);
esp_err_t scanner_app_cmd_scan_stream(scan_side_t side, uint16_t dpi, scan_color_t color,
                                      uint32_t max_blocks, bool do_eject, bool passthrough,
                                      gl843_scan_mode_t *out_hw_mode);
esp_err_t scanner_app_cmd_bite(void);
esp_err_t scanner_app_cmd_eject(uint32_t reverse_steps, bool passthrough);
esp_err_t scanner_app_cmd_stop(void);

const char *scanner_state_name(scanner_state_t st);
size_t scanner_app_copy_logs(char *dst, size_t max_len);
esp_err_t scanner_app_cmd_dbg(const uint8_t *reg_pairs_data, uint8_t reg_pairs,
                              bool reg_dump, uint32_t pause_poll_ms,
                              uint32_t bulk_drain, bool stop_watch);
/* Register pairs applied after gl843_replay_pre_stream() and before the
 * block loop of every following scan job, until replaced/cleared (0 pairs).
 * Debug/experiment hook for FS buffer-full behaviour (ACDCDIS/BUFSEL/...). */
esp_err_t scanner_app_cmd_dbg_pre_scan(const uint8_t *reg_pairs_data, uint8_t reg_pairs);

#ifdef __cplusplus
}
#endif

#endif /* SCANNER_APP_H */
