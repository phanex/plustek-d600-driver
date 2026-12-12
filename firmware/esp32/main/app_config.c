/*
 * app_config.c — NVS-backed persistent configuration for Plustek D600 appliance.
 */

#include "app_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "app_cfg";

#define NVS_NS          "d600_cfg"
#define CFG_MAGIC       0x44363035UL /* "D605" */

typedef struct {
    uint8_t  action;
    uint8_t  side;
    uint16_t dpi;
    uint8_t  color;
    uint8_t  passthrough;
} cfg_btn_blob_t;

typedef struct {
    uint32_t magic;
    char wifi_ssid[33];
    char wifi_pass[65];
    char ap_ssid[33];
    char ap_pass[65];
    char hostname[32];
    char upload_url[256];
    char auth_header[64];
    char auth_token[256];
    uint8_t tls_skip_verify;
    uint8_t default_side;
    uint16_t default_dpi;
    uint8_t default_color;
    uint8_t default_passthrough;
    uint8_t auto_upload;
    uint8_t auto_eject;
    cfg_btn_blob_t btn_single;
    cfg_btn_blob_t btn_double;
    cfg_btn_blob_t btn_triple;
    uint8_t btn_dry_run;
    uint16_t btn_window_ms;
} cfg_core_blob_t;

#define P4_MAGIC 0x50343032UL /* "P402" */
typedef struct {
    uint32_t magic;
    uint16_t idle_remind_min;
    uint8_t  outbound_only;
    uint16_t admin_timeout_min;
    uint16_t eject_per_blk;
    uint16_t eject_extra_steps;
    uint16_t trailing_blocks;
    uint16_t eop_dark_blocks;
} cfg_p4_blob_t;

static app_config_t *s_cfg = NULL;
static SemaphoreHandle_t s_mux = NULL;

gl843_scan_mode_t app_config_resolve_hw_mode(scan_side_t side, uint16_t dpi, scan_color_t color)
{
    bool is_600 = (dpi >= 600);
    bool is_gray = (color != SCAN_COLOR_RGB);
    if (side == SCAN_SIDE_FRONT && !is_600) {
        return is_gray ? GL843_MODE_SIMPLEX_300_GRAY : GL843_MODE_SIMPLEX_300_COLOR;
    }
    if (side == SCAN_SIDE_FRONT && is_600 && !is_gray) {
        return GL843_MODE_SIMPLEX_600_COLOR;
    }
    /* Back-only and 600 DPI Grayscale use the matching Duplex stream; X-D600-Side instructs receiver */
    if (is_600) {
        return is_gray ? GL843_MODE_DUPLEX_600_GRAY : GL843_MODE_DUPLEX_600_COLOR;
    }
    return is_gray ? GL843_MODE_DUPLEX_300_GRAY : GL843_MODE_DUPLEX_300_COLOR;
}

const char *app_config_side_str(scan_side_t side)
{
    switch (side) {
        case SCAN_SIDE_FRONT:  return "front";
        case SCAN_SIDE_BACK:   return "back";
        case SCAN_SIDE_DUPLEX: return "duplex";
        default:               return "front";
    }
}

const char *app_config_color_str(scan_color_t color)
{
    switch (color) {
        case SCAN_COLOR_RGB:  return "color";
        case SCAN_COLOR_GRAY: return "gray";
        case SCAN_COLOR_BW:   return "bw";
        default:              return "color";
    }
}

const char *app_config_btn_action_str(btn_action_t act)
{
    switch (act) {
        case BTN_ACT_NONE:    return "none";
        case BTN_ACT_SCAN:    return "scan";
        case BTN_ACT_EJECT:   return "eject";
        case BTN_ACT_WIFI_AP: return "wifi_ap";
        default:              return "none";
    }
}

