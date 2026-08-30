/*
 * gl843_driver.h - GL843 Scanner Driver for ESP32-S3 (ESP-IDF USB Host)
 *
 * Based on reverse engineering of:
 *   - USB capture (Wireshark/USBPcap) of Plustek MobileOffice D600
 *   - Decompiled libsane-pl84x.so (Hex-Rays)
 *   - Plustek_Gl84x.reg register definitions
 *
 * Chipset: Genesys Logic GL843
 * USB VID: 0x07B3, PID: 0x0C27
 */

#ifndef GL843_DRIVER_H
#define GL843_DRIVER_H

#include "gl843_regmap.h"
#include "esp_err.h"
#include "usb/usb_host.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================================
 * USB Device Identification
 * ========================================================================== */
#define GL843_VID               0x07B3
#define GL843_PID               0x0C27
#define GL843_IFACE             0x00

/* ==========================================================================
 * USB Control Transfer Constants
 * ========================================================================== */
#define GL843_BMREQ_OUT         0x40    /* Host-to-device, Vendor, Device */
#define GL843_BMREQ_IN          0xC0    /* Device-to-host, Vendor, Device */

/*
 * bRequest selection (confirmed by Hex-Rays decompilation of sub_324E0):
 *   wLength < 2  ->  bRequest = 12  (single-byte register access)
 *   wLength >= 2 ->  bRequest = 4   (multi-byte register block access)
 */
#define GL843_BREQ_REGBLOCK     4       /* bRequest for register block operations */
#define GL843_BREQ_REGREGS      12      /* bRequest for single register operations */

/* wValue constants */
#define GL843_WVAL_WRITE_REG    0x0083  /* Write indirect register (data = register value) */
#define GL843_WVAL_READ_REG     0x0084  /* Read from indirect register */
#define GL843_WVAL_WRITE_EXT    0x008C  /* Write extended register (wIndex = bank) */
#define GL843_WVAL_READ_EXT     0x008E  /* Read extended register (wIndex = bank) */
#define GL843_WVAL_SCAN_CMD     0x0082  /* Scan control command (8 bytes) */

/* ==========================================================================
 * Endpoint Definitions
 * ========================================================================== */
#define GL843_EP_BULK_IN        0x81    /* Scanner -> Host (image data) */
#define GL843_EP_BULK_OUT       0x02    /* Host -> Scanner (commands) */
#define GL843_BULK_TIMEOUT_MS   3000

/* ==========================================================================
 * Indirect Register Addressing (via Register 0)
 *
 * GL843 uses an indirect addressing scheme through register 0:
 *   1. Write REG(0, ADDR) - set indirect address pointer
 *   2. Read EXT(bank=0x32) - read extended status (debug/dummy)
 *   3. Read REG(0) - return value at indirect address
 * ========================================================================== */
#define GL843_INDIREG_CHIP_VERSION   0x06
#define GL843_INDIREG_DEVICE_STATUS  0x41  /* Main status: 0xC8=idle, varies during scan */
#define GL843_INDIREG_MOTOR_STATUS   0x42
#define GL843_INDIREG_SENSOR_STATUS  0x43  /* Paper sensor + button state */
#define GL843_INDIREG_ERROR_FLAGS    0x44

#define GL843_EXTBANK_IDLE_POLL      0x32  /* Extended bank during idle */
#define GL843_EXTBANK_SCAN_POLL      0x20  /* Extended bank during scan */

/* ==========================================================================
 * Button / GPIOB Constants (from decompiled sub_2E8A0 + Plustek_Gl84x.reg)
 *
 * Read via: READ_EXT(wVal=0x008E, wIndex=33) -> GPIOB register
 *
 * BUTTONID table (raw GPIOB values for 7 logical buttons):
 *   12 (0x0C) = GPIOB2+GPIOB3 -> Button 1 (D600: SCAN button?)
 *   40 (0x28) = GPIOB3+GPIOB5 -> Button 2
 *    4 (0x04) = GPIOB2 only    -> Button 3
 *    8 (0x08) = GPIOB3 only    -> Button 4
 *   32 (0x20) = GPIOB5 only    -> Button 5
 *   64 (0x40) = GPIOB6 only    -> Button 6
 *   96 (0x60) = GPIOB5+GPIOB6  -> Button 7
 *
 * 4 physical GPIO pins (B2,B3,B5,B6) with resistor ladder = 7 buttons.
 * D600 has 1 physical button -> likely BUTTONID 12 (0x0C).
 * ========================================================================== */
