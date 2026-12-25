/*
 * status_led.h — Practical WS2812/GPIO status LED feedback for Plustek D600 appliance.
 */

#ifndef STATUS_LED_H
#define STATUS_LED_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LED_PAT_BOOT = 0,
    LED_PAT_IDLE,            /* USB + Wi-Fi OK, waiting for paper (dim white) */
    LED_PAT_READY,           /* Paper clamped + server OK (solid green) */
    LED_PAT_SCANNING,        /* Biting / Scanning / Ejecting (fast blue blink) */
    LED_PAT_UPLOADING,       /* Uploading stream to server (fast violet blink) */
    LED_PAT_SERVER_WARN,     /* USB + Wi-Fi OK, server unreachable (double amber blink) */
    LED_PAT_ADMIN_AP,        /* Admin Web UI / SoftAP active (smooth purple pulse) */
    LED_PAT_ERROR,           /* USB disconnected, Wi-Fi down, or scan error (double red blink) */
    LED_PAT_IDLE_REMIND,     /* Idle timeout reached: remind user to power off */
    LED_PAT_BOOT_HOLD_AP,    /* Holding BOOT 3..10 s: release to open Admin AP */
    LED_PAT_BOOT_HOLD_RESET, /* Holding BOOT >= 10 s: factory reset imminent */
} led_pattern_t;

esp_err_t status_led_init(void);
void status_led_set_pattern(led_pattern_t pat);
void status_led_flash_result(bool ok);
void status_led_flash_warn(void);
void status_led_pulse_white(void);
void status_led_blink_clicks(uint8_t count);

#ifdef __cplusplus
}
#endif

#endif /* STATUS_LED_H */