static void set_defaults_locked(void)
{
    memset(s_cfg, 0, sizeof(*s_cfg));
    snprintf(s_cfg->ap_ssid, sizeof(s_cfg->ap_ssid), "D600-Scanner");
    snprintf(s_cfg->ap_pass, sizeof(s_cfg->ap_pass), "plustek600");
    snprintf(s_cfg->hostname, sizeof(s_cfg->hostname), "d600-scanner");
    snprintf(s_cfg->auth_header, sizeof(s_cfg->auth_header), "Authorization");
    s_cfg->tls_skip_verify = false;
    s_cfg->default_side = SCAN_SIDE_FRONT;
    s_cfg->default_dpi = 300;
    s_cfg->default_color = SCAN_COLOR_RGB;
    s_cfg->default_passthrough = false;
    s_cfg->auto_upload = true;
    s_cfg->auto_eject = true;

    s_cfg->btn_single = (btn_rule_t){ .action = BTN_ACT_SCAN, .side = SCAN_SIDE_FRONT,  .dpi = 300, .color = SCAN_COLOR_RGB, .passthrough = false };
    s_cfg->btn_double = (btn_rule_t){ .action = BTN_ACT_SCAN, .side = SCAN_SIDE_DUPLEX, .dpi = 300, .color = SCAN_COLOR_RGB, .passthrough = true };
    s_cfg->btn_triple = (btn_rule_t){ .action = BTN_ACT_EJECT, .side = SCAN_SIDE_FRONT, .dpi = 300, .color = SCAN_COLOR_RGB, .passthrough = false };
    s_cfg->btn_dry_run = false;
    s_cfg->btn_window_ms = 500;
    s_cfg->idle_remind_min = 15;
    s_cfg->outbound_only = false;
    s_cfg->admin_timeout_min = 10;
    s_cfg->eject_per_blk = 0;
    s_cfg->eject_extra_steps = 0;
    s_cfg->trailing_blocks = 0;
}

static uint16_t clamp_u16(int val, uint16_t lo, uint16_t hi)
{
    if (val < (int)lo) return lo;
    if (val > (int)hi) return hi;
    return (uint16_t)val;
}

static uint16_t clamp_btn_window(int ms)
{
    if (ms < 200) return 200;
    if (ms > 1500) return 1500;
    return (uint16_t)ms;
}

static void rule_to_blob(const btn_rule_t *r, cfg_btn_blob_t *b)
{
    b->action = (uint8_t)r->action;
    b->side = (uint8_t)r->side;
    b->dpi = r->dpi;
    b->color = (uint8_t)r->color;
    b->passthrough = r->passthrough ? 1 : 0;
}

static void blob_to_rule(const cfg_btn_blob_t *b, btn_rule_t *r)
{
    r->action = (b->action <= BTN_ACT_WIFI_AP) ? (btn_action_t)b->action : BTN_ACT_NONE;
    r->side = (b->side <= SCAN_SIDE_DUPLEX) ? (scan_side_t)b->side : SCAN_SIDE_FRONT;
    r->dpi = (b->dpi >= 600) ? 600 : 300;
    r->color = (b->color <= SCAN_COLOR_BW) ? (scan_color_t)b->color : SCAN_COLOR_RGB;
    r->passthrough = (b->passthrough != 0);
}

static esp_err_t save_locked(void)
{
    cfg_core_blob_t *core = calloc(1, sizeof(*core));
    if (!core) return ESP_ERR_NO_MEM;
    core->magic = CFG_MAGIC;

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        free(core);
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return err;
    }

    memcpy(core->wifi_ssid, s_cfg->wifi_ssid, sizeof(core->wifi_ssid));
    memcpy(core->wifi_pass, s_cfg->wifi_pass, sizeof(core->wifi_pass));
    memcpy(core->ap_ssid, s_cfg->ap_ssid, sizeof(core->ap_ssid));
    memcpy(core->ap_pass, s_cfg->ap_pass, sizeof(core->ap_pass));
    memcpy(core->hostname, s_cfg->hostname, sizeof(core->hostname));
    memcpy(core->upload_url, s_cfg->upload_url, sizeof(core->upload_url));
    memcpy(core->auth_header, s_cfg->auth_header, sizeof(core->auth_header));
    memcpy(core->auth_token, s_cfg->auth_token, sizeof(core->auth_token));
    core->tls_skip_verify = s_cfg->tls_skip_verify ? 1 : 0;
    core->default_side = (uint8_t)s_cfg->default_side;
    core->default_dpi = s_cfg->default_dpi;
    core->default_color = (uint8_t)s_cfg->default_color;
    core->default_passthrough = s_cfg->default_passthrough ? 1 : 0;
    core->auto_upload = s_cfg->auto_upload ? 1 : 0;
    core->auto_eject = s_cfg->auto_eject ? 1 : 0;
    rule_to_blob(&s_cfg->btn_single, &core->btn_single);
    rule_to_blob(&s_cfg->btn_double, &core->btn_double);
    rule_to_blob(&s_cfg->btn_triple, &core->btn_triple);
    core->btn_dry_run = s_cfg->btn_dry_run ? 1 : 0;
    core->btn_window_ms = s_cfg->btn_window_ms;

    err = nvs_set_blob(h, "core5", core, sizeof(*core));
    if (err == ESP_OK) {
        cfg_p4_blob_t p4 = {
            .magic = P4_MAGIC,
            .idle_remind_min = s_cfg->idle_remind_min,
            .outbound_only = s_cfg->outbound_only ? 1 : 0,
            .admin_timeout_min = s_cfg->admin_timeout_min,
            .eject_per_blk = s_cfg->eject_per_blk,
            .eject_extra_steps = s_cfg->eject_extra_steps,
            .trailing_blocks = s_cfg->trailing_blocks,
            .eop_dark_blocks = s_cfg->eop_dark_blocks,
        };
        err = nvs_set_blob(h, "p4_cfg", &p4, sizeof(p4));
    }
    if (err == ESP_OK) err = nvs_set_str(h, "ca_pem", s_cfg->tls_ca_pem);
    if (err == ESP_OK) err = nvs_set_str(h, "cli_cert", s_cfg->tls_client_cert);
    if (err == ESP_OK) err = nvs_set_str(h, "cli_key", s_cfg->tls_client_key);
    if (err == ESP_OK) err = nvs_commit(h);

    nvs_close(h);
    free(core);
    return err;
}

