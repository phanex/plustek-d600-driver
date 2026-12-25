/*
 * gl843_driver.c — ESP32-S3 USB Host Driver for Plustek MobileOffice D600 (GL843)
 * Strictly aligned with docs/HARDWARE_SSOT.md and driver/d600_driver.py.
 */

#include "gl843_driver.h"
#include "app_config.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/soc.h"
#include "soc/usb_dwc_struct.h"
#include "soc/usb_wrap_reg.h"
#include "usb/usb_helpers.h"
#include "usb/usb_host.h"

static const char *TAG = "gl843";

#define BIT_CONNECTED       (1 << 0)
#define BULK_CHUNK_MAX      16384   /* 256 x 64B FS packets (< DWC2 1023-pkt limit) */
#define CTRL_BUF_MAX        512

typedef struct {
    SemaphoreHandle_t done_sem;
    esp_err_t         err;
} sync_xfer_ctx_t;

static usb_host_client_handle_t s_client_hdl = NULL;
static usb_device_handle_t      s_dev_hdl = NULL;
static EventGroupHandle_t       s_evt_group = NULL;
static SemaphoreHandle_t        s_ctrl_sem = NULL;
static SemaphoreHandle_t        s_bulk_sem = NULL;
static QueueHandle_t            s_int_queue = NULL;

static volatile bool    s_connected = false;
static volatile bool    s_new_dev_pending = false;
static volatile uint8_t s_new_dev_addr = 0;

static uint16_t s_ep_in_mps = 64;
static uint16_t s_ep_out_mps = 64;
static uint16_t s_ep_int_mps = 1;

static usb_transfer_t *s_ctrl_xfer = NULL;
static usb_transfer_t *s_bulk_in_xfer = NULL;
static usb_transfer_t *s_bulk_out_xfer = NULL;
static usb_transfer_t *s_int_xfer = NULL;

typedef struct {
    uint32_t t_ms;
    uint8_t  ev;
    uint8_t  len;
} gl843_int_ev_t;

static volatile bool s_int_active = false;
static volatile bool s_int_in_flight = false;

static size_t round_up_mps(size_t len, uint16_t mps)
{
    if (mps == 0) mps = 64;
    size_t rem = len % mps;
    return rem ? (len + mps - rem) : (len == 0 ? mps : len);
}

static void sync_xfer_cb(usb_transfer_t *xfer)
{
    sync_xfer_ctx_t *ctx = (sync_xfer_ctx_t *)xfer->context;
    if (ctx) {
        ctx->err = (xfer->status == USB_TRANSFER_STATUS_COMPLETED) ? ESP_OK : ESP_FAIL;
        xSemaphoreGive(ctx->done_sem);
    }
}

static void int_xfer_cb(usb_transfer_t *xfer)
{
    if (xfer->status == USB_TRANSFER_STATUS_COMPLETED && xfer->actual_num_bytes > 0) {
        gl843_int_ev_t rec = {
            .t_ms = (uint32_t)(esp_timer_get_time() / 1000LL),
            .ev = xfer->data_buffer[0],
            .len = (uint8_t)xfer->actual_num_bytes,
        };
        xQueueSend(s_int_queue, &rec, 0);
    }
    if (s_int_active && s_connected && xfer->status != USB_TRANSFER_STATUS_CANCELED &&
        xfer->status != USB_TRANSFER_STATUS_NO_DEVICE) {
        esp_err_t rc = usb_host_transfer_submit(xfer);
        if (rc == ESP_OK) {
            return;
        }
        ESP_LOGW(TAG, "EP 0x83 resubmit failed: %s", esp_err_to_name(rc));
    }
    s_int_in_flight = false;
}

static void inspect_and_claim_device(uint8_t addr)
{
    usb_device_handle_t dev = NULL;
    esp_err_t err = usb_host_device_open(s_client_hdl, addr, &dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_device_open(addr=%u) failed: %s", addr, esp_err_to_name(err));
        return;
    }

    const usb_device_desc_t *dev_desc = NULL;
    if (usb_host_get_device_descriptor(dev, &dev_desc) != ESP_OK || !dev_desc) {
        ESP_LOGE(TAG, "Failed to read device descriptor");
        usb_host_device_close(s_client_hdl, dev);
        return;
    }

    ESP_LOGI(TAG, "USB device connected: VID=0x%04X PID=0x%04X",
             dev_desc->idVendor, dev_desc->idProduct);

    if (dev_desc->idVendor != GL843_VID || dev_desc->idProduct != GL843_PID) {
        ESP_LOGW(TAG, "Ignoring non-D600 device");
        usb_host_device_close(s_client_hdl, dev);
        return;
    }

    usb_device_info_t info;
    if (usb_host_device_info(dev, &info) == ESP_OK) {
        ESP_LOGI(TAG, "D600 speed: %s, cfg=%u, max_ep0=%u",
                 info.speed == USB_SPEED_HIGH ? "HIGH" :
                 (info.speed == USB_SPEED_FULL ? "FULL" : "LOW"),
                 info.bConfigurationValue, info.bMaxPacketSize0);
    }

    const usb_config_desc_t *cfg_desc = NULL;
    if (usb_host_get_active_config_descriptor(dev, &cfg_desc) == ESP_OK && cfg_desc) {
        int offset = 0;
        const usb_intf_desc_t *intf = usb_parse_interface_descriptor(cfg_desc, GL843_IFACE_NUM, 0, &offset);
        if (intf) {
            for (int i = 0; i < intf->bNumEndpoints; i++) {
                int ep_off = offset;
                const usb_ep_desc_t *ep = usb_parse_endpoint_descriptor_by_index(intf, i, cfg_desc->wTotalLength, &ep_off);
                if (ep) {
                    ESP_LOGI(TAG, "  EP 0x%02X attr=0x%02X mps=%u interval=%u",
                             ep->bEndpointAddress, ep->bmAttributes,
                             USB_EP_DESC_GET_MPS(ep), ep->bInterval);
                    if (ep->bEndpointAddress == GL843_EP_BULK_IN) {
                        s_ep_in_mps = USB_EP_DESC_GET_MPS(ep);
                    } else if (ep->bEndpointAddress == GL843_EP_BULK_OUT) {
                        s_ep_out_mps = USB_EP_DESC_GET_MPS(ep);
                    } else if (ep->bEndpointAddress == GL843_EP_INT_IN) {
                        s_ep_int_mps = USB_EP_DESC_GET_MPS(ep);
                    }
                }
            }
        }
    }

    err = usb_host_interface_claim(s_client_hdl, dev, GL843_IFACE_NUM, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_interface_claim failed: %s", esp_err_to_name(err));
        usb_host_device_close(s_client_hdl, dev);
        return;
    }

    s_dev_hdl = dev;
    s_connected = true;
    xEventGroupSetBits(s_evt_group, BIT_CONNECTED);
    ESP_LOGI(TAG, "Plustek D600 claimed on interface %d (IN=%uB OUT=%uB INT=%uB)",
             GL843_IFACE_NUM, s_ep_in_mps, s_ep_out_mps, s_ep_int_mps);
}

