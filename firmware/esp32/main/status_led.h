/*
 * status_led.h — Clean WS2812/GPIO status LED feedback for Plustek D600 appliance.
 *
 * Principle: solid/breathing colors show steady state; short blinks show one-shot events.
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
    LED_PAT_OFFLINE_READY,        /* USB + Wi-Fi OK, server unreachable (dim white solid) */
    LED_PAT_ONLINE_READY,         /* USB + Wi-Fi + server OK (green solid) */
    LED_PAT_BUSY,                 /* Scanning / ejecting / uploading (smooth blue pulse — do not power off) */
    LED_PAT_ADMIN_AP,             /* Setup AP active (smooth purple pulse) */
    LED_PAT_ERROR,                /* USB disconnected, Wi-Fi lost, or hardware error (double red blink) */
    LED_PAT_IDLE_REMIND_ONLINE,   /* Idle reminder, server online (calm green <-> white breathing) */
    LED_PAT_IDLE_REMIND_OFFLINE,  /* Idle reminder, server offline (calm white breathing) */
    LED_PAT_BOOT_HOLD_AP,         /* Holding BOOT 3..10 s (fast purple blink) */
    LED_PAT_BOOT_HOLD_RESET,      /* Holding BOOT >= 10 s (rapid red blink) */
} led_pattern_t;

esp_err_t status_led_init(void);
void status_led_set_pattern(led_pattern_t pat);
void status_led_flash_result(bool ok);      /* OK: 3x fast green; Fail: 3x fast red */
void status_led_flash_clamped(void);        /* Paper clamped: 2x short blue */
void status_led_flash_removed(void);        /* Paper removed: 1x short yellow */
void status_led_flash_warn(void);           /* Ignored action (no paper): short amber */
void status_led_pulse_white(void);          /* Immediate click acknowledgement */
void status_led_blink_clicks(uint8_t count);/* Confirmed 1/2/3x gesture count */

#ifdef __cplusplus
}
#endif

#endif /* STATUS_LED_H */