static void load_nvs_str(nvs_handle_t h, const char *key, char *dst, size_t dst_len)
{
    size_t len = dst_len;
    if (nvs_get_str(h, key, dst, &len) != ESP_OK) {
        dst[0] = '\0';
    }
}

typedef struct {
    uint8_t  action;
    uint8_t  side;
    uint16_t dpi;
    uint8_t  color;
} cfg_btn_v3_t;

typedef struct {
    uint32_t magic;
    char wifi_ssid[33];
    char wifi_pass[65];
    char ap_ssid[33];
    char ap_pass[65];
    char hostname[32];
    char upload_url[256];
    char auth_header[64];
    char auth_token[256];
    uint8_t tls_skip_verify;
    uint8_t default_side;
    uint16_t default_dpi;
    uint8_t default_color;
    uint8_t auto_upload;
    uint8_t auto_eject;
    cfg_btn_v3_t btn_single;
    cfg_btn_v3_t btn_double;
    cfg_btn_v3_t btn_long;
    uint8_t btn_dry_run;
} cfg_core_v3_t;

typedef struct {
    uint32_t magic;
    char wifi_ssid[33];
    char wifi_pass[65];
    char ap_ssid[33];
    char ap_pass[65];
    char hostname[32];
    char upload_url[256];
    char auth_header[64];
    char auth_token[256];
    uint8_t tls_skip_verify;
    uint8_t default_side;
    uint16_t default_dpi;
    uint8_t default_color;
    uint8_t default_passthrough;
    uint8_t auto_upload;
    uint8_t auto_eject;
    cfg_btn_blob_t btn_single;
    cfg_btn_blob_t btn_double;
    cfg_btn_blob_t btn_triple;
    uint8_t btn_dry_run;
} cfg_core_v4_t;

