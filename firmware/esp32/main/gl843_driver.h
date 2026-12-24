/*
 * gl843_driver.h — ESP32-S3 USB Host Driver for Plustek MobileOffice D600 (GL843)
 * Strictly aligned with docs/HARDWARE_SSOT.md and driver/d600_driver.py.
 */

#ifndef GL843_DRIVER_H
#define GL843_DRIVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "gl843_regmap.h"
#include "gl843_sequences.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Callback invoked for each acquired scan block (pix_len + st_len bytes).
 * Return false to abort the scan early.
 */
typedef bool (*gl843_block_cb_t)(uint32_t block_idx, const uint8_t *pix_data, size_t pix_len,
                                 const uint8_t *st_data, size_t st_len, void *user_ctx);

/**
 * Install the ESP-IDF USB Host Library and start USB daemon/client tasks.
 */
esp_err_t gl843_host_init(void);

/**
 * Block until the Plustek D600 (0x07B3:0x0C27) is enumerated and claimed.
 */
esp_err_t gl843_wait_connected(uint32_t timeout_ms);

/**
 * Check whether the scanner is currently connected and claimed.
 */
bool gl843_is_connected(void);

/**
 * Log USB OTG root port hardware state (HPRT0 line status, connect, power) for bring-up diagnostics.
 */
void gl843_log_port_diag(void);

/**
 * Low-level GL843 USB primitives (matching HARDWARE_SSOT.md).
 */
esp_err_t gl843_ctrl_out(uint8_t bReq, uint16_t wVal, uint16_t wIdx, const uint8_t *data, uint16_t len);
esp_err_t gl843_ctrl_in(uint8_t bReq, uint16_t wVal, uint16_t wIdx, uint8_t *data, uint16_t len, size_t *actual_len);
esp_err_t gl843_read_ext(uint16_t bank, uint8_t *val);
esp_err_t gl843_write_indirect(uint8_t addr);
esp_err_t gl843_read_indirect(uint8_t *val);
esp_err_t gl843_poll_status_reg(uint8_t *val);
esp_err_t gl843_bulk_out(const uint8_t *data, size_t len, uint32_t timeout_ms);
esp_err_t gl843_bulk_in_exact(uint8_t *buf, size_t expected_len, uint32_t timeout_ms, size_t *actual_len);

/**
 * Safe stop writes: 0x7E=0 (GPOLED), 0x5B=0 (MTRTBL/GMMADDR hi),
 * 0x02=0 (MTRPWR off, ACDCDIS stays 0), 0x01=0xA2 (SCAN off),
 * 0x6C=0x12 / 0xA6=0x08 (GPIO sensor arm state).
 * NOTE: this does not abort an autonomous GL843 buffer-full
 * backtracking sequencer already in progress.
 */
esp_err_t gl843_safe_stop(void);

/**
 * Write up to 8 register pairs ({reg, value, reg, value, ...}) in one
 * 0x0083 block write. Used for pre-start FS overrides / experiments.
 */
esp_err_t gl843_write_reg_pairs(const uint8_t *pairs, size_t npairs);

/**
 * Configure up to 8 register pairs applied inside gl843_replay_pre_stream()
 * immediately BEFORE the scan-enable write (0x01 = 0xA3/0xB3) and 0x0F = 0x01.
 * Passing npairs = 0 clears overrides.
 */
void gl843_set_pre_scan_overrides(const uint8_t *pairs, size_t npairs);

/**
 * GL843 software reset (Reg 0x0E SCANRESET = 0x01): re-initialises lamp,
 * motor, control registers and internal circuit, but not DRAM tables
 * (gamma/shading/slope). Caller must re-arm sensors afterwards.
 */
esp_err_t gl843_scan_reset(void);

/**
 * Power optical paper sensor GPIOs (Reg 0x6B..0xA6) for Reg 0x41 polling.
 */
esp_err_t gl843_arm_sensors(void);

/**
 * Execute verified 512-byte roller paper bite sequence immediately.
 */
esp_err_t gl843_execute_bite(void);

/**
 * Power optical paper sensor GPIOs, wait for slot clear if needed, wait for
 * fresh paper insertion (Reg 0x41 bit 3 == 0), sleep 718 ms, and bite paper.
 */
esp_err_t gl843_arm_and_bite(void);

/**
 * Poll Extended Bank 0x21 bit 2 (0x04) for physical Scan button press + release.
 */
esp_err_t gl843_wait_button_press(void);

/**
 * Start/stop idle background EP 0x83 interrupt watch and non-blocking event pop.
 */
esp_err_t gl843_start_int_watch(void);
void      gl843_stop_int_watch(void);
bool      gl843_pop_int_event(uint8_t *out_ev);

/**
 * Replay exact pre-stream configuration sequence for the selected scan mode.
 */
esp_err_t gl843_replay_pre_stream(gl843_scan_mode_t mode);

typedef enum {
    GL843_EJECT_NONE = 0,
    GL843_EJECT_RETURN = 1,      /* Reverse out front slot (Reg 0x02 = 0x1C) */
    GL843_EJECT_PASSTHROUGH = 2, /* Forward out rear slot (Reg 0x02 = 0x18) */
} gl843_eject_mode_t;

/**
 * Execute block scan loop with async EP 0x83 (0x20) dynamic EOP detection,
 * invoking block_cb for each block, then optional return or passthrough eject.
 */
esp_err_t gl843_run_block_scan(gl843_scan_mode_t mode, uint32_t max_blocks, uint32_t block_timeout_ms,
                               gl843_eject_mode_t eject_mode, gl843_block_cb_t block_cb, void *user_ctx,
                               uint32_t *out_blocks_read);

/**
 * Reverse (return) or forward (passthrough) paper eject sequence (frame_4969_512.bin).
 * If steps_override > 0, moves exact steps_override instead of calculated default.
 */
esp_err_t gl843_execute_eject(const gl843_mode_profile_t *prof, uint32_t blocks_read);
esp_err_t gl843_execute_eject_steps(const gl843_mode_profile_t *prof, uint32_t blocks_read,
                                    uint32_t steps_override, bool passthrough);

#ifdef __cplusplus
}
#endif

#endif /* GL843_DRIVER_H */
