/*
 * gl843_regmap.h — Plustek MobileOffice D600 / GL843 Hardware SSOT Constants
 * Derived strictly from docs/HARDWARE_SSOT.md.
 */

#ifndef GL843_REGMAP_H
#define GL843_REGMAP_H

#include <stdint.h>

/* USB Device & Endpoints */
#define GL843_VID                   0x07B3
#define GL843_PID                   0x0C27
#define GL843_IFACE_NUM             0

#define GL843_EP_BULK_IN            0x81
#define GL843_EP_BULK_OUT           0x02
#define GL843_EP_INT_IN             0x83

/* Control Transfer Requests */
#define GL843_BMREQ_OUT             0x40
#define GL843_BMREQ_IN              0xC0
#define GL843_BREQ_BLOCK            0x04    /* wLength >= 2 */
#define GL843_BREQ_SINGLE           0x0C    /* wLength < 2  */

#define GL843_WVAL_SCAN_CMD         0x0082
#define GL843_WVAL_WRITE_REG        0x0083
#define GL843_WVAL_READ_REG         0x0084
#define GL843_WVAL_WRITE_EXT        0x008C
#define GL843_WVAL_READ_EXT         0x008E

/* Indirect / Extended Polling Addresses */
#define GL843_INDIREG_STATUS        0x41    /* Bit 3 (0x08) active-low paper entry, Bit 0 (0x01) motor busy, Bit 6 (0x40) FIFO empty */
#define GL843_EXTBANK_SCAN_POLL     0x20
#define GL843_EXTBANK_GPIOB         0x21    /* Bit 2 (0x04) Scan button, Bit 5 (0x20) ADF sensor */
#define GL843_EXTBANK_IDLE_POLL     0x32

/* Bitmasks */
#define GL843_REG41_MOTOR_BUSY      0x01
#define GL843_REG41_PAPER_EMPTY     0x08    /* 0 = paper present, 1 = slot empty */
#define GL843_REG41_FIFO_EMPTY      0x40

#define GL843_BANK21_BUTTON         0x04    /* Active-high physical scan button */
#define GL843_BANK21_ADF_SENSOR     0x20    /* Paper inside feed zone (can latch after replug) */

#define GL843_INT_BUTTON            0x04
#define GL843_INT_ADF_SENSOR        0x20

/* Timing (ms) */
#define GL843_LOAD_SETTLE_DELAY_MS  718     /* LoadDelay=680ms + USB overhead */

#endif /* GL843_REGMAP_H */
