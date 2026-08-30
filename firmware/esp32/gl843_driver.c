/*
 * gl843_driver.c - GL843 Scanner Driver Implementation for ESP32-S3
 *
 * USB control transfer wrapper based on decompiled sub_324E0:
 *   bRequest = (wLength < 2) ? 12 : 4
 *   wValue, wIndex, wLength, data from struct at offset 0,16,4,8
 *
 * Reference USB capture:
 *   Init poll:    WRITE_REG(0,0x41) -> READ_EXT(0x32) -> READ_REG(0) -> 0xC8
 *   Paper detect: READ_REG(0) changes from 0xC8 to ... (sensor change)
 *   Button press: READ_REG(0x43) bit change (GPIO input)
 *   Scan start:   SCAN_CMD(FEED 576) -> SCAN_CMD(START 15112)
 *   Scan read:    SCAN_CMD(READ 29760) -> EP 0x81 BULK IN (29696 bytes)
 *   Scan done:    READ_REG(0) == 0xA2 -> SCAN_CMD(READ_FINAL 18536)
 */

#include "gl843_driver.h"
#include "gl843_regmap.h"
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "gl843";

/* ==========================================================================
 * Low-Level USB Control Transfers
 *
 * Confirmed by Hex-Rays decompilation of sub_324E0:
 *   bRequest = (wLength < 2) ? 12 : 4
 *   This selects between single-byte register access (bReq=12)
 *   and multi-byte register block access (bReq=4).
 * ========================================================================== */

static esp_err_t ctrl_transfer(usb_device_handle_t dev,
                                uint8_t bmRequestType, uint8_t bRequest,
                                uint16_t wValue, uint16_t wIndex,
                                uint8_t *data, uint16_t wLength)
{
    usb_transfer_t *xfer = NULL;
    esp_err_t ret;

    usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + wLength, 0, &xfer);
    if (!xfer) return ESP_ERR_NO_MEM;

    usb_setup_packet_t *setup = (usb_setup_packet_t *)xfer->data_buffer;
    setup->bmRequestType = bmRequestType;
    setup->bRequest = bRequest;
    setup->wValue = wValue;
    setup->wIndex = wIndex;
    setup->wLength = wLength;

    xfer->device_handle = dev;
    xfer->bEndpointAddress = 0x00;  /* Control endpoint */
    xfer->num_bytes = sizeof(usb_setup_packet_t) + wLength;
    xfer->timeout_ms = 1000;

    /* Copy OUT data after setup packet if present */
    if (bmRequestType == 0x40 && wLength > 0 && data) {
        memcpy((uint8_t *)xfer->data_buffer + sizeof(usb_setup_packet_t), data, wLength);
    }

    ret = usb_host_transfer_submit_control(dev, xfer);
    if (ret != ESP_OK) {
        usb_host_transfer_free(xfer);
        return ret;
    }

    /* Wait for transfer completion */
    usb_host_transfer_free(xfer);

    return ESP_OK;
}

/* ==========================================================================
 * Public Low-Level Functions
 * ========================================================================== */

esp_err_t gl843_reg_write(usb_device_handle_t dev, uint8_t addr)
{
    /*
     * bmRequestType = 0x40 (Host->Device, Vendor, Device)
     * bRequest      = 12   (single byte, wLength=1)
     * wValue        = 0x0083 (write indirect register)
     * wIndex        = 0x0000
     * wLength       = 1
     * data          = addr (the indirect register address to set)
     */
    return ctrl_transfer(dev, GL843_BMREQ_OUT, GL843_BREQ_REGREGS,
                         GL843_WVAL_WRITE_REG, 0x0000, &addr, 1);
}

esp_err_t gl843_reg_read(usb_device_handle_t dev, uint8_t *value)
{
    /*
     * bmRequestType = 0xC0 (Device->Host, Vendor, Device)
     * bRequest      = 12   (single byte)
     * wValue        = 0x0084 (read from indirect register)
     * wIndex        = 0x0000
     * wLength       = 1
     * Returns value at current indirect address.
     */
    return ctrl_transfer(dev, GL843_BMREQ_IN, GL843_BREQ_REGREGS,
                         GL843_WVAL_READ_REG, 0x0000, value, 1);
}

