/*
 * status_led.c — WS2812 (RMT) or single-GPIO status LED driver.
 */

#include "status_led.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#if CONFIG_D600_LED_ENABLE
#if CONFIG_D600_LED_WS2812
#include "driver/rmt_tx.h"
#else
#include "driver/gpio.h"
#endif
#endif

static const char *TAG = "status_led";

static volatile led_pattern_t s_pattern = LED_PAT_BOOT;
static volatile int64_t s_flash_until_us = 0;
static volatile uint8_t s_flash_r = 0;
static volatile uint8_t s_flash_g = 255;
static volatile uint8_t s_flash_b = 0;
static volatile uint8_t s_blink_count = 0;
static volatile int64_t s_blink_start_us = 0;

#if CONFIG_D600_LED_ENABLE && CONFIG_D600_LED_WS2812
static rmt_channel_handle_t s_rmt_chan = NULL;
static rmt_encoder_handle_t s_rmt_enc = NULL;

static esp_err_t ws2812_init(void)
{
    rmt_tx_channel_config_t tx_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .gpio_num = CONFIG_D600_LED_GPIO,
        .mem_block_symbols = 64,
        .resolution_hz = 10000000, /* 10 MHz -> 100 ns/tick */
        .trans_queue_depth = 4,
    };
    esp_err_t err = rmt_new_tx_channel(&tx_cfg, &s_rmt_chan);
    if (err != ESP_OK) return err;

    rmt_bytes_encoder_config_t enc_cfg = {
        .bit0 = { .level0 = 1, .duration0 = 4, .level1 = 0, .duration1 = 9 }, /* 0.4us / 0.9us */
        .bit1 = { .level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 4 }, /* 0.9us / 0.4us */
        .flags.msb_first = 1,
    };
    err = rmt_new_bytes_encoder(&enc_cfg, &s_rmt_enc);
    if (err != ESP_OK) return err;

    return rmt_enable(s_rmt_chan);
}

static void led_write_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_rmt_chan || !s_rmt_enc) return;
    uint16_t scale = CONFIG_D600_LED_BRIGHTNESS;
    uint8_t grb[3] = {
        (uint8_t)((g * scale) / 255U),
        (uint8_t)((r * scale) / 255U),
        (uint8_t)((b * scale) / 255U),
    };
    rmt_transmit_config_t tx_cfg = { .loop_count = 0 };
    if (rmt_transmit(s_rmt_chan, s_rmt_enc, grb, sizeof(grb), &tx_cfg) == ESP_OK) {
        rmt_tx_wait_all_done(s_rmt_chan, pdMS_TO_TICKS(20));
    }
}
#elif CONFIG_D600_LED_ENABLE
static void led_write_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    bool on = (r > 0 || g > 0 || b > 0);
    int level = CONFIG_D600_LED_ACTIVE_LOW ? (on ? 0 : 1) : (on ? 1 : 0);
    gpio_set_level(CONFIG_D600_LED_GPIO, level);
}
#endif