esp_err_t app_config_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "Erasing NVS partition (%s)", esp_err_to_name(err));
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "nvs_flash_erase failed");
        err = nvs_flash_init();
    }
    ESP_RETURN_ON_ERROR(err, TAG, "nvs_flash_init failed");

    s_mux = xSemaphoreCreateMutex();
    s_cfg = heap_caps_calloc(1, sizeof(app_config_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_cfg) s_cfg = calloc(1, sizeof(app_config_t));
    if (!s_mux || !s_cfg) return ESP_ERR_NO_MEM;

    set_defaults_locked();

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        union {
            cfg_core_blob_t v5;
            cfg_core_v4_t   v4;
            cfg_core_v3_t   v3;
        } *u = calloc(1, sizeof(*u));
        size_t len = u ? sizeof(u->v5) : 0;
        size_t v4_len = u ? sizeof(u->v4) : 0;
        size_t v3_len = u ? sizeof(u->v3) : 0;

        if (u && nvs_get_blob(h, "core5", &u->v5, &len) == ESP_OK && len == sizeof(u->v5) && u->v5.magic == CFG_MAGIC) {
            memcpy(s_cfg->wifi_ssid, u->v5.wifi_ssid, sizeof(s_cfg->wifi_ssid));
            memcpy(s_cfg->wifi_pass, u->v5.wifi_pass, sizeof(s_cfg->wifi_pass));
            memcpy(s_cfg->ap_ssid, u->v5.ap_ssid, sizeof(s_cfg->ap_ssid));
            memcpy(s_cfg->ap_pass, u->v5.ap_pass, sizeof(s_cfg->ap_pass));
            memcpy(s_cfg->hostname, u->v5.hostname, sizeof(s_cfg->hostname));
            memcpy(s_cfg->upload_url, u->v5.upload_url, sizeof(s_cfg->upload_url));
            memcpy(s_cfg->auth_header, u->v5.auth_header, sizeof(s_cfg->auth_header));
            memcpy(s_cfg->auth_token, u->v5.auth_token, sizeof(s_cfg->auth_token));
            s_cfg->tls_skip_verify = (u->v5.tls_skip_verify != 0);
            s_cfg->default_side = (u->v5.default_side <= SCAN_SIDE_DUPLEX) ? (scan_side_t)u->v5.default_side : SCAN_SIDE_FRONT;
            s_cfg->default_dpi = (u->v5.default_dpi >= 600) ? 600 : 300;
            s_cfg->default_color = (u->v5.default_color <= SCAN_COLOR_BW) ? (scan_color_t)u->v5.default_color : SCAN_COLOR_RGB;
            s_cfg->default_passthrough = (u->v5.default_passthrough != 0);
            s_cfg->auto_upload = (u->v5.auto_upload != 0);
            s_cfg->auto_eject = (u->v5.auto_eject != 0);
            blob_to_rule(&u->v5.btn_single, &s_cfg->btn_single);
            blob_to_rule(&u->v5.btn_double, &s_cfg->btn_double);
            blob_to_rule(&u->v5.btn_triple, &s_cfg->btn_triple);
            s_cfg->btn_dry_run = (u->v5.btn_dry_run != 0);
            s_cfg->btn_window_ms = clamp_btn_window(u->v5.btn_window_ms ? u->v5.btn_window_ms : 500);
        } else if (u && nvs_get_blob(h, "core4", &u->v4, &v4_len) == ESP_OK && v4_len == sizeof(u->v4) && u->v4.magic == 0x44363034UL) {
            memcpy(s_cfg->wifi_ssid, u->v4.wifi_ssid, sizeof(s_cfg->wifi_ssid));
            memcpy(s_cfg->wifi_pass, u->v4.wifi_pass, sizeof(s_cfg->wifi_pass));
            memcpy(s_cfg->ap_ssid, u->v4.ap_ssid, sizeof(s_cfg->ap_ssid));
            memcpy(s_cfg->ap_pass, u->v4.ap_pass, sizeof(s_cfg->ap_pass));
            memcpy(s_cfg->hostname, u->v4.hostname, sizeof(s_cfg->hostname));
            memcpy(s_cfg->upload_url, u->v4.upload_url, sizeof(s_cfg->upload_url));
            memcpy(s_cfg->auth_header, u->v4.auth_header, sizeof(s_cfg->auth_header));
            memcpy(s_cfg->auth_token, u->v4.auth_token, sizeof(s_cfg->auth_token));
            s_cfg->tls_skip_verify = (u->v4.tls_skip_verify != 0);
            s_cfg->default_side = (u->v4.default_side <= SCAN_SIDE_DUPLEX) ? (scan_side_t)u->v4.default_side : SCAN_SIDE_FRONT;
            s_cfg->default_dpi = (u->v4.default_dpi >= 600) ? 600 : 300;
            s_cfg->default_color = (u->v4.default_color <= SCAN_COLOR_BW) ? (scan_color_t)u->v4.default_color : SCAN_COLOR_RGB;
            s_cfg->default_passthrough = (u->v4.default_passthrough != 0);
            s_cfg->auto_upload = (u->v4.auto_upload != 0);
            s_cfg->auto_eject = (u->v4.auto_eject != 0);
            blob_to_rule(&u->v4.btn_single, &s_cfg->btn_single);
            blob_to_rule(&u->v4.btn_double, &s_cfg->btn_double);
            blob_to_rule(&u->v4.btn_triple, &s_cfg->btn_triple);
            s_cfg->btn_dry_run = (u->v4.btn_dry_run != 0);
            s_cfg->btn_window_ms = 500;
            ESP_LOGI(TAG, "Migrated v4 NVS config");
        } else if (u && nvs_get_blob(h, "core3", &u->v3, &v3_len) == ESP_OK && v3_len == sizeof(u->v3) && u->v3.magic == 0x44363033UL) {
            memcpy(s_cfg->wifi_ssid, u->v3.wifi_ssid, sizeof(s_cfg->wifi_ssid));
            memcpy(s_cfg->wifi_pass, u->v3.wifi_pass, sizeof(s_cfg->wifi_pass));
            memcpy(s_cfg->ap_ssid, u->v3.ap_ssid, sizeof(s_cfg->ap_ssid));
            memcpy(s_cfg->ap_pass, u->v3.ap_pass, sizeof(s_cfg->ap_pass));
            memcpy(s_cfg->hostname, u->v3.hostname, sizeof(s_cfg->hostname));
            memcpy(s_cfg->upload_url, u->v3.upload_url, sizeof(s_cfg->upload_url));
            memcpy(s_cfg->auth_header, u->v3.auth_header, sizeof(s_cfg->auth_header));
            memcpy(s_cfg->auth_token, u->v3.auth_token, sizeof(s_cfg->auth_token));
            s_cfg->tls_skip_verify = (u->v3.tls_skip_verify != 0);
            s_cfg->default_side = (u->v3.default_side <= SCAN_SIDE_DUPLEX) ? (scan_side_t)u->v3.default_side : SCAN_SIDE_FRONT;
            s_cfg->default_dpi = (u->v3.default_dpi >= 600) ? 600 : 300;
            s_cfg->default_color = (u->v3.default_color <= SCAN_COLOR_BW) ? (scan_color_t)u->v3.default_color : SCAN_COLOR_RGB;
            s_cfg->auto_upload = (u->v3.auto_upload != 0);
            s_cfg->auto_eject = (u->v3.auto_eject != 0);
            s_cfg->btn_single.action = (btn_action_t)u->v3.btn_single.action;
            s_cfg->btn_single.side = (scan_side_t)u->v3.btn_single.side;
            s_cfg->btn_single.dpi = u->v3.btn_single.dpi;
            s_cfg->btn_single.color = (scan_color_t)u->v3.btn_single.color;
            s_cfg->btn_double.action = (btn_action_t)u->v3.btn_double.action;
            s_cfg->btn_double.side = (scan_side_t)u->v3.btn_double.side;
            s_cfg->btn_double.dpi = u->v3.btn_double.dpi;
            s_cfg->btn_double.color = (scan_color_t)u->v3.btn_double.color;
            s_cfg->btn_triple.action = (btn_action_t)u->v3.btn_long.action;
            s_cfg->btn_triple.side = (scan_side_t)u->v3.btn_long.side;
            s_cfg->btn_triple.dpi = u->v3.btn_long.dpi;
            s_cfg->btn_triple.color = (scan_color_t)u->v3.btn_long.color;
            s_cfg->btn_dry_run = (u->v3.btn_dry_run != 0);
            ESP_LOGI(TAG, "Migrated v3 NVS config");
        }
        free(u);
        cfg_p4_blob_t p4 = {0};
        size_t p4_len = sizeof(p4);
        if (nvs_get_blob(h, "p4_cfg", &p4, &p4_len) == ESP_OK && p4_len >= 12 && p4_len <= sizeof(p4) && p4.magic == P4_MAGIC) {
            s_cfg->idle_remind_min = clamp_u16(p4.idle_remind_min, 0, 1440);
            s_cfg->outbound_only = (p4.outbound_only != 0);
            s_cfg->admin_timeout_min = clamp_u16(p4.admin_timeout_min ? p4.admin_timeout_min : 10, 1, 120);
            s_cfg->eject_per_blk = clamp_u16(p4.eject_per_blk, 0, 200);
            s_cfg->eject_extra_steps = clamp_u16(p4.eject_extra_steps, 0, 20000);
            s_cfg->trailing_blocks = clamp_u16(p4.trailing_blocks, 0, 400);
            s_cfg->eop_dark_blocks = clamp_u16(p4.eop_dark_blocks, 0, 50);
        }
        load_nvs_str(h, "ca_pem", s_cfg->tls_ca_pem, sizeof(s_cfg->tls_ca_pem));
        load_nvs_str(h, "cli_cert", s_cfg->tls_client_cert, sizeof(s_cfg->tls_client_cert));
        load_nvs_str(h, "cli_key", s_cfg->tls_client_key, sizeof(s_cfg->tls_client_key));
        nvs_close(h);
        ESP_LOGI(TAG, "Loaded config (ssid='%s', side=%s, dpi=%u, color=%s)",
                 s_cfg->wifi_ssid, app_config_side_str(s_cfg->default_side),
                 s_cfg->default_dpi, app_config_color_str(s_cfg->default_color));
    } else {
        xSemaphoreTake(s_mux, portMAX_DELAY);
        save_locked();
        xSemaphoreGive(s_mux);
    }
    return ESP_OK;
}

