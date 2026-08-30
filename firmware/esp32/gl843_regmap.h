/* GL843 Register Map for Plustek MobileOffice D600 (ESP32-S3) */
#ifndef GL843_REGMAP_H
#define GL843_REGMAP_H
#include <stdint.h>

/* USB Vendor IDs */
#define GL843_VID  0x07B3
#define GL843_PID  0x0C27

/* Control Transfer */
#define GL843_CTRL_OUT  0x40
#define GL843_CTRL_IN   0xC0
#define GL843_REQ_WRITE 0x0C
#define GL843_REQ_READ  0x0C
#define GL843_REQ_BLOCK 0x04

/* wValue constants */
#define GL843_WVAL_WRITE_INDIRECT  0x0083
#define GL843_WVAL_READ_INDIRECT   0x0084
#define GL843_WVAL_READ_EXT        0x008E
#define GL843_WVAL_WRITE_EXT       0x008C
#define GL843_WVAL_WRITE_REGBLOCK  0x0083
#define GL843_WVAL_SCAN_CMD        0x0082

/* Indirect register addresses (write to REG 0, then read REG 0) */
#define GL843_INDIREG_CHIP_VERSION   0x06
#define GL843_INDIREG_DEVICE_STATUS  0x41
#define GL843_INDIREG_MOTOR_STATUS   0x42
#define GL843_INDIREG_SENSOR_STATUS  0x43

/* Device status values */
#define GL843_STATUS_READY           0xC0
#define GL843_STATUS_IDLE            0xC8
#define GL843_STATUS_SCANNING        0x00
#define GL843_STATUS_SCAN_DONE       0xA2

/* Extended register banks */
#define GL843_EXTBANK_IDLE_POLL      0x32
#define GL843_EXTBANK_SCAN_POLL      0x20

/* Endpoints */
#define GL843_EP_BULK_IN   0x81
#define GL843_EP_BULK_OUT  0x02