static void client_event_cb(const usb_host_client_event_msg_t *event_msg, void *arg)
{
    (void)arg;
    if (event_msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        s_new_dev_addr = event_msg->new_dev.address;
        s_new_dev_pending = true;
    } else if (event_msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        if (event_msg->dev_gone.dev_hdl == s_dev_hdl && s_dev_hdl != NULL) {
            ESP_LOGW(TAG, "Plustek D600 disconnected");
            s_connected = false;
            s_int_active = false;
            xEventGroupClearBits(s_evt_group, BIT_CONNECTED);
            usb_host_interface_release(s_client_hdl, s_dev_hdl, GL843_IFACE_NUM);
            usb_host_device_close(s_client_hdl, s_dev_hdl);
            s_dev_hdl = NULL;
        }
    }
}

static void usb_daemon_task(void *arg)
{
    (void)arg;
    while (true) {
        uint32_t event_flags = 0;
        esp_err_t err = usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
        if (err != ESP_OK && err != ESP_ERR_TIMEOUT) {
            ESP_LOGW(TAG, "usb_host_lib_handle_events: %s", esp_err_to_name(err));
        }
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

static void usb_client_task(void *arg)
{
    (void)arg;
    while (true) {
        usb_host_client_handle_events(s_client_hdl, pdMS_TO_TICKS(20));
        if (s_new_dev_pending) {
            s_new_dev_pending = false;
            inspect_and_claim_device(s_new_dev_addr);
        }
    }
}

esp_err_t gl843_host_init(void)
{
    s_evt_group = xEventGroupCreate();
    s_ctrl_sem = xSemaphoreCreateBinary();
    s_bulk_sem = xSemaphoreCreateBinary();
    s_int_queue = xQueueCreate(32, sizeof(gl843_int_ev_t));
    if (!s_evt_group || !s_ctrl_sem || !s_bulk_sem || !s_int_queue) {
        return ESP_ERR_NO_MEM;
    }

    const usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    ESP_RETURN_ON_ERROR(usb_host_install(&host_cfg), TAG, "usb_host_install failed");

    const usb_host_client_config_t client_cfg = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = {
            .client_event_callback = client_event_cb,
            .callback_arg = NULL,
        },
    };
    ESP_RETURN_ON_ERROR(usb_host_client_register(&client_cfg, &s_client_hdl), TAG,
                        "usb_host_client_register failed");

    ESP_RETURN_ON_ERROR(usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + CTRL_BUF_MAX, 0, &s_ctrl_xfer),
                        TAG, "alloc ctrl xfer failed");
    ESP_RETURN_ON_ERROR(usb_host_transfer_alloc(BULK_CHUNK_MAX, 0, &s_bulk_in_xfer),
                        TAG, "alloc bulk IN xfer failed");
    ESP_RETURN_ON_ERROR(usb_host_transfer_alloc(BULK_CHUNK_MAX, 0, &s_bulk_out_xfer),
                        TAG, "alloc bulk OUT xfer failed");
    ESP_RETURN_ON_ERROR(usb_host_transfer_alloc(64, 0, &s_int_xfer),
                        TAG, "alloc int xfer failed");

    xTaskCreatePinnedToCore(usb_daemon_task, "usb_daemon", 4096, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(usb_client_task, "usb_client", 4096, NULL, 5, NULL, 0);

    ESP_LOGI(TAG, "USB Host initialized (waiting for Plustek D600 on GPIO19/20)");
    return ESP_OK;
}

esp_err_t gl843_wait_connected(uint32_t timeout_ms)
{
    if (s_connected) return ESP_OK;
    TickType_t ticks = (timeout_ms == UINT32_MAX) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    EventBits_t bits = xEventGroupWaitBits(s_evt_group, BIT_CONNECTED, pdFALSE, pdTRUE, ticks);
    return (bits & BIT_CONNECTED) ? ESP_OK : ESP_ERR_TIMEOUT;
}

bool gl843_is_connected(void)
{
    return s_connected && (s_dev_hdl != NULL);
}

void gl843_log_port_diag(void)
{
    usb_dwc_hprt_reg_t hprt = { .val = *(volatile uint32_t *)0x60080440UL };
    uint32_t wrap = REG_READ(USB_WRAP_OTG_CONF_REG);
    usb_host_lib_info_t info = {0};
    usb_host_lib_info(&info);
    ESP_LOGI(TAG, "USB Diag: HPRT=0x%08" PRIX32 " (conn=%u pwr=%u ena=%u D+=%u D-=%u spd=%u) WRAP=0x%08" PRIX32 " devs=%d",
             hprt.val, (unsigned)hprt.prtconnsts, (unsigned)hprt.prtpwr, (unsigned)hprt.prtena,
             (unsigned)(hprt.prtlnsts & 1U), (unsigned)((hprt.prtlnsts >> 1) & 1U),
             (unsigned)hprt.prtspd, wrap, info.num_devices);
}

static esp_err_t submit_ctrl(uint8_t bmReq, uint8_t bReq, uint16_t wVal, uint16_t wIdx,
                             uint8_t *data, uint16_t len, size_t *actual_len)
{
    if (!gl843_is_connected()) return ESP_ERR_INVALID_STATE;
    if (len > CTRL_BUF_MAX) return ESP_ERR_INVALID_SIZE;

    while (xSemaphoreTake(s_ctrl_sem, 0) == pdTRUE) {}

    sync_xfer_ctx_t ctx = { .done_sem = s_ctrl_sem, .err = ESP_FAIL };
    usb_setup_packet_t *setup = (usb_setup_packet_t *)s_ctrl_xfer->data_buffer;
    setup->bmRequestType = bmReq;
    setup->bRequest = bReq;
    setup->wValue = wVal;
    setup->wIndex = wIdx;
    setup->wLength = len;

    if ((bmReq & 0x80) == 0 && len > 0 && data) {
        memcpy(s_ctrl_xfer->data_buffer + sizeof(usb_setup_packet_t), data, len);
    }

    s_ctrl_xfer->device_handle = s_dev_hdl;
    s_ctrl_xfer->bEndpointAddress = 0x00;
    s_ctrl_xfer->flags = 0;
    s_ctrl_xfer->callback = sync_xfer_cb;
    s_ctrl_xfer->context = &ctx;
    s_ctrl_xfer->timeout_ms = 2000;
    s_ctrl_xfer->num_bytes = sizeof(usb_setup_packet_t) +
                             ((bmReq & 0x80) ? (uint16_t)round_up_mps(len, 64) : len);

    esp_err_t err = usb_host_transfer_submit_control(s_client_hdl, s_ctrl_xfer);
    if (err != ESP_OK) return err;

    if (xSemaphoreTake(s_ctrl_sem, pdMS_TO_TICKS(2500)) != pdTRUE) {
        usb_host_endpoint_halt(s_dev_hdl, 0x00);
        usb_host_endpoint_flush(s_dev_hdl, 0x00);
        usb_host_endpoint_clear(s_dev_hdl, 0x00);
        xSemaphoreTake(s_ctrl_sem, pdMS_TO_TICKS(100));
        return ESP_ERR_TIMEOUT;
    }

    if (ctx.err != ESP_OK) {
        ESP_LOGW(TAG, "ctrl transfer failed (bm=0x%02X bReq=%u wVal=0x%04X status=%d)",
                 bmReq, bReq, wVal, s_ctrl_xfer->status);
        return ctx.err;
    }

    size_t got = (s_ctrl_xfer->actual_num_bytes >= (int)sizeof(usb_setup_packet_t))
                 ? (size_t)(s_ctrl_xfer->actual_num_bytes - sizeof(usb_setup_packet_t))
                 : 0;
    if ((bmReq & 0x80) && data && got > 0) {
        size_t copy_len = (got < len) ? got : len;
        memcpy(data, s_ctrl_xfer->data_buffer + sizeof(usb_setup_packet_t), copy_len);
    }
    if (actual_len) *actual_len = got;
    return ESP_OK;
}

esp_err_t gl843_ctrl_out(uint8_t bReq, uint16_t wVal, uint16_t wIdx, const uint8_t *data, uint16_t len)
{
    return submit_ctrl(GL843_BMREQ_OUT, bReq, wVal, wIdx, (uint8_t *)data, len, NULL);
}

esp_err_t gl843_ctrl_in(uint8_t bReq, uint16_t wVal, uint16_t wIdx, uint8_t *data, uint16_t len, size_t *actual_len)
{
    return submit_ctrl(GL843_BMREQ_IN, bReq, wVal, wIdx, data, len, actual_len);
}

esp_err_t gl843_read_ext(uint16_t bank, uint8_t *val)
{
    uint8_t v = 0;
    size_t got = 0;
    ESP_RETURN_ON_ERROR(gl843_ctrl_in(GL843_BREQ_SINGLE, GL843_WVAL_READ_EXT, bank, &v, 1, &got),
                        TAG, "read_ext(0x%02X) failed", bank);
    if (got == 0) return ESP_FAIL;
    if (val) *val = v;
    return ESP_OK;
}

esp_err_t gl843_write_indirect(uint8_t addr)
{
    return gl843_ctrl_out(GL843_BREQ_SINGLE, GL843_WVAL_WRITE_REG, 0, &addr, 1);
}

esp_err_t gl843_read_indirect(uint8_t *val)
{
    uint8_t v = 0;
    size_t got = 0;
    ESP_RETURN_ON_ERROR(gl843_ctrl_in(GL843_BREQ_SINGLE, GL843_WVAL_READ_REG, 0, &v, 1, &got),
                        TAG, "read_indirect failed");
    if (got == 0) return ESP_FAIL;
    if (val) *val = v;
    return ESP_OK;
}

esp_err_t gl843_poll_status_reg(uint8_t *val)
{
    ESP_RETURN_ON_ERROR(gl843_write_indirect(GL843_INDIREG_STATUS), TAG, "poll write 0x41 failed");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL), TAG, "poll read_ext(0x32) failed");
    return gl843_read_indirect(val);
}