void app_config_get(app_config_t *out)
{
    if (!out || !s_cfg) return;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    memcpy(out, s_cfg, sizeof(*out));
    xSemaphoreGive(s_mux);
}

static void copy_json_str(cJSON *root, const char *key, char *dst, size_t dst_len, bool keep_if_empty)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsString(item) || !item->valuestring) return;
    if (keep_if_empty && item->valuestring[0] == '\0') return;
    snprintf(dst, dst_len, "%s", item->valuestring);
}

static void parse_side_json(cJSON *item, scan_side_t *out)
{
    if (cJSON_IsNumber(item) && item->valueint >= 0 && item->valueint <= SCAN_SIDE_DUPLEX) {
        *out = (scan_side_t)item->valueint;
    } else if (cJSON_IsString(item) && item->valuestring) {
        if (strcmp(item->valuestring, "back") == 0) *out = SCAN_SIDE_BACK;
        else if (strcmp(item->valuestring, "duplex") == 0) *out = SCAN_SIDE_DUPLEX;
        else if (strcmp(item->valuestring, "front") == 0) *out = SCAN_SIDE_FRONT;
    }
}

static void parse_color_json(cJSON *item, scan_color_t *out)
{
    if (cJSON_IsNumber(item) && item->valueint >= 0 && item->valueint <= SCAN_COLOR_BW) {
        *out = (scan_color_t)item->valueint;
    } else if (cJSON_IsString(item) && item->valuestring) {
        if (strcmp(item->valuestring, "gray") == 0) *out = SCAN_COLOR_GRAY;
        else if (strcmp(item->valuestring, "bw") == 0) *out = SCAN_COLOR_BW;
        else if (strcmp(item->valuestring, "color") == 0) *out = SCAN_COLOR_RGB;
    }
}

