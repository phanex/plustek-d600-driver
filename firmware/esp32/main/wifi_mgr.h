/*
 * wifi_mgr.h — Wi-Fi Station + SoftAP fallback manager for ESP32-S3.
 */

#ifndef WIFI_MGR_H
#define WIFI_MGR_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool    sta_connected;
    bool    ap_active;
    int8_t  rssi;
    char    ssid[33];
    char    sta_ip[16];
    char    ap_ip[16];
} wifi_mgr_status_t;

esp_err_t wifi_mgr_init(void);
void wifi_mgr_reconnect(void);
void wifi_mgr_force_ap(void);
void wifi_mgr_exit_admin(void);
void wifi_mgr_get_status(wifi_mgr_status_t *out);

#ifdef __cplusplus
}
#endif

#endif /* WIFI_MGR_H */
