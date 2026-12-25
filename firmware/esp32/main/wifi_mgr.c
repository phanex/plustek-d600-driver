/*
 * wifi_mgr.c — Wi-Fi Station + automatic SoftAP fallback manager.
 */

#include "wifi_mgr.h"
#include "app_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "wifi_mgr";

static esp_netif_t *s_sta_netif = NULL;
static esp_netif_t *s_ap_netif = NULL;
static SemaphoreHandle_t s_mux = NULL;

static wifi_mgr_status_t s_st = {0};
static int64_t s_sta_disconnected_since_us = 0;
static bool s_started = false;
static bool s_mdns_started = false;

static void start_or_update_mdns(const char *hostname)
{
    const char *hn = (hostname && hostname[0]) ? hostname : "d600-scanner";
    if (!s_mdns_started) {
        if (mdns_init() != ESP_OK) {
            ESP_LOGW(TAG, "mdns_init failed");
            return;
        }
        s_mdns_started = true;
        mdns_instance_name_set("Plustek D600 Scanner");
        mdns_service_add("Plustek D600", "_http", "_tcp", 80, NULL, 0);
    }
    if (mdns_hostname_set(hn) == ESP_OK) {
        ESP_LOGI(TAG, "mDNS ready: http://%s.local/", hn);
    }
}

static void enable_ap_if_needed(const app_config_t *cfg)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    bool already_active = s_st.ap_active;
    xSemaphoreGive(s_mux);
    if (already_active) {
        return;
    }

    wifi_config_t ap_cfg = {0};
    const char *ap_name = cfg->ap_ssid[0] ? cfg->ap_ssid : "D600-Scanner";
    size_t ap_len = strnlen(ap_name, sizeof(ap_cfg.ap.ssid));
    memcpy(ap_cfg.ap.ssid, ap_name, ap_len);
    ap_cfg.ap.ssid_len = (uint8_t)ap_len;
    ap_cfg.ap.channel = 6;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.pmf_cfg.capable = true;
    ap_cfg.ap.pmf_cfg.required = false;
    if (strlen(cfg->ap_pass) >= 8) {
        size_t plen = strnlen(cfg->ap_pass, sizeof(ap_cfg.ap.password) - 1);
        memcpy(ap_cfg.ap.password, cfg->ap_pass, plen);
        ap_cfg.ap.authmode = WIFI_AUTH_WPA_WPA2_PSK;
    } else {
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    }

    ESP_LOGI(TAG, "Enabling fallback SoftAP SSID='%s' (http://192.168.4.1/)", ap_name);
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);

    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_st.ap_active = true;
    snprintf(s_st.ap_ip, sizeof(s_st.ap_ip), "192.168.4.1");
    xSemaphoreGive(s_mux);
}

static void disable_ap(void)
{
    wifi_mode_t mode = WIFI_MODE_NULL;
    esp_wifi_get_mode(&mode);
    if (mode == WIFI_MODE_APSTA) {
        ESP_LOGI(TAG, "STA connected; disabling SoftAP to maximize Wi-Fi scan throughput");
        esp_wifi_set_mode(WIFI_MODE_STA);
        xSemaphoreTake(s_mux, portMAX_DELAY);
        s_st.ap_active = false;
        xSemaphoreGive(s_mux);
    }
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) {
            app_config_t *cfg = calloc(1, sizeof(app_config_t));
            if (cfg) {
                app_config_get(cfg);
                if (cfg->wifi_ssid[0] != '\0') {
                    esp_wifi_connect();
                }
                free(cfg);
            }
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            xSemaphoreTake(s_mux, portMAX_DELAY);
            s_st.sta_connected = false;
            s_st.sta_ip[0] = '\0';
            s_st.rssi = 0;
            if (s_sta_disconnected_since_us == 0) {
                s_sta_disconnected_since_us = esp_timer_get_time();
            }
            xSemaphoreGive(s_mux);

            app_config_t *cfg = calloc(1, sizeof(app_config_t));
            if (cfg) {
                app_config_get(cfg);
                if (cfg->wifi_ssid[0] != '\0') {
                    esp_wifi_connect();
                }
                free(cfg);
            }
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        xSemaphoreTake(s_mux, portMAX_DELAY);
        s_st.sta_connected = true;
        s_sta_disconnected_since_us = 0;
        snprintf(s_st.sta_ip, sizeof(s_st.sta_ip), IPSTR, IP2STR(&ev->ip_info.ip));
        xSemaphoreGive(s_mux);
        ESP_LOGI(TAG, "Wi-Fi STA GOT IP: http://%s/", s_st.sta_ip);
        {
            app_config_t *cfg = calloc(1, sizeof(app_config_t));
            if (cfg) {
                app_config_get(cfg);
                start_or_update_mdns(cfg->hostname);
                free(cfg);
            } else {
                start_or_update_mdns("d600-scanner");
            }
        }
        disable_ap();
    }
}