static void parse_btn_rule_json(cJSON *parent, const char *key, btn_rule_t *rule)
{
    cJSON *obj = cJSON_GetObjectItemCaseSensitive(parent, key);
    if (!cJSON_IsObject(obj)) return;
    cJSON *act = cJSON_GetObjectItemCaseSensitive(obj, "action");
    if (cJSON_IsString(act) && act->valuestring) {
        if (strcmp(act->valuestring, "none") == 0) rule->action = BTN_ACT_NONE;
        else if (strcmp(act->valuestring, "scan") == 0) rule->action = BTN_ACT_SCAN;
        else if (strcmp(act->valuestring, "eject") == 0) rule->action = BTN_ACT_EJECT;
        else if (strcmp(act->valuestring, "wifi_ap") == 0) rule->action = BTN_ACT_WIFI_AP;
    }
    parse_side_json(cJSON_GetObjectItemCaseSensitive(obj, "side"), &rule->side);
    cJSON *dpi = cJSON_GetObjectItemCaseSensitive(obj, "dpi");
    if (cJSON_IsNumber(dpi)) rule->dpi = (dpi->valueint >= 600) ? 600 : 300;
    parse_color_json(cJSON_GetObjectItemCaseSensitive(obj, "color"), &rule->color);
    cJSON *pt = cJSON_GetObjectItemCaseSensitive(obj, "passthrough");
    if (cJSON_IsBool(pt)) rule->passthrough = cJSON_IsTrue(pt);
}

static cJSON *btn_rule_to_json(const btn_rule_t *r)
{
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "action", app_config_btn_action_str(r->action));
    cJSON_AddStringToObject(obj, "side", app_config_side_str(r->side));
    cJSON_AddNumberToObject(obj, "dpi", r->dpi);
    cJSON_AddStringToObject(obj, "color", app_config_color_str(r->color));
    cJSON_AddBoolToObject(obj, "passthrough", r->passthrough);
    return obj;
}