#define GL843_GPIOB_BUTTON_READ_BANK   0x21  /* Extended bank for GPIOB read */
#define GL843_BUTTON_NONE              0x00
#define GL843_BUTTON_1                 0x0C  /* GPIOB2+3 (likely D600's button) */
#define GL843_BUTTON_2                 0x28  /* GPIOB3+5 */
#define GL843_BUTTON_3                 0x04  /* GPIOB2 only */
#define GL843_BUTTON_4                 0x08  /* GPIOB3 only */
#define GL843_BUTTON_5                 0x20  /* GPIOB5 only */
#define GL843_BUTTON_6                 0x40  /* GPIOB6 only */
#define GL843_BUTTON_7                 0x60  /* GPIOB5+6 */

/* ==========================================================================
 * Device Status Values (from READ_INDIRECT via REG 0x41)
 * ========================================================================== */
#define GL843_STAT_READY             0xC0
#define GL843_STAT_IDLE              0xC8
#define GL843_STAT_DOC_DETECTED      0xC4
#define GL843_STAT_SCANNING          0x00
#define GL843_STAT_WAIT_LINE         0x17
#define GL843_STAT_DATA_READY        0x22
#define GL843_STAT_LINE_ACTIVE       0x30
#define GL843_STAT_SCAN_DONE         0xA2
#define GL843_STAT_END_OF_DOC        0xE0
#define GL843_STAT_ERROR             0xE1

/* ==========================================================================
 * SCAN_CMD Structure (8 bytes, wVal=0x0082)
 *
 * Based on USB capture analysis:
 *   Byte 0: direction (0x01=feed/move, 0x00=read data)
 *   Byte 1: mode_flags (0x00=normal, 0x11=duplex/ADF mode)
 *   Byte 2: opcode (0x00=feed command, 0x82=scan data read)
 *   Byte 3: reserved
 *   Bytes 4-5: size (LE16: motor steps for feed, or bytes for scan data)
 *   Bytes 6-7: reserved
 * ========================================================================== */
#pragma pack(push, 1)
typedef struct {
    uint8_t  direction;   /* 0x01=feed, 0x00=scan_read */
    uint8_t  mode_flags;  /* 0x00=normal, 0x11=ADF/duplex mode */
    uint8_t  opcode;      /* 0x00=feed, 0x82=read scan data */
    uint8_t  reserved;
    uint16_t size;        /* Little-endian transfer size */
    uint16_t reserved2;
} gl843_scan_cmd_t;
#pragma pack(pop)

/* Standard scan commands */
#define SCAN_CMD_START_FEED      {0x01, 0x00, 0x00, 0x00, 0x40, 0x02, 0x00, 0x00}  /* size=576 steps */
#define SCAN_CMD_START_SCAN      {0x01, 0x00, 0x00, 0x00, 0x08, 0x3B, 0x00, 0x00}  /* size=15112 */
#define SCAN_CMD_READ_DATA       {0x00, 0x00, 0x82, 0x00, 0x40, 0x74, 0x00, 0x00}  /* size=29760 bytes */
#define SCAN_CMD_READ_FINAL      {0x00, 0x00, 0x82, 0x00, 0xA8, 0x48, 0x00, 0x00}  /* size=18568 bytes */

/* ==========================================================================
 * Scanner State Machine
 * ========================================================================== */
typedef enum {
    GL843_STATE_DISCONNECTED,
    GL843_STATE_ENUMERATED,
    GL843_STATE_READY,          /* Scanner initialized, polling for paper */
    GL843_STATE_PAPER_DETECTED, /* Paper inserted, waiting for button */
    GL843_STATE_FEEDING,        /* Paper is being pulled in */
    GL843_STATE_READY_TO_SCAN,  /* Paper fed, waiting for scan command */
    GL843_STATE_SCANNING,       /* Active scan in progress */
    GL843_STATE_DONE,           /* Scan complete */
    GL843_STATE_ERROR,
} gl843_state_t;

/* ==========================================================================
 * Driver Context
 * ========================================================================== */
