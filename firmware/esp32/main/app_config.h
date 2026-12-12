/*
 * app_config.h — NVS-backed persistent configuration for Plustek D600 appliance.
 */

#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "gl843_sequences.h"

#ifdef __cplusplus
extern "C" {
#endif

#define APP_CFG_PEM_MAX 3840

typedef enum {
    SCAN_SIDE_FRONT = 0,
    SCAN_SIDE_BACK = 1,
    SCAN_SIDE_DUPLEX = 2,
} scan_side_t;

typedef enum {
    SCAN_COLOR_RGB = 0,
    SCAN_COLOR_GRAY = 1,
    SCAN_COLOR_BW = 2,
} scan_color_t;

typedef enum {
    BTN_ACT_NONE = 0,
    BTN_ACT_SCAN = 1,
    BTN_ACT_EJECT = 2,
    BTN_ACT_WIFI_AP = 3,
} btn_action_t;

typedef struct {
    btn_action_t action;
    scan_side_t  side;
    uint16_t     dpi;
    scan_color_t color;
    bool         passthrough;
} btn_rule_t;

typedef struct {
    scan_side_t  side;
    uint16_t     dpi;    /* 300 or 600 */
    scan_color_t color;
} scan_profile_req_t;

typedef struct {
    char wifi_ssid[33];
    char wifi_pass[65];
    char ap_ssid[33];
    char ap_pass[65];
    char hostname[32];

    char upload_url[256];
    char auth_header[64];
    char auth_token[256];

    bool tls_skip_verify;
    char tls_ca_pem[APP_CFG_PEM_MAX];
    char tls_client_cert[APP_CFG_PEM_MAX];
    char tls_client_key[APP_CFG_PEM_MAX];

    scan_side_t  default_side;
    uint16_t     default_dpi;
    scan_color_t default_color;
    bool         default_passthrough;
    bool auto_upload;
    bool auto_eject;

    btn_rule_t btn_single;
    btn_rule_t btn_double;
    btn_rule_t btn_triple;
    bool btn_dry_run;
    uint16_t btn_window_ms;

    /* Phase 4: LED idle reminder & Outbound-Only / On-Demand Admin UI */
    uint16_t idle_remind_min;    /* 0 = disabled, default 15 */
    bool     outbound_only;      /* If true, HTTP server is stopped during normal runtime */
    uint16_t admin_timeout_min;  /* Auto-shutoff timeout for on-demand admin mode (default 10) */

    /* Empirical calibration overrides (0 = profile default) */
    uint16_t eject_per_blk;      /* Motor steps per 300 DPI block (600 DPI uses half), 0=38 */
    uint16_t eject_extra_steps;  /* Base extra reverse eject steps, 0=1300 */
    uint16_t trailing_blocks;    /* Override trailing blocks after EP 0x83 0x20, 0=profile */
    uint16_t eop_dark_blocks;    /* Consecutive empty CIS blocks for optical EOP, 0=default (1/2) */
} app_config_t;

esp_err_t app_config_init(void);
void app_config_get(app_config_t *out);
esp_err_t app_config_update_json(const char *json_str, size_t len);
esp_err_t app_config_set_wifi(const char *ssid, const char *pass);
esp_err_t app_config_set_upload(const char *url, const char *auth_header, const char *auth_token, bool skip_verify);
char *app_config_to_json(void);
esp_err_t app_config_reset(void);
uint16_t app_config_get_btn_window_ms(void);

/**
 * Resolve user-facing (side, dpi, color) into the underlying GL843 hardware mode.
 */
gl843_scan_mode_t app_config_resolve_hw_mode(scan_side_t side, uint16_t dpi, scan_color_t color);
const char *app_config_side_str(scan_side_t side);
const char *app_config_color_str(scan_color_t color);
const char *app_config_btn_action_str(btn_action_t act);

#ifdef __cplusplus
}
#endif

#endif /* APP_CONFIG_H */