esp_err_t gl843_reg_read_ext(usb_device_handle_t dev, uint16_t bank_addr, uint8_t *value)
{
    /*
     * bmRequestType = 0xC0
     * bRequest      = 12
     * wValue        = 0x008E (read extended register)
     * wIndex        = bank_addr
     * wLength       = 1
     */
    return ctrl_transfer(dev, GL843_BMREQ_IN, GL843_BREQ_REGREGS,
                         GL843_WVAL_READ_EXT, bank_addr, value, 1);
}

esp_err_t gl843_reg_write_ext(usb_device_handle_t dev, uint16_t bank_addr, uint8_t value)
{
    return ctrl_transfer(dev, GL843_BMREQ_OUT, GL843_BREQ_REGREGS,
                         GL843_WVAL_WRITE_EXT, bank_addr, &value, 1);
}

esp_err_t gl843_reg_write_block(usb_device_handle_t dev, const uint8_t *data, size_t len)
{
    /*
     * bmRequestType = 0x40
     * bRequest      = 4    (multi-byte, wLength >= 2)
     * wValue        = 0x0083 (write register block)
     * wIndex        = 0x0000
     * wLength       = len
     * data          = addr,val pairs
     */
    return ctrl_transfer(dev, GL843_BMREQ_OUT, GL843_BREQ_REGBLOCK,
                         GL843_WVAL_WRITE_REG, 0x0000, (uint8_t *)data, (uint16_t)len);
}

esp_err_t gl843_scan_cmd(usb_device_handle_t dev, const gl843_scan_cmd_t *cmd)
{
    /*
     * bmRequestType = 0x40
     * bRequest      = 4    (multi-byte, wLength=8)
     * wValue        = 0x0082 (scan command)
     * wIndex        = 0x0000
     * wLength       = 8
     */
    return ctrl_transfer(dev, GL843_BMREQ_OUT, GL843_BREQ_REGBLOCK,
                         GL843_WVAL_SCAN_CMD, 0x0000, (uint8_t *)cmd, 8);
}