esp_err_t gl843_bulk_out(const uint8_t *data, size_t len, uint32_t timeout_ms)
{
    if (!gl843_is_connected()) return ESP_ERR_INVALID_STATE;
    size_t offset = 0;
    while (offset < len) {
        size_t chunk = len - offset;
        if (chunk > BULK_CHUNK_MAX) chunk = BULK_CHUNK_MAX;

        while (xSemaphoreTake(s_bulk_sem, 0) == pdTRUE) {}
        sync_xfer_ctx_t ctx = { .done_sem = s_bulk_sem, .err = ESP_FAIL };
        memcpy(s_bulk_out_xfer->data_buffer, data + offset, chunk);

        s_bulk_out_xfer->device_handle = s_dev_hdl;
        s_bulk_out_xfer->bEndpointAddress = GL843_EP_BULK_OUT;
        s_bulk_out_xfer->flags = 0;  /* CRITICAL: NO ZLP on Bulk OUT (HARDWARE_SSOT.md Sec 6) */
        s_bulk_out_xfer->callback = sync_xfer_cb;
        s_bulk_out_xfer->context = &ctx;
        s_bulk_out_xfer->timeout_ms = timeout_ms;
        s_bulk_out_xfer->num_bytes = chunk;

        ESP_RETURN_ON_ERROR(usb_host_transfer_submit(s_bulk_out_xfer), TAG, "bulk_out submit failed");
        if (xSemaphoreTake(s_bulk_sem, pdMS_TO_TICKS(timeout_ms + 500)) != pdTRUE) {
            usb_host_endpoint_halt(s_dev_hdl, GL843_EP_BULK_OUT);
            usb_host_endpoint_flush(s_dev_hdl, GL843_EP_BULK_OUT);
            usb_host_endpoint_clear(s_dev_hdl, GL843_EP_BULK_OUT);
            xSemaphoreTake(s_bulk_sem, pdMS_TO_TICKS(100));
            return ESP_ERR_TIMEOUT;
        }
        if (ctx.err != ESP_OK || s_bulk_out_xfer->actual_num_bytes == 0) {
            return ESP_FAIL;
        }
        offset += (size_t)s_bulk_out_xfer->actual_num_bytes;
    }
    return ESP_OK;
}