static void wifi_watchdog_task(void *arg)
{
    (void)arg;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(3000));
        xSemaphoreTake(s_mux, portMAX_DELAY);
        bool sta_ok = s_st.sta_connected;
        int64_t disc_us = s_sta_disconnected_since_us;
        bool ap_on = s_st.ap_active;
        xSemaphoreGive(s_mux);

        if (sta_ok) {
            wifi_ap_record_t ap_rec;
            if (esp_wifi_sta_get_ap_info(&ap_rec) == ESP_OK) {
                xSemaphoreTake(s_mux, portMAX_DELAY);
                s_st.rssi = ap_rec.rssi;
                xSemaphoreGive(s_mux);
            }
        } else if (!ap_on && disc_us > 0 && (esp_timer_get_time() - disc_us) > 15000000LL) {
            app_config_t *cfg = calloc(1, sizeof(app_config_t));
            if (cfg) {
                app_config_get(cfg);
                enable_ap_if_needed(cfg);
                free(cfg);
            }
        }
    }
}

esp_err_t wifi_mgr_init(void)
{
    s_mux = xSemaphoreCreateMutex();
    if (!s_mux) return ESP_ERR_NO_MEM;

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "esp_netif_init");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");

    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wcfg), TAG, "esp_wifi_init");

    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL, NULL),
                        TAG, "reg wifi evt");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL, NULL),
                        TAG, "reg ip evt");

    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    if (!cfg) return ESP_ERR_NO_MEM;
    app_config_get(cfg);

    if (cfg->hostname[0] && s_sta_netif) {
        esp_netif_set_hostname(s_sta_netif, cfg->hostname);
    }
    if (s_mdns_started) {
        start_or_update_mdns(cfg->hostname);
    }

    wifi_config_t sta_cfg = {0};
    if (cfg->wifi_ssid[0] != '\0') {
        size_t slen = strnlen(cfg->wifi_ssid, sizeof(sta_cfg.sta.ssid));
        size_t plen = strnlen(cfg->wifi_pass, sizeof(sta_cfg.sta.password) - 1);
        memcpy(sta_cfg.sta.ssid, cfg->wifi_ssid, slen);
        memcpy(sta_cfg.sta.password, cfg->wifi_pass, plen);
        sta_cfg.sta.threshold.authmode = cfg->wifi_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
        s_sta_disconnected_since_us = esp_timer_get_time();
        xSemaphoreTake(s_mux, portMAX_DELAY);
        snprintf(s_st.ssid, sizeof(s_st.ssid), "%s", cfg->wifi_ssid);
        xSemaphoreGive(s_mux);
    } else {
        enable_ap_if_needed(cfg);
    }

    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "esp_wifi_start");
    /* Disable modem sleep so TLS scan uploads sustain full Wi-Fi throughput */
    esp_wifi_set_ps(WIFI_PS_NONE);
    s_started = true;
    free(cfg);

    xTaskCreatePinnedToCore(wifi_watchdog_task, "wifi_wd", 3072, NULL, 3, NULL, 0);
    return ESP_OK;
}

void wifi_mgr_reconnect(void)
{
    if (!s_started) return;
    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    if (!cfg) return;
    app_config_get(cfg);

    if (cfg->hostname[0] && s_sta_netif) {
        esp_netif_set_hostname(s_sta_netif, cfg->hostname);
    }
    if (s_mdns_started) {
        start_or_update_mdns(cfg->hostname);
    }

    esp_wifi_disconnect();
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_st.sta_connected = false;
    s_st.sta_ip[0] = '\0';
    snprintf(s_st.ssid, sizeof(s_st.ssid), "%s", cfg->wifi_ssid);
    s_sta_disconnected_since_us = esp_timer_get_time();
    xSemaphoreGive(s_mux);

    if (cfg->wifi_ssid[0] != '\0') {
        wifi_config_t sta_cfg = {0};
        size_t slen = strnlen(cfg->wifi_ssid, sizeof(sta_cfg.sta.ssid));
        size_t plen = strnlen(cfg->wifi_pass, sizeof(sta_cfg.sta.password) - 1);
        memcpy(sta_cfg.sta.ssid, cfg->wifi_ssid, slen);
        memcpy(sta_cfg.sta.password, cfg->wifi_pass, plen);
        sta_cfg.sta.threshold.authmode = cfg->wifi_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        xSemaphoreTake(s_mux, portMAX_DELAY);
        bool ap_on = s_st.ap_active;
        xSemaphoreGive(s_mux);
        esp_wifi_set_mode(ap_on ? WIFI_MODE_APSTA : WIFI_MODE_STA);
        esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
        esp_wifi_connect();
    } else {
        enable_ap_if_needed(cfg);
    }
    free(cfg);
}

void wifi_mgr_force_ap(void)
{
    if (!s_started) return;
    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    if (!cfg) return;
    app_config_get(cfg);
    enable_ap_if_needed(cfg);
    free(cfg);
}

void wifi_mgr_exit_admin(void)
{
    if (!s_started) return;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    bool sta_ok = s_st.sta_connected;
    xSemaphoreGive(s_mux);
    if (sta_ok) {
        disable_ap();
    }
}

void wifi_mgr_get_status(wifi_mgr_status_t *out)
{
    if (!out || !s_mux) return;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    memcpy(out, &s_st, sizeof(*out));
    xSemaphoreGive(s_mux);
}