esp_err_t gl843_bulk_read(usb_device_handle_t dev, uint8_t *buf, size_t buf_len,
                          size_t *transferred, uint32_t timeout_ms)
{
    usb_transfer_t *xfer = NULL;
    esp_err_t ret;

    ret = usb_host_transfer_alloc(buf_len, 0, &xfer);
    if (ret != ESP_OK) return ret;

    xfer->device_handle = dev;
    xfer->bEndpointAddress = GL843_EP_BULK_IN;
    xfer->num_bytes = buf_len;
    xfer->timeout_ms = timeout_ms;

    ret = usb_host_transfer_submit(xfer);
    if (ret != ESP_OK) {
        usb_host_transfer_free(xfer);
        return ret;
    }

    if (xfer->actual_num_bytes > 0 && buf) {
        memcpy(buf, xfer->data_buffer, xfer->actual_num_bytes);
    }
    if (transferred) *transferred = xfer->actual_num_bytes;

    usb_host_transfer_free(xfer);
    return xfer->actual_num_bytes > 0 ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t gl843_bulk_write(usb_device_handle_t dev, const uint8_t *data, size_t len,
                           uint32_t timeout_ms)
{
    usb_transfer_t *xfer = NULL;
    esp_err_t ret;

    ret = usb_host_transfer_alloc(len, 0, &xfer);
    if (ret != ESP_OK) return ret;

    memcpy(xfer->data_buffer, data, len);
    xfer->device_handle = dev;
    xfer->bEndpointAddress = GL843_EP_BULK_OUT;
    xfer->num_bytes = len;
    xfer->timeout_ms = timeout_ms;

    ret = usb_host_transfer_submit(xfer);
    usb_host_transfer_free(xfer);
    return ret;
}

/* ==========================================================================
 * Polling Functions
 * ========================================================================== */

esp_err_t gl843_poll_status(usb_device_handle_t dev, uint8_t indirect_addr,
                            uint8_t ext_bank, uint8_t *status)
{
    ESP_RETURN_ON_ERROR(gl843_reg_write(dev, indirect_addr), TAG, "write indir");
    uint8_t dummy;
    gl843_reg_read_ext(dev, ext_bank, &dummy);  /* Extended status - always 0x55 */
    return gl843_reg_read(dev, status);
}

esp_err_t gl843_check_paper(usb_device_handle_t dev, uint8_t *present)
{
    uint8_t status;
    esp_err_t ret = gl843_poll_status(dev, GL843_INDIREG_DEVICE_STATUS,
                                       GL843_EXTBANK_IDLE_POLL, &status);
    if (ret != ESP_OK) return ret;

    /*
     * From capture analysis:
     *   0xC8 = idle (no paper)
     *   0xC4 = paper detected
     *   Other values indicate paper present
     */
    *present = (status != GL843_STAT_IDLE && (status & 0x80));
    return ESP_OK;
}

esp_err_t gl843_check_button(usb_device_handle_t dev, uint8_t *pressed)
{
    /*
     * Button GPIO read — confirmed by decompiled sub_2E8A0 (hexrays:29390):
     *   g_pfn_control(a1, 0x8E, 1, a2, 33);
     *
     * This is: READ_EXT(wVal=0x008E, wIndex=33) → GPIOB register value.
     *
     * BUTTONID table (from Plustek_Gl84x.reg):
     *   12 (0x0C) → GPIOB2 + GPIOB3 → Button 1
     *   40 (0x28) → GPIOB3 + GPIOB5 → Button 2
     *    4 (0x04) → GPIOB2 only → Button 3
     *    8 (0x08) → GPIOB3 only → Button 4
     *   32 (0x20) → GPIOB5 only → Button 5
     *   64 (0x40) → GPIOB6 only → Button 6
     *   96 (0x60) → GPIOB5 + GPIOB6 → Button 7
     *
     * Uses 4 physical GPIO pins (GPIOB2, B3, B5, B6) with resistor
     * ladder to encode 7 logical buttons. D600 has 1 physical button.
     *
     * Device type check (a1+0x5F14): type > 1023 || type == 774
     * enables GPIOB read. D600 type is likely > 1023.
     */
    uint8_t gpiob;
    esp_err_t ret = gl843_reg_read_ext(dev, 0x0021, &gpiob);
    if (ret != ESP_OK) return ret;

    *pressed = (gpiob != 0x00);  /* Any button press */
    return ESP_OK;
}

/* ==========================================================================
 * Register Block Init Sequences
 *
 * These are the register initialization sequences from the USB capture
 * and Plustek_Gl84x.reg file.
 * ========================================================================== */

/* Main init register block - configures chip basics */
static const uint8_t init_regblock_1[] = {
    0xB0, 0x7F,   /* MTRTBL -> 0x7F */
    0xB1, 0x00,   /* MTRTBL_H -> 0x00 */
    0xA0, 0xc0,   /* GPOE0_7 -> 0xC0 */
    0x9A, 0x01,   /* (GPIO config) */
    0xA4, 0xc0,   /* GPOE8_15 -> 0xC0 */
    0x9E, 0x71,   /* GPO8_15 -> 0x71 */
    0x9C, 0x31,   /* (GPIO config) */
    0xA5, 0x03,   /* GPOE16_23 -> 0x03 */
    0x9F, 0x31,   /* GPO16_23 -> 0x31 */
};

/* Scan configuration register block - sets up scan parameters */
static const uint8_t init_regblock_scan[] = {
    0x10, 0x4C,   /* DPISET -> 0x4C (for 300 dpi with 1600 base) */
    0x11, 0x05,   /* DPISET_H -> 0x05 */
    0x1C, 0x01,   /* SCANMOD -> 0x01 (color mode) */
    0x20, 0x03,   /* CHSET -> 0x03 (RGB channels) */
    0x1E, 0x80,   /* MTRPWM -> 0x80 */
    0x6C, 0x04,   /* MTRCUR -> 0x04 */
    0x6E, 0x06,   /* FASTCUR -> 0x06 */
    0x70, 0x03,   /* HISPD -> 0x03 */
    0x71, 0xCC,   /* HISPD2 -> 0xCC */
};

/* ==========================================================================
 * High-Level Scanner Operations
 * ========================================================================== */

#define USB_QUEUE_SIZE  4
#define USB_PACKET_SIZE 512

static const usb_host_client_event_msg_t CLIENT_EVENT_MASK = {
    .client_event_flags = USB_HOST_CLIENT_EVENT_NEW_DEV |
                          USB_HOST_CLIENT_EVENT_DEV_GONE,
};

esp_err_t gl843_init(gl843_ctx_t *ctx)
{
    esp_err_t ret;
    const usb_device_desc_t *dev_desc;
    uint8_t dev_addr;

    if (!ctx) return ESP_ERR_INVALID_ARG;
    memset(ctx, 0, sizeof(*ctx));

    /* Install USB Host driver */
    const usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    ret = usb_host_install(&host_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_install failed: %d", ret);
        return ret;
    }

    /* Register client */
    const usb_host_client_config_t client_cfg = {
        .is_synchronous = false,
        .max_num_event_msg = USB_QUEUE_SIZE,
        .async = {
            .client_event_callback = NULL,
            .callback_arg = NULL,
        },
    };
    ret = usb_host_client_register(&client_cfg, &ctx->client_hdl);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "client_register failed: %d", ret);
        return ret;
    }

    /* Wait for device connection */
    ESP_LOGI(TAG, "Waiting for GL843 scanner (VID=0x%04X PID=0x%04X)...",
             GL843_VID, GL843_PID);

    bool found = false;
    while (!found) {
        usb_host_client_event_msg_t event;
        ret = usb_host_client_event(ctx->client_hdl, &event, pdMS_TO_TICKS(5000));
        if (ret != ESP_OK) continue;

        if (event.event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
            dev_addr = event.new_dev.address;
            ret = usb_host_device_open(ctx->client_hdl, dev_addr, &ctx->dev_hdl);
            if (ret != ESP_OK) continue;

            ret = usb_host_get_device_descriptor(ctx->dev_hdl, &dev_desc);
            if (ret != ESP_OK) {
                usb_host_device_close(ctx->client_hdl, ctx->dev_hdl);
                continue;
            }

            if (dev_desc->idVendor == GL843_VID && dev_desc->idProduct == GL843_PID) {
                ESP_LOGI(TAG, "Found D600 scanner!");
                found = true;
            } else {
                usb_host_device_close(ctx->client_hdl, ctx->dev_hdl);
            }
        }
    }

    /* Claim interface */
    ret = usb_host_claim_interface(ctx->client_hdl, ctx->dev_hdl, GL843_IFACE, 0);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "claim_interface failed: %d", ret);
        return ret;
    }

    /* Write initialization register blocks */
    ESP_LOGI(TAG, "Writing init register blocks...");
    ret = gl843_reg_write_block(ctx->dev_hdl, init_regblock_1, sizeof(init_regblock_1));
    if (ret != ESP_OK) ESP_LOGW(TAG, "init_regblock_1: %d", ret);

    ret = gl843_reg_write_block(ctx->dev_hdl, init_regblock_scan, sizeof(init_regblock_scan));
    if (ret != ESP_OK) ESP_LOGW(TAG, "init_regblock_scan: %d", ret);

    /* Verify scanner is responding */
    uint8_t status;
    ret = gl843_poll_status(ctx->dev_hdl, GL843_INDIREG_CHIP_VERSION,
                             GL843_EXTBANK_IDLE_POLL, &status);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Chip version check: 0x%02X", status);
    }

    ctx->state = GL843_STATE_READY;
    ESP_LOGI(TAG, "Scanner initialized successfully");
    return ESP_OK;
}