esp_err_t gl843_bulk_in_exact(uint8_t *buf, size_t expected_len, uint32_t timeout_ms, size_t *actual_len)
{
    if (!gl843_is_connected()) return ESP_ERR_INVALID_STATE;
    size_t offset = 0;
    int64_t deadline_us = esp_timer_get_time() + ((int64_t)timeout_ms * 1000);

    while (offset < expected_len) {
        int64_t rem_ms = (deadline_us - esp_timer_get_time()) / 1000;
        if (rem_ms <= 0) {
            if (actual_len) *actual_len = offset;
            return ESP_ERR_TIMEOUT;
        }

        size_t chunk = expected_len - offset;
        if (chunk > BULK_CHUNK_MAX) chunk = BULK_CHUNK_MAX;
        size_t req_bytes = round_up_mps(chunk, s_ep_in_mps);
        if (req_bytes > BULK_CHUNK_MAX) req_bytes = BULK_CHUNK_MAX;

        while (xSemaphoreTake(s_bulk_sem, 0) == pdTRUE) {}
        sync_xfer_ctx_t ctx = { .done_sem = s_bulk_sem, .err = ESP_FAIL };

        s_bulk_in_xfer->device_handle = s_dev_hdl;
        s_bulk_in_xfer->bEndpointAddress = GL843_EP_BULK_IN;
        s_bulk_in_xfer->flags = 0;
        s_bulk_in_xfer->callback = sync_xfer_cb;
        s_bulk_in_xfer->context = &ctx;
        s_bulk_in_xfer->timeout_ms = (uint32_t)rem_ms;
        s_bulk_in_xfer->num_bytes = req_bytes;

        ESP_RETURN_ON_ERROR(usb_host_transfer_submit(s_bulk_in_xfer), TAG, "bulk_in submit failed");
        if (xSemaphoreTake(s_bulk_sem, pdMS_TO_TICKS((uint32_t)rem_ms + 200)) != pdTRUE) {
            usb_host_endpoint_halt(s_dev_hdl, GL843_EP_BULK_IN);
            usb_host_endpoint_flush(s_dev_hdl, GL843_EP_BULK_IN);
            usb_host_endpoint_clear(s_dev_hdl, GL843_EP_BULK_IN);
            xSemaphoreTake(s_bulk_sem, pdMS_TO_TICKS(100));
            if (actual_len) *actual_len = offset;
            return ESP_ERR_TIMEOUT;
        }

        if (ctx.err != ESP_OK) {
            if (actual_len) *actual_len = offset;
            return ctx.err;
        }

        size_t got = (size_t)s_bulk_in_xfer->actual_num_bytes;
        if (got == 0) {
            if (actual_len) *actual_len = offset;
            return ESP_ERR_TIMEOUT;
        }
        size_t copy_len = (offset + got > expected_len) ? (expected_len - offset) : got;
        memcpy(buf + offset, s_bulk_in_xfer->data_buffer, copy_len);
        offset += copy_len;
    }

    if (actual_len) *actual_len = offset;
    return ESP_OK;
}

esp_err_t gl843_safe_stop(void)
{
    if (!gl843_is_connected()) return ESP_ERR_INVALID_STATE;
    static const uint8_t safe_regs[] = {
        0x7E, 0x00, 0x5B, 0x00, 0x02, 0x00, 0x01, 0xA2, 0x6C, 0x12, 0xA6, 0x08
    };
    esp_err_t err = gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, safe_regs, sizeof(safe_regs));
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "[WATCHDOG] Safe state restored (0x7E=0, 0x5B=0, 0x02=0, 0x01=0xA2, 0x6C=0x12, 0xA6=0x08)");
    }
    return err;
}

static esp_err_t execute_paper_bite(void)
{
    ESP_LOGI(TAG, "Executing verified 1:1 paper bite...");
    static const uint8_t r1[] = { 0x02, 0x18, 0x6A, 0x32, 0x3D, 0x00, 0x3E, 0x00, 0x3F, 0x00 };
    static const uint8_t r2[] = { 0x5B, 0x58, 0x5C, 0x00 };
    static const uint8_t cmd_feed[] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00 };
    static const uint8_t r3[] = { 0x5B, 0x18 };
    static const uint8_t r4[] = { 0x0F, 0x01 };

    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, r1, sizeof(r1)), TAG, "bite r1");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL), TAG, "bite ext1");
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, r2, sizeof(r2)), TAG, "bite r2");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL), TAG, "bite ext2");
    ESP_RETURN_ON_ERROR(gl843_write_indirect(0x28), TAG, "bite w28");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL), TAG, "bite ext3");
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_SCAN_CMD, 0, cmd_feed, sizeof(cmd_feed)), TAG, "bite feed");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL), TAG, "bite ext4");
    ESP_RETURN_ON_ERROR(gl843_bulk_out(g_gl843_motor_bite_512, sizeof(g_gl843_motor_bite_512), 3000), TAG, "bite bulk");
    ESP_RETURN_ON_ERROR(gl843_read_ext(0x24, NULL), TAG, "bite ext24");
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, r3, sizeof(r3)), TAG, "bite hold");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL), TAG, "bite ext5");
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, r4, sizeof(r4)), TAG, "bite go");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_IDLE_POLL, NULL), TAG, "bite ext6");

    ESP_LOGI(TAG, "Paper bite complete. Paper clamped in rollers.");
    return ESP_OK;
}

esp_err_t gl843_execute_bite(void)
{
    return execute_paper_bite();
}

esp_err_t gl843_arm_sensors(void)
{
    static const uint8_t arm_regs[] = {
        0x6B, 0x32, 0x6C, 0x12, 0x6D, 0x40, 0x6E, 0xFF, 0x6F, 0xC0, 0xA6, 0x08
    };
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, arm_regs, sizeof(arm_regs)),
                        TAG, "arm_regs failed");
    vTaskDelay(pdMS_TO_TICKS(20));
    return ESP_OK;
}