typedef struct {
    usb_host_client_handle_t  client_hdl;
    usb_device_handle_t       dev_hdl;
    gl843_state_t             state;
    uint8_t                   last_status;
    uint32_t                  scan_lines;
    uint32_t                  total_bytes;
} gl843_ctx_t;

/* ==========================================================================
 * Low-Level USB Functions
 * ========================================================================== */

/**
 * Write to GL843 indirect register (register 0).
 * Sets the indirect address pointer to `addr`.
 * Equivalent to: WRITE REG(0, addr) with bReq=12
 */
esp_err_t gl843_reg_write(usb_device_handle_t dev, uint8_t addr);

/**
 * Read from GL843 indirect register (register 0).
 * Returns the value at the current indirect address.
 * Equivalent to: READ REG(0) with bReq=12
 */
esp_err_t gl843_reg_read(usb_device_handle_t dev, uint8_t *value);

/**
 * Read from extended register space.
 * Returns the value from extended bank `bank_addr`.
 */
esp_err_t gl843_reg_read_ext(usb_device_handle_t dev, uint16_t bank_addr, uint8_t *value);

/**
 * Write to extended register space.
 */
esp_err_t gl843_reg_write_ext(usb_device_handle_t dev, uint16_t bank_addr, uint8_t value);

/**
 * Write register block (multiple addr,value pairs).
 * Each pair: [reg_addr][reg_value]
 */
esp_err_t gl843_reg_write_block(usb_device_handle_t dev, const uint8_t *data, size_t len);

/**
 * Send SCAN_CMD (8-byte scan control command).
 */
esp_err_t gl843_scan_cmd(usb_device_handle_t dev, const gl843_scan_cmd_t *cmd);

/**
 * Read bulk scan data from EP 0x81.
 */
esp_err_t gl843_bulk_read(usb_device_handle_t dev, uint8_t *buf, size_t buf_len,
                          size_t *transferred, uint32_t timeout_ms);

/**
 * Write bulk command to EP 0x02.
 */
esp_err_t gl843_bulk_write(usb_device_handle_t dev, const uint8_t *data, size_t len,
                           uint32_t timeout_ms);

/* ==========================================================================
 * Polling Functions
 * ========================================================================== */

/**
 * Full polling cycle for device status:
 *   1. WRITE REG(0, addr) - set indirect address
 *   2. READ EXT(bank) - extended status read
 *   3. READ REG(0) - get value at indirect address
 */
esp_err_t gl843_poll_status(usb_device_handle_t dev, uint8_t indirect_addr,
                            uint8_t ext_bank, uint8_t *status);

/**
 * Check if document is present (via sensor polling).
 * Returns ESP_OK with *present = 1 if paper detected.
 */
esp_err_t gl843_check_paper(usb_device_handle_t dev, uint8_t *present);

/**
 * Check if button is pressed (via sensor/GPIO polling).
 */
esp_err_t gl843_check_button(usb_device_handle_t dev, uint8_t *pressed);

/* ==========================================================================
 * High-Level Scanner Operations
 * ========================================================================== */

/**
 * Initialize scanner: USB enumeration, set configuration, claim interface.
 * Returns ESP_OK when scanner is in READY state.
 */
esp_err_t gl843_init(gl843_ctx_t *ctx);

/**
 * Main scanner state machine iteration.
 * Should be called periodically (e.g., from a FreeRTOS task).
 */
esp_err_t gl843_tick(gl843_ctx_t *ctx);

/**
 * Start simplex scan with specified parameters.
 * Configures registers and starts motor.
 */
esp_err_t gl843_start_scan(gl843_ctx_t *ctx, uint16_t dpi, uint8_t color_mode,
                           uint16_t width_px, uint16_t height_lines);

/**
 * Read one line of scan data into buffer.
 * Returns actual bytes read in *line_len.
 * Returns ESP_ERR_NOT_FINISHED when scan is complete.
 */
esp_err_t gl843_read_scan_line(gl843_ctx_t *ctx, uint8_t *buf, size_t buf_size,
                               size_t *line_len);

/**
 * Cancel current scan and return to idle.
 */
esp_err_t gl843_cancel_scan(gl843_ctx_t *ctx);

/**
 * Deinitialize scanner: release interface, close device.
 */
esp_err_t gl843_deinit(gl843_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* GL843_DRIVER_H */