/* GL843 Registers */
#define GL843_REG_SCAN                 0x01
#define GL843_REG_STRPIXEL             0x02
#define GL843_REG_ENDPIXEL             0x03
#define GL843_REG_DPIHW                0x04
#define GL843_REG_STRPIXEL_H           0x05
#define GL843_REG_LPERIOD              0x06
#define GL843_REG_DUMMY                0x08
#define GL843_REG_DUMMY_H              0x09
#define GL843_REG_MAXWD                0x0A
#define GL843_REG_MAXWD_H              0x0B
#define GL843_REG_CCDLMT               0x0C
#define GL843_REG_CCDLMT_H             0x0D
#define GL843_REG_DPISET               0x10
#define GL843_REG_DPISET_H             0x11
#define GL843_REG_LINCNT               0x12
#define GL843_REG_LINCNT_H             0x13
#define GL843_REG_LINCNT_HH            0x14
#define GL843_REG_LINCNT_HHH           0x15
#define GL843_REG_STEPNO               0x16
#define GL843_REG_STEPSEL              0x17
#define GL843_REG_FWDSTEP              0x18
#define GL843_REG_BWDSTEP              0x19
#define GL843_REG_FASTNO               0x1A
#define GL843_REG_FSTPSEL              0x1B
#define GL843_REG_SCANMOD              0x1C
#define GL843_REG_SCANMOD_H            0x1D
#define GL843_REG_MTRPWM               0x1E
#define GL843_REG_FASTPWM              0x1F
#define GL843_REG_CHSET                0x20
#define GL843_REG_DPISET2              0x21
#define GL843_REG_GAINR                0x22
#define GL843_REG_GAING                0x23
#define GL843_REG_GAINB                0x24
#define GL843_REG_OFFSETR              0x25
#define GL843_REG_OFFSETG              0x26
#define GL843_REG_OFFSETB              0x27
#define GL843_REG_GMMZR                0x28
#define GL843_REG_GMMZG                0x29
#define GL843_REG_GMMZB                0x2A
#define GL843_REG_DATAENB              0x2C
#define GL843_REG_DATAENB_H            0x2D
#define GL843_REG_EXPR                 0x2E
#define GL843_REG_EXPG                 0x2F
#define GL843_REG_EXPB                 0x30
#define GL843_REG_EXPR_H               0x31
#define GL843_REG_EXPG_H               0x32
#define GL843_REG_EXPB_H               0x33
#define GL843_REG_EXPDMY               0x34
#define GL843_REG_EXPDMY_H             0x35
#define GL843_REG_TGW                  0x36
#define GL843_REG_TGW_H                0x37
#define GL843_REG_TGMODE               0x38
#define GL843_REG_TGTIME               0x39
#define GL843_REG_MULDMYLN             0x3D
#define GL843_REG_MULDMYLN_H           0x3E
#define GL843_REG_STAGGER              0x3F
#define GL843_REG_GMMFFR               0x52
#define GL843_REG_GMMFFG               0x53
#define GL843_REG_GMMFFB               0x54
#define GL843_REG_GMMNRR               0x55
#define GL843_REG_GMMNGG               0x56
#define GL843_REG_GMMNBB               0x57
#define GL843_REG_RGMM_Z               0x58
#define GL843_REG_RGMM_N               0x59
#define GL843_REG_RGMM_F               0x5A
#define GL843_REG_SHDOWN0              0x5E
#define GL843_REG_SHDOWN1              0x5F
#define GL843_REG_GAIN4                0x67
#define GL843_REG_GAIN4_H              0x68
#define GL843_REG_BITSET               0x69
#define GL843_REG_MOTORCTL             0x6A
#define GL843_REG_MOTORCTL_H           0x6B
#define GL843_REG_MTRCUR               0x6C
#define GL843_REG_MTRCUR_H             0x6D
#define GL843_REG_FASTCUR              0x6E
#define GL843_REG_FASTCUR_H            0x6F
#define GL843_REG_HISPD                0x70
#define GL843_REG_HISPD2               0x71
#define GL843_REG_HISPD3               0x72
#define GL843_REG_HISPD4               0x73
#define GL843_REG_DOCJAM               0x74
#define GL843_REG_DOCJAM_H             0x75
#define GL843_REG_MOTMFLG              0x76
#define GL843_REG_MOTMFLG_H            0x77
#define GL843_REG_HISPDFLG             0x78
#define GL843_REG_HISPDFLG_H           0x79
#define GL843_REG_Z1MOD                0x7A
#define GL843_REG_Z1MOD_H              0x7B
#define GL843_REG_Z2MOD                0x7C
#define GL843_REG_Z2MOD_H              0x7D
#define GL843_REG_RFHSET               0x7E
#define GL843_REG_RFHSET_H             0x7F
#define GL843_REG_SCANRESET            0x80
#define GL843_REG_MOTORENB             0x81
#define GL843_REG_SCANFED              0x82
#define GL843_REG_DATAENB2             0x83
#define GL843_REG_LAMPSTS              0x84
#define GL843_REG_CHKVER               0x85
#define GL843_REG_HOMESNR              0x86
#define GL843_REG_ADFSNR               0x87
#define GL843_REG_DOCSNR               0x8A
#define GL843_REG_ENBDRAM              0x8C
#define GL843_REG_DRAMSEL              0x8D
#define GL843_REG_M16DRAM              0x8E
#define GL843_REG_GPO0_7               0x9D
#define GL843_REG_GPO8_15              0x9E
#define GL843_REG_GPO16_23             0x9F
#define GL843_REG_GPOE0_7              0xA0
#define GL843_REG_GPOE8_15             0xA1
#define GL843_REG_GPOE16_23            0xA2
#define GL843_REG_GPI0_7               0xA3
#define GL843_REG_GPI8_15              0xA4
#define GL843_REG_GPI16_23             0xA5
#define GL843_REG_SCANCNT              0xA6
#define GL843_REG_SCANCNT_H            0xA7
#define GL843_REG_SCANCNT_HH           0xA8
#define GL843_REG_SCANFSH              0xA9
#define GL843_REG_SHDAREA              0xAA
#define GL843_REG_CLKSET               0xAB
#define GL843_REG_COMPENB              0xAC
#define GL843_REG_TRUEGRAY             0xAD
#define GL843_REG_CISSET               0xAE
#define GL843_REG_DVDSET               0xAF
#define GL843_REG_MTRTBL               0xB0
#define GL843_REG_MTRTBL_H             0xB1

/* SCAN_CMD (bReq=4, wVal=0x0082) */
typedef struct __attribute__((packed)) {
    uint8_t  direction;   /* 0x01=feed, 0x00=read */
    uint8_t  mode_flags;  /* 0x00=normal, 0x11=duplex? */
    uint8_t  opcode;      /* 0x00=feed cmd, 0x82=data read */
    uint8_t  reserved;
    uint16_t size;        /* LE: transfer size (motor steps or bytes) */
    uint16_t reserved2;
} gl843_scan_cmd_t;

#endif