esp_err_t gl843_arm_and_bite(void)
{
    ESP_RETURN_ON_ERROR(gl843_arm_sensors(), TAG, "arm_sensors failed");

    uint8_t st41 = 0xFF, st21 = 0x00;
    ESP_RETURN_ON_ERROR(gl843_poll_status_reg(&st41), TAG, "initial Reg 0x41 poll failed");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_GPIOB, &st21), TAG, "initial Bank 0x21 read failed");
    ESP_LOGI(TAG, "Sensor status: Reg 0x41 = 0x%02X, Bank 0x21 = 0x%02X", st41, st21);

    if ((st41 & GL843_REG41_PAPER_EMPTY) == 0) {
        ESP_LOGW(TAG, "Paper currently blocking slot (Reg 0x41=0x%02X). Pull paper out to arm sensor...", st41);
        while (gl843_is_connected()) {
            if (gl843_poll_status_reg(&st41) == ESP_OK && (st41 & GL843_REG41_PAPER_EMPTY) != 0) {
                ESP_LOGI(TAG, "Slot clear (Reg 0x41=0x%02X). Sensor ARMED!", st41);
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }

    ESP_LOGI(TAG, ">>> INSERT PAPER INTO THE FRONT SCANNER SLOT <<<");
    while (gl843_is_connected()) {
        if (gl843_poll_status_reg(&st41) == ESP_OK && (st41 & GL843_REG41_PAPER_EMPTY) == 0) {
            ESP_LOGI(TAG, "Paper detected (Reg 0x41 = 0x%02X)! Waiting %dms settling delay...",
                     st41, GL843_LOAD_SETTLE_DELAY_MS);
            vTaskDelay(pdMS_TO_TICKS(GL843_LOAD_SETTLE_DELAY_MS));
            return execute_paper_bite();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t gl843_wait_button_press(void)
{
    /* Wait for clean released state first in case a previous click latched bit 0x04 */
    while (gl843_is_connected()) {
        uint8_t val = 0;
        if (gl843_read_ext(GL843_EXTBANK_GPIOB, &val) == ESP_OK && (val & GL843_BANK21_BUTTON) == 0) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    ESP_LOGI(TAG, ">>> PRESS THE SCAN BUTTON ON THE SCANNER TO PROCEED <<<");
    uint8_t last_val = 0xFF;
    int64_t last_hb_us = esp_timer_get_time();
    while (gl843_is_connected()) {
        uint8_t val = 0;
        esp_err_t rc = gl843_read_ext(GL843_EXTBANK_GPIOB, &val);
        if (rc == ESP_OK) {
            if (val != last_val) {
                ESP_LOGI(TAG, "Button poll Bank 0x21 = 0x%02X", val);
                last_val = val;
            }
            if ((val & GL843_BANK21_BUTTON) != 0) {
                ESP_LOGI(TAG, "BUTTON PRESSED! (Bank 0x21 = 0x%02X)", val);
                while (gl843_is_connected()) {
                    uint8_t val2 = 0;
                    if (gl843_read_ext(GL843_EXTBANK_GPIOB, &val2) == ESP_OK && (val2 & GL843_BANK21_BUTTON) == 0) {
                        ESP_LOGI(TAG, "Button released. Proceeding...");
                        return ESP_OK;
                    }
                    vTaskDelay(pdMS_TO_TICKS(10));
                }
            }
        } else {
            ESP_LOGW(TAG, "Button poll Bank 0x21 error: %s", esp_err_to_name(rc));
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        if ((esp_timer_get_time() - last_hb_us) >= 3000000LL) {
            ESP_LOGI(TAG, "Waiting for Scan button (Bank 0x21 = 0x%02X)...", last_val);
            last_hb_us = esp_timer_get_time();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return ESP_ERR_INVALID_STATE;
}

static uint16_t clamp_exp_val(uint32_t base, uint16_t pct, uint32_t lperiod)
{
    uint32_t cap = (lperiod > 64) ? (lperiod - 16) : 65500U;
    uint32_t scaled = (base * pct + 50U) / 100U;
    if (scaled < 32U) scaled = 32U;
    if (scaled > cap) scaled = cap;
    return (uint16_t)scaled;
}

esp_err_t gl843_replay_pre_stream(gl843_scan_mode_t mode)
{
    return gl843_replay_pre_stream_exp(mode, 100);
}

esp_err_t gl843_replay_pre_stream_exp(gl843_scan_mode_t mode, uint16_t exp_pct)
{
    const gl843_mode_profile_t *prof = gl843_get_mode_profile(mode);
    if (!prof) return ESP_ERR_INVALID_ARG;

    /* Optional linked CIS exposure override (Reg 0x10..0x15), safely clamped < LPERIOD-16 */
    bool patch_exp = false;
    uint8_t exp_bytes[6] = {0};
    if (exp_pct >= 50 && exp_pct <= 200 && exp_pct != 100) {
        uint8_t regs_raw[6] = {0};
        uint8_t lp_raw[2] = {0};
        bool have_exp = false, have_lp = false;
        for (size_t i = 0; i < prof->step_count; i++) {
            const gl843_seq_step_t *st = &prof->steps[i];
            if (st->op == GL843_SEQ_CTRL_OUT && st->wVal == GL843_WVAL_WRITE_REG &&
                st->arg2 >= 2 && (st->arg2 % 2) == 0) {
                const uint8_t *p = g_gl843_ctrl_pool + st->arg1;
                for (size_t k = 0; k + 1 < st->arg2; k += 2) {
                    uint8_t r = p[k], v = p[k + 1];
                    if (r >= 0x10 && r <= 0x15) {
                        regs_raw[r - 0x10] = v;
                        have_exp = true;
                    } else if (r == 0x38) {
                        lp_raw[0] = v;
                        have_lp = true;
                    } else if (r == 0x39) {
                        lp_raw[1] = v;
                        have_lp = true;
                    }
                }
            }
        }
        uint32_t lperiod = ((uint32_t)lp_raw[0] << 8) | lp_raw[1];
        if (have_exp && have_lp && lperiod > 64) {
            uint32_t br = ((uint32_t)regs_raw[0] << 8) | regs_raw[1];
            uint32_t bg = ((uint32_t)regs_raw[2] << 8) | regs_raw[3];
            uint32_t bb = ((uint32_t)regs_raw[4] << 8) | regs_raw[5];
            uint16_t nr = clamp_exp_val(br, exp_pct, lperiod);
            uint16_t ng = clamp_exp_val(bg, exp_pct, lperiod);
            uint16_t nb = clamp_exp_val(bb, exp_pct, lperiod);
            exp_bytes[0] = (uint8_t)(nr >> 8); exp_bytes[1] = (uint8_t)(nr & 0xFF);
            exp_bytes[2] = (uint8_t)(ng >> 8); exp_bytes[3] = (uint8_t)(ng & 0xFF);
            exp_bytes[4] = (uint8_t)(nb >> 8); exp_bytes[5] = (uint8_t)(nb & 0xFF);
            patch_exp = true;
            ESP_LOGI(TAG, "Exposure %u%%: R %" PRIu32 "->%u, G %" PRIu32 "->%u, B %" PRIu32 "->%u (LPERIOD=%" PRIu32 ")",
                     exp_pct, br, nr, bg, ng, bb, nb, lperiod);
        }
    }

    ESP_LOGI(TAG, "Replaying exact pre-stream sequence for %s (%u steps)...",
             prof->name, (unsigned)prof->step_count);

    uint8_t in_buf[16];
    uint8_t *patch_buf = patch_exp ? malloc(256) : NULL;
    for (size_t i = 0; i < prof->step_count; i++) {
        const gl843_seq_step_t *st = &prof->steps[i];
        switch (st->op) {
            case GL843_SEQ_CTRL_OUT: {
                const uint8_t *payload = g_gl843_ctrl_pool + st->arg1;
                if (patch_exp && patch_buf && st->wVal == GL843_WVAL_WRITE_REG &&
                    st->arg2 >= 2 && st->arg2 <= 256 && (st->arg2 % 2) == 0) {
                    bool touched = false;
                    for (size_t k = 0; k + 1 < st->arg2; k += 2) {
                        if (payload[k] >= 0x10 && payload[k] <= 0x15) {
                            touched = true;
                            break;
                        }
                    }
                    if (touched) {
                        memcpy(patch_buf, payload, st->arg2);
                        for (size_t k = 0; k + 1 < st->arg2; k += 2) {
                            uint8_t r = patch_buf[k];
                            if (r >= 0x10 && r <= 0x15) {
                                patch_buf[k + 1] = exp_bytes[r - 0x10];
                            }
                        }
                        payload = patch_buf;
                    }
                }
                esp_err_t cerr = gl843_ctrl_out(st->bReq, st->wVal, st->wIdx, payload, (uint16_t)st->arg2);
                if (cerr != ESP_OK) {
                    free(patch_buf);
                    ESP_LOGE(TAG, "pre-stream ctrl_out failed at step %u", (unsigned)i);
                    return cerr;
                }
                break;
            }

            case GL843_SEQ_CTRL_IN: {
                size_t got = 0;
                uint16_t rlen = (st->arg2 > sizeof(in_buf)) ? sizeof(in_buf) : (uint16_t)st->arg2;
                esp_err_t cerr = gl843_ctrl_in(st->bReq, st->wVal, st->wIdx, in_buf, rlen, &got);
                if (cerr != ESP_OK) {
                    free(patch_buf);
                    ESP_LOGE(TAG, "pre-stream ctrl_in failed at step %u", (unsigned)i);
                    return cerr;
                }
                break;
            }

            case GL843_SEQ_BULK_OUT: {
                esp_err_t berr = gl843_bulk_out(st->blob, st->arg2, 5000);
                if (berr != ESP_OK) {
                    free(patch_buf);
                    ESP_LOGE(TAG, "pre-stream bulk_out failed at step %u", (unsigned)i);
                    return berr;
                }
                break;
            }

            case GL843_SEQ_WAIT_REG41: {
                uint8_t mask = (uint8_t)st->arg1;
                uint8_t exp = (uint8_t)st->arg2;
                int64_t t0 = esp_timer_get_time();
                uint32_t polls = 0;
                uint8_t val = 0;
                bool matched = false;
                while ((esp_timer_get_time() - t0) < 3000000LL) {
                    polls++;
                    if (gl843_poll_status_reg(&val) == ESP_OK && (val & mask) == exp) {
                        ESP_LOGI(TAG, "wait_reg41 (mask=0x%02X, exp=0x%02X) -> 0x%02X in %" PRIu32 " polls (%" PRId64 " ms)",
                                 mask, exp, val, polls, (esp_timer_get_time() - t0) / 1000);
                        matched = true;
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(2));
                }
                if (!matched) {
                    free(patch_buf);
                    ESP_LOGE(TAG, "wait_reg41 timeout (mask=0x%02X, last=0x%02X)", mask, val);
                    return ESP_ERR_TIMEOUT;
                }
                break;
            }
        }
        if (st->delay_ms > 0) {
            vTaskDelay(pdMS_TO_TICKS(st->delay_ms));
        }
    }

    free(patch_buf);
    ESP_LOGI(TAG, "Pre-stream sequence complete.");
    return ESP_OK;
}

static esp_err_t start_interrupt_watch(void)
{
    if (!gl843_is_connected()) return ESP_ERR_INVALID_STATE;
    if (s_int_in_flight) {
        s_int_active = true;
        return ESP_OK;
    }
    xQueueReset(s_int_queue);
    s_int_active = true;
    s_int_in_flight = true;

    s_int_xfer->device_handle = s_dev_hdl;
    s_int_xfer->bEndpointAddress = GL843_EP_INT_IN;
    s_int_xfer->flags = 0;
    s_int_xfer->callback = int_xfer_cb;
    s_int_xfer->context = NULL;
    s_int_xfer->timeout_ms = 0;
    s_int_xfer->num_bytes = s_ep_int_mps ? s_ep_int_mps : 1;

    esp_err_t err = usb_host_transfer_submit(s_int_xfer);
    if (err != ESP_OK) {
        s_int_active = false;
        s_int_in_flight = false;
    }
    return err;
}

static void stop_interrupt_watch(void)
{
    s_int_active = false;
    if (s_int_in_flight && gl843_is_connected()) {
        usb_host_endpoint_halt(s_dev_hdl, GL843_EP_INT_IN);
        usb_host_endpoint_flush(s_dev_hdl, GL843_EP_INT_IN);
        usb_host_endpoint_clear(s_dev_hdl, GL843_EP_INT_IN);
        int64_t deadline = esp_timer_get_time() + 250000LL;
        while (s_int_in_flight && esp_timer_get_time() < deadline) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}

esp_err_t gl843_start_int_watch(void)
{
    return start_interrupt_watch();
}

void gl843_stop_int_watch(void)
{
    stop_interrupt_watch();
}

bool gl843_pop_int_event(uint8_t *out_ev)
{
    if (!s_int_queue || !out_ev) return false;
    gl843_int_ev_t rec = {0};
    if (xQueueReceive(s_int_queue, &rec, 0) != pdTRUE) return false;
    *out_ev = rec.ev;
    return true;
}

esp_err_t gl843_execute_eject(const gl843_mode_profile_t *prof, uint32_t blocks_read)
{
    return gl843_execute_eject_steps(prof, blocks_read, 0, false);
}

esp_err_t gl843_execute_eject_steps(const gl843_mode_profile_t *prof, uint32_t blocks_read,
                                    uint32_t steps_override, bool passthrough)
{
    if (!prof) return ESP_ERR_INVALID_ARG;
    ESP_LOGI(TAG, "Executing %s eject (%s, blocks=%" PRIu32 ", override=%" PRIu32 ")...",
             passthrough ? "passthrough (forward)" : "return (reverse)",
             prof->name, blocks_read, steps_override);

    uint8_t reg01_pair[2] = { 0x01, prof->eject_reg01 };
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, reg01_pair, 2), TAG, "ej 01");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL), TAG, "ej ext1");

    if (prof->is_duplex || prof != gl843_get_mode_profile(GL843_MODE_SIMPLEX_300_COLOR)) {
        static const uint8_t r7e[] = { 0x7E, 0x00 };
        static const uint8_t r03[] = { 0x03, 0x40 };
        ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, r7e, 2), TAG, "ej 7e");
        ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL), TAG, "ej ext2");
        ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, r03, 2), TAG, "ej 03");
        ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL), TAG, "ej ext3");
    }

    static const uint8_t r6c[] = { 0x6C, 0x80 };
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, r6c, 2), TAG, "ej 6c");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL), TAG, "ej ext4");

    uint32_t per_blk = prof->is_600dpi ? 19U : 38U;
    uint32_t extra = 1300U;
    uint32_t steps;
    if (steps_override > 0) {
        steps = steps_override;
    } else if (passthrough) {
        steps = 2500U; /* Forward past CIS & rear exit pinch rollers */
    } else {
        steps = blocks_read * per_blk + extra;
        if (steps < 3000U) steps = 3000U;
    }
    if (steps > 0xFFFFFFU) steps = 0xFFFFFFU;

    uint8_t ej_regs[10] = {
        0x02, (uint8_t)(passthrough ? 0x18 : 0x1C), 0x6A, 0x7F,
        0x3D, (uint8_t)((steps >> 16) & 0xFF),
        0x3E, (uint8_t)((steps >> 8) & 0xFF),
        0x3F, (uint8_t)(steps & 0xFF),
    };
    ESP_LOGI(TAG, "Eject steps=%" PRIu32 " (reg02=0x%02X)", steps, ej_regs[1]);
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, ej_regs, sizeof(ej_regs)), TAG, "ej regs");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL), TAG, "ej ext5");

    static const uint8_t r5b58[] = { 0x5B, 0x58, 0x5C, 0x00 };
    static const uint8_t cmd_feed[] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00 };
    static const uint8_t r5b18[] = { 0x5B, 0x18 };
    static const uint8_t r0f01[] = { 0x0F, 0x01 };

    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, r5b58, sizeof(r5b58)), TAG, "ej 5b58");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL), TAG, "ej ext6");
    ESP_RETURN_ON_ERROR(gl843_write_indirect(0x28), TAG, "ej w28");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL), TAG, "ej ext7");
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_SCAN_CMD, 0, cmd_feed, sizeof(cmd_feed)), TAG, "ej feed");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL), TAG, "ej ext8");
    ESP_RETURN_ON_ERROR(gl843_bulk_out(g_gl843_motor_eject_512, sizeof(g_gl843_motor_eject_512), 3000), TAG, "ej bulk");
    ESP_RETURN_ON_ERROR(gl843_read_ext(0x18, NULL), TAG, "ej ext18");
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, r5b18, sizeof(r5b18)), TAG, "ej 5b18");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL), TAG, "ej ext9");
    ESP_RETURN_ON_ERROR(gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_WRITE_REG, 0, r0f01, sizeof(r0f01)), TAG, "ej 0f01");
    ESP_RETURN_ON_ERROR(gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL), TAG, "ej ext10");

    /* Wait for GL843 motor controller to latch MOTOR_BUSY=1 (up to 300ms), then wait for idle */
    int64_t t0 = esp_timer_get_time();
    bool saw_busy = false;
    while ((esp_timer_get_time() - t0) < 300000LL) {
        uint8_t st = 0;
        if (gl843_poll_status_reg(&st) == ESP_OK && (st & GL843_REG41_MOTOR_BUSY) != 0) {
            saw_busy = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    while ((esp_timer_get_time() - t0) < 8000000LL) {
        uint8_t st = 0xFF;
        if (gl843_poll_status_reg(&st) == ESP_OK && (st & GL843_REG41_MOTOR_BUSY) == 0) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    int64_t elapsed_ms = (esp_timer_get_time() - t0) / 1000;
    int64_t min_ms = (int64_t)(steps / 10U);
    if (min_ms > 3000) min_ms = 3000;
    if (elapsed_ms < min_ms) {
        vTaskDelay(pdMS_TO_TICKS((uint32_t)(min_ms - elapsed_ms)));
        elapsed_ms = (esp_timer_get_time() - t0) / 1000;
    }
    ESP_LOGI(TAG, "Reverse eject complete in %" PRId64 " ms (saw_busy=%d).", elapsed_ms, (int)saw_busy);
    return ESP_OK;
}

esp_err_t gl843_run_block_scan(gl843_scan_mode_t mode, uint32_t max_blocks, uint32_t block_timeout_ms,
                               gl843_eject_mode_t eject_mode, gl843_block_cb_t block_cb, void *user_ctx,
                               uint32_t *out_blocks_read)
{
    const gl843_mode_profile_t *prof = gl843_get_mode_profile(mode);
    if (!prof) return ESP_ERR_INVALID_ARG;

    uint8_t *pix_buf = heap_caps_malloc(prof->pix_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pix_buf) {
        pix_buf = malloc(prof->pix_len);
    }
    uint8_t *st_buf = malloc(prof->st_len);
    if (!pix_buf || !st_buf) {
        free(pix_buf);
        free(st_buf);
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = ESP_OK;
    uint32_t blocks_read = 0;
    int32_t trailing_left = -1;
    bool seen_paper = false;
    uint32_t dark_streak = 0;
    uint32_t dark_stop_blocks = prof->is_600dpi ? 2U : 1U;

    /* Continuous watch: never halt/flush/clear EP 0x83 around scan; drain pre-stream events first */
    if (!s_int_in_flight && start_interrupt_watch() != ESP_OK) {
        ESP_LOGW(TAG, "Failed to start EP 0x83 interrupt watch");
    } else {
        gl843_int_ev_t pre_ev = {0};
        while (xQueueReceive(s_int_queue, &pre_ev, 0) == pdTRUE) {
            ESP_LOGI(TAG, "Pre-stream EP 0x83 drained: 0x%02X (len=%u, t=%" PRIu32 " ms)",
                     pre_ev.ev, pre_ev.len, pre_ev.t_ms);
        }
    }

    uint16_t trailing_cfg = prof->trailing_blocks;

    for (uint32_t block_idx = 1; block_idx <= max_blocks; block_idx++) {
        if (trailing_left < 0) {
            gl843_int_ev_t rec = {0};
            while (xQueueReceive(s_int_queue, &rec, 0) == pdTRUE) {
                ESP_LOGI(TAG, "EP 0x83 Event: 0x%02X (len=%u, t=%" PRIu32 " ms) at block %" PRIu32 " (seen_paper=%d)",
                         rec.ev, rec.len, rec.t_ms, block_idx, (int)seen_paper);
                /* Fallback only if paper was never seen optically (e.g. pitch-black media) */
                if (!seen_paper && (rec.ev & GL843_INT_ADF_SENSOR) != 0 && block_idx >= 15) {
                    trailing_left = (int32_t)trailing_cfg;
                    ESP_LOGI(TAG, "EP 0x83 0x20 fallback at blk=%" PRIu32 ", reading %u trailing...",
                             block_idx, trailing_cfg);
                    break;
                }
            }
        }

        err = gl843_ctrl_out(GL843_BREQ_BLOCK, GL843_WVAL_SCAN_CMD, 0, prof->scan_cmd, sizeof(prof->scan_cmd));
        if (err != ESP_OK) break;
        err = gl843_read_ext(GL843_EXTBANK_SCAN_POLL, NULL);
        if (err != ESP_OK) break;

        size_t got_pix = 0;
        int64_t t0 = esp_timer_get_time();
        err = gl843_bulk_in_exact(pix_buf, prof->pix_len, block_timeout_ms, &got_pix);
        int64_t dt_ms = (esp_timer_get_time() - t0) / 1000;
        if (err != ESP_OK || got_pix < prof->pix_len) {
            ESP_LOGE(TAG, "Block %" PRIu32 " pixel read failed: got %u/%u B (%s)",
                     block_idx, (unsigned)got_pix, (unsigned)prof->pix_len, esp_err_to_name(err));
            if (err == ESP_OK) err = ESP_ERR_INVALID_SIZE;
            break;
        }

        size_t got_st = 0;
        err = gl843_bulk_in_exact(st_buf, prof->st_len, block_timeout_ms, &got_st);
        if (err != ESP_OK || got_st < prof->st_len) {
            ESP_LOGE(TAG, "Block %" PRIu32 " tail read failed: got %u/%u B (%s)",
                     block_idx, (unsigned)got_st, prof->st_len, esp_err_to_name(err));
            if (err == ESP_OK) err = ESP_ERR_INVALID_SIZE;
            break;
        }

        blocks_read = block_idx;

        uint8_t min_p = 255, max_p = 0;
        uint64_t sum_p = 0;
        for (size_t k = 0; k < prof->pix_len; k++) {
            uint8_t p = pix_buf[k];
            if (p < min_p) min_p = p;
            if (p > max_p) max_p = p;
            sum_p += p;
        }
        double mean_p = (double)sum_p / prof->pix_len;

        /* Check line 7 (last full line inside pix_buf): empty roller has mean < 4 and < 1% pixels > 20 */
        const size_t line_bytes = (prof->pix_len + prof->st_len) / 8U;
        const size_t tail_off = line_bytes * 6U;
        uint32_t tail_gt20 = 0;
        uint64_t tail_sum = 0;
        if (tail_off + line_bytes <= prof->pix_len) {
            for (size_t k = tail_off; k < tail_off + line_bytes; k++) {
                uint8_t p = pix_buf[k];
                if (p > 20) tail_gt20++;
                tail_sum += p;
            }
        }
        double tail_mean = (line_bytes > 0) ? ((double)tail_sum / line_bytes) : mean_p;

        if (!seen_paper && mean_p >= 10.0) {
            seen_paper = true;
            dark_streak = 0;
            ESP_LOGI(TAG, "Paper entered CIS at block %" PRIu32 " (mean=%.1f max=%u)",
                     block_idx, mean_p, max_p);
        } else if (seen_paper && block_idx >= 15) {
            if (tail_mean < 4.0 && (tail_gt20 * 100U) < line_bytes) {
                dark_streak++;
            } else {
                dark_streak = 0;
            }
        }

        if (block_idx == 1 || (block_idx % 25) == 0 || trailing_left >= 0 || dark_streak > 0) {
            ESP_LOGI(TAG, "Block %03" PRIu32 "/%03" PRIu32 " | %u B in %" PRId64 " ms | Pixels min=%u max=%u mean=%.1f",
                     block_idx, max_blocks, (unsigned)(prof->pix_len + prof->st_len), dt_ms,
                     min_p, max_p, mean_p);
        }

        if (block_cb) {
            if (!block_cb(block_idx, pix_buf, prof->pix_len, st_buf, prof->st_len, user_ctx)) {
                ESP_LOGW(TAG, "Scan aborted by block callback at block %" PRIu32, block_idx);
                break;
            }
        }

        if (seen_paper && dark_streak >= dark_stop_blocks) {
            ESP_LOGI(TAG, "Optical EOP reached at block %" PRIu32 " (%" PRIu32 " empty blocks, mean=%.1f max=%u)!",
                     block_idx, dark_streak, mean_p, max_p);
            break;
        }
        if (trailing_left >= 0) {
            trailing_left--;
            if (trailing_left <= 0) {
                ESP_LOGI(TAG, "Dynamic end-of-page reached at block %" PRIu32 "!", block_idx);
                break;
            }
        }
    }

    if (out_blocks_read) *out_blocks_read = blocks_read;
    if (err == ESP_OK && eject_mode != GL843_EJECT_NONE) {
        gl843_execute_eject_steps(prof, blocks_read, 0, eject_mode == GL843_EJECT_PASSTHROUGH);
        gl843_safe_stop();
    } else if (err != ESP_OK) {
        gl843_safe_stop();
    }

    free(pix_buf);
    free(st_buf);
    return err;
}
