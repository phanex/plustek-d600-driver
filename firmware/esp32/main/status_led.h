/*
 * status_led.h — Practical status LED feedback for Plustek D600 appliance.
 */

#ifndef STATUS_LED_H
#define STATUS_LED_H

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LED_PAT_BOOT = 0,
    LED_PAT_IDLE,         /* USB + Wi-Fi OK, waiting for paper (dim white) */
    LED_PAT_READY,        /* Paper clamped + server connection verified (solid green) */
    LED_PAT_BUSY,         /* Biting / Scanning / Uploading / Ejecting */
    LED_PAT_ADMIN_AP,     /* Setup / SoftAP / On-demand Admin UI active */
    LED_PAT_ERROR,        /* USB disconnected, Wi-Fi down, or server unreachable */
    LED_PAT_IDLE_REMIND,  /* Idle timeout reached: remind user to power off */
} led_pattern_t;

esp_err_t status_led_init(void);
void status_led_set_pattern(led_pattern_t pat);
void status_led_flash_result(bool ok);

#ifdef __cplusplus
}
#endif

#endif /* STATUS_LED_H */