esp_err_t app_config_update_json(const char *json_str, size_t len)
{
    if (!json_str || len == 0) return ESP_ERR_INVALID_ARG;
    cJSON *root = cJSON_ParseWithLength(json_str, len);
    if (!root) return ESP_ERR_INVALID_ARG;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    copy_json_str(root, "wifi_ssid", s_cfg->wifi_ssid, sizeof(s_cfg->wifi_ssid), false);
    copy_json_str(root, "wifi_pass", s_cfg->wifi_pass, sizeof(s_cfg->wifi_pass), true);
    copy_json_str(root, "ap_ssid", s_cfg->ap_ssid, sizeof(s_cfg->ap_ssid), true);
    copy_json_str(root, "ap_pass", s_cfg->ap_pass, sizeof(s_cfg->ap_pass), true);
    copy_json_str(root, "hostname", s_cfg->hostname, sizeof(s_cfg->hostname), true);
    copy_json_str(root, "upload_url", s_cfg->upload_url, sizeof(s_cfg->upload_url), false);
    copy_json_str(root, "auth_header", s_cfg->auth_header, sizeof(s_cfg->auth_header), false);
    copy_json_str(root, "auth_token", s_cfg->auth_token, sizeof(s_cfg->auth_token), true);
    copy_json_str(root, "tls_ca_pem", s_cfg->tls_ca_pem, sizeof(s_cfg->tls_ca_pem), false);
    copy_json_str(root, "tls_client_cert", s_cfg->tls_client_cert, sizeof(s_cfg->tls_client_cert), false);
    copy_json_str(root, "tls_client_key", s_cfg->tls_client_key, sizeof(s_cfg->tls_client_key), true);

    cJSON *clear_tok = cJSON_GetObjectItemCaseSensitive(root, "clear_auth_token");
    if (cJSON_IsBool(clear_tok) && cJSON_IsTrue(clear_tok)) s_cfg->auth_token[0] = '\0';

    cJSON *clear_key = cJSON_GetObjectItemCaseSensitive(root, "clear_client_key");
    if (cJSON_IsBool(clear_key) && cJSON_IsTrue(clear_key)) s_cfg->tls_client_key[0] = '\0';

    cJSON *skip = cJSON_GetObjectItemCaseSensitive(root, "tls_skip_verify");
    if (cJSON_IsBool(skip)) s_cfg->tls_skip_verify = cJSON_IsTrue(skip);

    cJSON *au = cJSON_GetObjectItemCaseSensitive(root, "auto_upload");
    if (cJSON_IsBool(au)) s_cfg->auto_upload = cJSON_IsTrue(au);

    cJSON *ae = cJSON_GetObjectItemCaseSensitive(root, "auto_eject");
    if (cJSON_IsBool(ae)) s_cfg->auto_eject = cJSON_IsTrue(ae);

    parse_side_json(cJSON_GetObjectItemCaseSensitive(root, "default_side"), &s_cfg->default_side);

    cJSON *dd = cJSON_GetObjectItemCaseSensitive(root, "default_dpi");
    if (cJSON_IsNumber(dd)) {
        s_cfg->default_dpi = (dd->valueint >= 600) ? 600 : 300;
    }

    parse_color_json(cJSON_GetObjectItemCaseSensitive(root, "default_color"), &s_cfg->default_color);
    cJSON *dpt = cJSON_GetObjectItemCaseSensitive(root, "default_passthrough");
    if (cJSON_IsBool(dpt)) s_cfg->default_passthrough = cJSON_IsTrue(dpt);
    parse_btn_rule_json(root, "btn_single", &s_cfg->btn_single);
    parse_btn_rule_json(root, "btn_double", &s_cfg->btn_double);
    parse_btn_rule_json(root, "btn_triple", &s_cfg->btn_triple);

    cJSON *dry = cJSON_GetObjectItemCaseSensitive(root, "btn_dry_run");
    if (cJSON_IsBool(dry)) s_cfg->btn_dry_run = cJSON_IsTrue(dry);

    cJSON *bw = cJSON_GetObjectItemCaseSensitive(root, "btn_window_ms");
    if (cJSON_IsNumber(bw)) s_cfg->btn_window_ms = clamp_btn_window(bw->valueint);

    cJSON *irm = cJSON_GetObjectItemCaseSensitive(root, "idle_remind_min");
    if (cJSON_IsNumber(irm)) s_cfg->idle_remind_min = clamp_u16(irm->valueint, 0, 1440);

    cJSON *ob = cJSON_GetObjectItemCaseSensitive(root, "outbound_only");
    if (cJSON_IsBool(ob)) s_cfg->outbound_only = cJSON_IsTrue(ob);

    cJSON *atm = cJSON_GetObjectItemCaseSensitive(root, "admin_timeout_min");
    if (cJSON_IsNumber(atm)) s_cfg->admin_timeout_min = clamp_u16(atm->valueint, 1, 120);

    cJSON *epb = cJSON_GetObjectItemCaseSensitive(root, "eject_per_blk");
    if (cJSON_IsNumber(epb)) s_cfg->eject_per_blk = clamp_u16(epb->valueint, 0, 200);

    cJSON *ees = cJSON_GetObjectItemCaseSensitive(root, "eject_extra_steps");
    if (cJSON_IsNumber(ees)) s_cfg->eject_extra_steps = clamp_u16(ees->valueint, 0, 20000);

    cJSON *tb = cJSON_GetObjectItemCaseSensitive(root, "trailing_blocks");
    if (cJSON_IsNumber(tb)) s_cfg->trailing_blocks = clamp_u16(tb->valueint, 0, 400);

    cJSON *edb = cJSON_GetObjectItemCaseSensitive(root, "eop_dark_blocks");
    if (cJSON_IsNumber(edb)) s_cfg->eop_dark_blocks = clamp_u16(edb->valueint, 0, 50);

    esp_err_t err = save_locked();
    xSemaphoreGive(s_mux);
    cJSON_Delete(root);
    return err;
}