#if CONFIG_D600_LED_ENABLE
static void status_led_task(void *arg)
{
    (void)arg;
    uint32_t tick = 0;
    while (true) {
        int64_t now_us = esp_timer_get_time();
        uint8_t r = 0, g = 0, b = 0;

        uint8_t bc = s_blink_count;
        if (bc > 0) {
            int64_t elapsed_ms = (now_us - s_blink_start_us) / 1000LL;
            int64_t total_ms = (int64_t)bc * 180LL;
            if (elapsed_ms >= 0 && elapsed_ms < total_ms) {
                if ((elapsed_ms % 180LL) < 90LL) {
                    r = 255; g = 255; b = 255;
                }
                led_write_rgb(r, g, b);
                vTaskDelay(pdMS_TO_TICKS(30));
                continue;
            }
            s_blink_count = 0;
        }

        if (now_us < s_flash_until_us) {
            r = s_flash_r;
            g = s_flash_g;
            b = s_flash_b;
        } else {
            switch (s_pattern) {
                case LED_PAT_BOOT:
                    r = 40; g = 40; b = 60;
                    break;
                case LED_PAT_IDLE:
                    r = 45; g = 45; b = 45;
                    break;
                case LED_PAT_READY:
                    r = 0; g = 220; b = 20;
                    break;
                case LED_PAT_SCANNING: {
                    bool on = ((tick / 3U) % 2U) == 0U; /* ~150ms blue blink */
                    if (on) { r = 20; g = 110; b = 255; }
                    break;
                }
                case LED_PAT_UPLOADING: {
                    bool on = ((tick / 2U) % 2U) == 0U; /* ~100ms violet blink */
                    if (on) { r = 180; g = 40; b = 255; }
                    break;
                }
                case LED_PAT_SERVER_WARN: {
                    /* Double amber blink every 2.0s (40 ticks) */
                    uint32_t p = tick % 40U;
                    if (p < 3U || (p >= 6U && p < 9U)) {
                        r = 255; g = 160; b = 0;
                    }
                    break;
                }
                case LED_PAT_ADMIN_AP: {
                    /* Smooth purple pulse (~2s period) — distinct from amber server warn */
                    uint32_t phase = tick % 40U;
                    uint32_t tri = (phase < 20U) ? phase : (40U - phase);
                    uint8_t v = (uint8_t)(25U + tri * 11U);
                    r = (uint8_t)(v * 0.65f); g = (uint8_t)(v * 0.15f); b = v;
                    break;
                }
                case LED_PAT_ERROR: {
                    /* Double red blink every 1.6s (32 ticks) */
                    uint32_t p = tick % 32U;
                    if (p < 3U || (p >= 6U && p < 9U)) {
                        r = 255; g = 0; b = 0;
                    }
                    break;
                }
                case LED_PAT_IDLE_REMIND: {
                    /* Slow warm amber-white beacon every 4s (80 ticks) */
                    uint32_t p = tick % 80U;
                    if (p < 2U || (p >= 5U && p < 7U)) {
                        r = 255; g = 140; b = 20;
                    }
                    break;
                }
                case LED_PAT_BOOT_HOLD_AP: {
                    /* Fast purple blink while holding BOOT 3..10 s */
                    if ((tick / 2U) % 2U == 0U) {
                        r = 160; g = 40; b = 255;
                    }
                    break;
                }
                case LED_PAT_BOOT_HOLD_RESET: {
                    /* Rapid red blink while holding BOOT >= 10 s */
                    if ((tick % 2U) == 0U) {
                        r = 255; g = 0; b = 0;
                    }
                    break;
                }
            }
        }

        led_write_rgb(r, g, b);
        tick++;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
#endif

esp_err_t status_led_init(void)
{
#if !CONFIG_D600_LED_ENABLE
    ESP_LOGI(TAG, "Status LED disabled by Kconfig");
    return ESP_OK;
#else
#if CONFIG_D600_LED_WS2812
    esp_err_t err = ws2812_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "WS2812 RMT init failed (%s) on GPIO%d", esp_err_to_name(err), CONFIG_D600_LED_GPIO);
        return err;
    }
    ESP_LOGI(TAG, "WS2812 status LED initialized on GPIO%d (brightness=%d)",
             CONFIG_D600_LED_GPIO, CONFIG_D600_LED_BRIGHTNESS);
#else
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << CONFIG_D600_LED_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    ESP_LOGI(TAG, "GPIO status LED initialized on GPIO%d", CONFIG_D600_LED_GPIO);
#endif
    xTaskCreatePinnedToCore(status_led_task, "status_led", 2048, NULL, 2, NULL, 0);
    return ESP_OK;
#endif
}

void status_led_set_pattern(led_pattern_t pat)
{
    s_pattern = pat;
}

void status_led_flash_result(bool ok)
{
    s_flash_r = ok ? 0 : 255;
    s_flash_g = ok ? 255 : 0;
    s_flash_b = 0;
    s_flash_until_us = esp_timer_get_time() + (ok ? 1500000LL : 3000000LL);
}

void status_led_flash_warn(void)
{
    s_flash_r = 255;
    s_flash_g = 160;
    s_flash_b = 0;
    s_flash_until_us = esp_timer_get_time() + 300000LL;
}

void status_led_pulse_white(void)
{
    s_flash_r = 255;
    s_flash_g = 255;
    s_flash_b = 255;
    s_flash_until_us = esp_timer_get_time() + 70000LL;
}

void status_led_blink_clicks(uint8_t count)
{
    if (count == 0) return;
    if (count > 5) count = 5;
    s_blink_start_us = esp_timer_get_time();
    s_blink_count = count;
}