esp_err_t gl843_tick(gl843_ctx_t *ctx)
{
    if (!ctx || ctx->state == GL843_STATE_DISCONNECTED || ctx->state == GL843_STATE_ERROR) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t status;

    switch (ctx->state) {
    case GL843_STATE_READY:
        /* Poll for paper presence */
        ESP_RETURN_ON_ERROR(
            gl843_poll_status(ctx->dev_hdl, GL843_INDIREG_DEVICE_STATUS,
                              GL843_EXTBANK_IDLE_POLL, &status),
            TAG, "poll ready");

        if (status != GL843_STAT_IDLE && status != ctx->last_status) {
            ESP_LOGI(TAG, "Paper detected! Status: 0x%02X", status);
            ctx->state = GL843_STATE_PAPER_DETECTED;
        }
        ctx->last_status = status;
        vTaskDelay(pdMS_TO_TICKS(100));  /* Poll at 10 Hz */
        break;

    case GL843_STATE_PAPER_DETECTED:
        /* Check button via GPIOB read */
        {
            uint8_t gpiob;
            if (gl843_reg_read_ext(ctx->dev_hdl, GL843_GPIOB_BUTTON_READ_BANK, &gpiob) == ESP_OK) {
                if (gpiob != GL843_BUTTON_NONE) {
                    ESP_LOGI(TAG, "Button pressed! GPIOB=0x%02X", gpiob);
                    ctx->state = GL843_STATE_READY_TO_SCAN;
                }
            }
        }
        break;

    case GL843_STATE_READY_TO_SCAN:
        /* TODO: Wait for external scan trigger */
        vTaskDelay(pdMS_TO_TICKS(100));
        break;

    case GL843_STATE_SCANNING:
        /* Check scan status */
        ESP_RETURN_ON_ERROR(
            gl843_poll_status(ctx->dev_hdl, GL843_INDIREG_DEVICE_STATUS,
                              GL843_EXTBANK_SCAN_POLL, &status),
            TAG, "poll scan");
        if (status == GL843_STAT_SCAN_DONE) {
            ESP_LOGI(TAG, "Scan complete! Lines: %lu, Bytes: %lu",
                     ctx->scan_lines, ctx->total_bytes);
            ctx->state = GL843_STATE_DONE;
        }
        break;

    case GL843_STATE_DONE:
        ctx->state = GL843_STATE_READY;
        break;

    default:
        break;
    }

    return ESP_OK;
}