esp_err_t app_config_set_wifi(const char *ssid, const char *pass)
{
    if (!ssid) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    snprintf(s_cfg->wifi_ssid, sizeof(s_cfg->wifi_ssid), "%s", ssid);
    snprintf(s_cfg->wifi_pass, sizeof(s_cfg->wifi_pass), "%s", pass ? pass : "");
    esp_err_t err = save_locked();
    xSemaphoreGive(s_mux);
    return err;
}

esp_err_t app_config_set_upload(const char *url, const char *auth_header, const char *auth_token, bool skip_verify)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (url) snprintf(s_cfg->upload_url, sizeof(s_cfg->upload_url), "%s", url);
    if (auth_header) snprintf(s_cfg->auth_header, sizeof(s_cfg->auth_header), "%s", auth_header);
    if (auth_token) snprintf(s_cfg->auth_token, sizeof(s_cfg->auth_token), "%s", auth_token);
    s_cfg->tls_skip_verify = skip_verify;
    esp_err_t err = save_locked();
    xSemaphoreGive(s_mux);
    return err;
}

char *app_config_to_json(void)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    cJSON_AddStringToObject(root, "wifi_ssid", s_cfg->wifi_ssid);
    cJSON_AddBoolToObject(root, "wifi_pass_set", s_cfg->wifi_pass[0] != '\0');
    cJSON_AddStringToObject(root, "ap_ssid", s_cfg->ap_ssid);
    cJSON_AddStringToObject(root, "hostname", s_cfg->hostname);
    cJSON_AddStringToObject(root, "upload_url", s_cfg->upload_url);
    cJSON_AddStringToObject(root, "auth_header", s_cfg->auth_header);
    cJSON_AddBoolToObject(root, "auth_token_set", s_cfg->auth_token[0] != '\0');
    cJSON_AddBoolToObject(root, "tls_skip_verify", s_cfg->tls_skip_verify);
    cJSON_AddStringToObject(root, "tls_ca_pem", s_cfg->tls_ca_pem);
    cJSON_AddStringToObject(root, "tls_client_cert", s_cfg->tls_client_cert);
    cJSON_AddBoolToObject(root, "tls_client_key_set", s_cfg->tls_client_key[0] != '\0');
    cJSON_AddStringToObject(root, "default_side", app_config_side_str(s_cfg->default_side));
    cJSON_AddNumberToObject(root, "default_dpi", s_cfg->default_dpi);
    cJSON_AddStringToObject(root, "default_color", app_config_color_str(s_cfg->default_color));
    cJSON_AddBoolToObject(root, "default_passthrough", s_cfg->default_passthrough);
    cJSON_AddBoolToObject(root, "auto_upload", s_cfg->auto_upload);
    cJSON_AddBoolToObject(root, "auto_eject", s_cfg->auto_eject);
    cJSON_AddItemToObject(root, "btn_single", btn_rule_to_json(&s_cfg->btn_single));
    cJSON_AddItemToObject(root, "btn_double", btn_rule_to_json(&s_cfg->btn_double));
    cJSON_AddItemToObject(root, "btn_triple", btn_rule_to_json(&s_cfg->btn_triple));
    cJSON_AddBoolToObject(root, "btn_dry_run", s_cfg->btn_dry_run);
    cJSON_AddNumberToObject(root, "btn_window_ms", s_cfg->btn_window_ms);
    cJSON_AddNumberToObject(root, "idle_remind_min", s_cfg->idle_remind_min);
    cJSON_AddBoolToObject(root, "outbound_only", s_cfg->outbound_only);
    cJSON_AddNumberToObject(root, "admin_timeout_min", s_cfg->admin_timeout_min);
    cJSON_AddNumberToObject(root, "eject_per_blk", s_cfg->eject_per_blk);
    cJSON_AddNumberToObject(root, "eject_extra_steps", s_cfg->eject_extra_steps);
    cJSON_AddNumberToObject(root, "trailing_blocks", s_cfg->trailing_blocks);
    cJSON_AddNumberToObject(root, "eop_dark_blocks", s_cfg->eop_dark_blocks);
    xSemaphoreGive(s_mux);

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

esp_err_t app_config_reset(void)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    set_defaults_locked();
    esp_err_t err = save_locked();
    xSemaphoreGive(s_mux);
    return err;
}

uint16_t app_config_get_btn_window_ms(void)
{
    if (!s_cfg || !s_mux) return 500;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    uint16_t ms = s_cfg->btn_window_ms ? s_cfg->btn_window_ms : 500;
    xSemaphoreGive(s_mux);
    return ms;
}