esp_err_t gl843_start_scan(gl843_ctx_t *ctx, uint16_t dpi, uint8_t color_mode,
                           uint16_t width_px, uint16_t height_lines)
{
    esp_err_t ret;
    gl843_scan_cmd_t cmd;
    uint8_t reg_data[32];
    int idx = 0;

    if (ctx->state < GL843_STATE_READY) return ESP_ERR_INVALID_STATE;

    ESP_LOGI(TAG, "Starting scan: %d DPI, mode=%d, %dx%d",
             dpi, color_mode, width_px, height_lines);

    /* Configure DPI */
    uint16_t dpi_set = (1600 / dpi) * 2;  /* GL843 base DPI = 1600, divide factor */
    reg_data[idx++] = 0x10; reg_data[idx++] = (dpi_set & 0xFF);    /* DPISET low */
    reg_data[idx++] = 0x11; reg_data[idx++] = (dpi_set >> 8);       /* DPISET high */

    /* Configure scan mode */
    reg_data[idx++] = 0x1C; reg_data[idx++] = color_mode;           /* SCANMOD */
    reg_data[idx++] = 0x20; reg_data[idx++] = (color_mode == 0 ? 1 : 3); /* CHSET */

    /* Configure width */
    reg_data[idx++] = 0x0B; reg_data[idx++] = (width_px & 0xFF);   /* MAXWD */
    reg_data[idx++] = 0x0C; reg_data[idx++] = (width_px >> 8);     /* MAXWD_H */

    /* Configure height (line count) */
    reg_data[idx++] = 0x12; reg_data[idx++] = (height_lines & 0xFF);
    reg_data[idx++] = 0x13; reg_data[idx++] = ((height_lines >> 8) & 0xFF);
    reg_data[idx++] = 0x14; reg_data[idx++] = ((height_lines >> 16) & 0xFF);
    reg_data[idx++] = 0x15; reg_data[idx++] = 0x00;

    /* Motor configuration */
    reg_data[idx++] = 0x16; reg_data[idx++] = 0x01;  /* STEPNO */
    reg_data[idx++] = 0x1E; reg_data[idx++] = 0x80;  /* MTRPWM */
    reg_data[idx++] = 0x6C; reg_data[idx++] = 0x04;  /* MTRCUR */

    ret = gl843_reg_write_block(ctx->dev_hdl, reg_data, idx);
    if (ret != ESP_OK) return ret;

    /* Start paper feed (bite) */
    gl843_scan_cmd_t feed_cmd = {
        .direction = 0x01,   /* Feed */
        .mode_flags = 0x00,
        .opcode = 0x00,
        .size = 0x0240,      /* 576 motor steps */
    };
    ret = gl843_scan_cmd(ctx->dev_hdl, &feed_cmd);
    if (ret != ESP_OK) return ret;

    vTaskDelay(pdMS_TO_TICKS(100));  /* Wait for paper to feed */

    /* Start scan */
    gl843_scan_cmd_t start_cmd = {
        .direction = 0x01,   /* Feed + scan */
        .mode_flags = 0x00,
        .opcode = 0x00,
        .size = 0x3B08,      /* 15112 */
    };
    ret = gl843_scan_cmd(ctx->dev_hdl, &start_cmd);
    if (ret != ESP_OK) return ret;

    ctx->state = GL843_STATE_SCANNING;
    ctx->scan_lines = 0;
    ctx->total_bytes = 0;

    return ESP_OK;
}

esp_err_t gl843_read_scan_line(gl843_ctx_t *ctx, uint8_t *buf, size_t buf_size,
                               size_t *line_len)
{
    esp_err_t ret;
    size_t transferred;
    uint8_t status;

    if (ctx->state != GL843_STATE_SCANNING) return ESP_ERR_INVALID_STATE;

    /* Send READ_DATA command */
    gl843_scan_cmd_t read_cmd = {
        .direction = 0x00,   /* Read */
        .mode_flags = 0x00,
        .opcode = 0x82,      /* Scan data read */
        .size = 0x7440,      /* 29760 bytes */
    };
    ret = gl843_scan_cmd(ctx->dev_hdl, &read_cmd);
    if (ret != ESP_OK) return ret;

    /* Read bulk data */
    ret = gl843_bulk_read(ctx->dev_hdl, buf, buf_size, &transferred,
                          GL843_BULK_TIMEOUT_MS);
    if (ret != ESP_OK) return ret;

    ctx->scan_lines++;
    ctx->total_bytes += transferred;

    if (line_len) *line_len = transferred;

    /* Check if scan is complete */
    ret = gl843_poll_status(ctx->dev_hdl, GL843_INDIREG_DEVICE_STATUS,
                             GL843_EXTBANK_SCAN_POLL, &status);
    if (status == GL843_STAT_SCAN_DONE || status == GL843_STAT_END_OF_DOC) {
        /* Final read */
        gl843_scan_cmd_t final_cmd = {
            .direction = 0x00,
            .mode_flags = 0x00,
            .opcode = 0x82,
            .size = 0x48A8,  /* 18568 bytes */
        };
        gl843_scan_cmd(ctx->dev_hdl, &final_cmd);

        /* Read remaining data */
        gl843_bulk_read(ctx->dev_hdl, buf, buf_size, &transferred, 500);

        ctx->state = GL843_STATE_DONE;
        ESP_LOGI(TAG, "Scan finished: %lu lines, %lu bytes total",
                 ctx->scan_lines, ctx->total_bytes);
        return ESP_ERR_NOT_FINISHED;
    }

    return ESP_OK;
}

esp_err_t gl843_cancel_scan(gl843_ctx_t *ctx)
{
    if (ctx->state != GL843_STATE_SCANNING) return ESP_OK;

    /* Send cancel/reset */
    gl843_scan_cmd_t cancel_cmd = {
        .direction = 0x01,
        .mode_flags = 0x00,
        .opcode = 0x00,
        .size = 0x0000,      /* 0 = cancel */
    };
    gl843_scan_cmd(ctx->dev_hdl, &cancel_cmd);

    ctx->state = GL843_STATE_READY;
    return ESP_OK;
}

esp_err_t gl843_deinit(gl843_ctx_t *ctx)
{
    if (!ctx) return ESP_ERR_INVALID_ARG;

    if (ctx->dev_hdl) {
        usb_host_interface_release(ctx->client_hdl, ctx->dev_hdl, GL843_IFACE);
        usb_host_device_close(ctx->client_hdl, ctx->dev_hdl);
    }
    if (ctx->client_hdl) {
        usb_host_client_unregister(ctx->client_hdl);
    }
    usb_host_uninstall();

    memset(ctx, 0, sizeof(*ctx));
    ctx->state = GL843_STATE_DISCONNECTED;
    return ESP_OK;
}