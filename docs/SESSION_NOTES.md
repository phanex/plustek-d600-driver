# Plustek MobileOffice D600 — Reverse Engineering Session Notes

**Date:** 2026-07-02
**Goal:** Extract USB protocol for ESP32-S3 implementation (simplex scan, receipt scanning)
**Chipset:** Genesys Logic GL843 USB 0x07B3:0x0C27 (vendor class 0xFF)

---

## 1. Project File Inventory

```
C:\Workbench\scanner\
├── capture.json              Wireshark/USBPcap JSON export (285 MB, 36873 packets, device=9)
├── capture.txt               Same capture, text format (133 MB)
├── capture.pcapng             Raw pcap (91 MB)
├── capture.pcap               Raw pcap (52 MB)
├── parse_capture.py           Main parser: JSON -> CSV + Markdown + C header
├── analyze_poll.py            Polling protocol analysis script
├── debug_frames.py            Frame structure debugger
├── debug_phases.py            Phase detection debugger
│
├── scanner_commands.csv       Parsed USB packets with register annotations (19255 rows)
├── scanner_protocol.md        Full protocol analysis report (human-readable)
├── gl843_regmap.h             GL843 register definitions for ESP32-S3
├── gl843_driver.h             ESP32-S3 driver header (API + constants)
├── gl843_driver.c             ESP32-S3 driver implementation (600+ lines)
├── SESSION_NOTES.md           This file
│
├── linux.drv/                 Extracted .deb package (Linux SANE drivers)
│   ├── libsane-pl84x.so.1.0.25      (728 KB) Main SANE backend — DECOMPILED
│   ├── libsane-plustek_84x_A320.so  (345 KB) A320 variant — same GL843 family
│   ├── libsane-pl12x.so.1.0.25      (938 KB) Related GL12x chipset
│   ├── Plustek_Gl84x.reg            (10 KB) Register initialization sequences
│   ├── module.ini                    Device-to-module mapping
│   ├── pl84x.conf                    Lists D600 as usb 0x07b3 0x0c27
│   ├── LinuxActionII                 (982 KB) Main scanner GUI binary
│   └── deviceCap.json               Device capabilities (D600: duplex1=1, 600DPI, colorMode=7)
│
├── win.drv/                   Extracted Windows driver
│   ├── 7C1U_X64.inf                  INF file: USB\VID_07b3&PID_0c27
│   ├── WIA7C105.dll                  WIA microdriver
│   └── Install64.ini
│
├── decompile/                 Decompiled SANE backend output
│   ├── binaryninja/                 Binary Ninja output (37811 lines)
│   └── hexrays/                     Hex-Rays IDA output (51676 lines) — BETTER QUALITY
│
└── debug/
    └── szAddLog.log            App-level debug log (13 lines, limited value)
```

---

## 2. USB Protocol Structure

### 2.1 Control Transfer Commands

| bmReqType | bReq | wValue | Name | Usage |
|-----------|------|--------|------|-------|
| 0x40 | 12 | 0x0083 | WRITE_INDIRECT | Set indirect register address (data=addr byte) |
| 0xC0 | 12 | 0x0084 | READ_INDIRECT | Read from current indirect address |
| 0xC0 | 12 | 0x008E | READ_EXT | Read extended register (wIndex=bank number) |
| 0x40 | 12 | 0x008C | WRITE_EXT | Write extended register |
| 0x40 | 4 | 0x0083 | WRITE_REGBLOCK | Write multiple regs (data=addr,val pairs) |
| 0x40 | 4 | 0x0082 | SCAN_CMD | 8-byte scan control command |

### 2.2 bRequest Selection (Confirmed by Hex-Rays decompilation)

**Source:** `decompile/hexrays` line 32149, function `sub_324E0`:
```c
bRequest = (wLength < 2) ? 12 : 4;
```

### 2.3 Bulk Endpoints

| EP | Dir | MaxPkt | Usage |
|----|-----|--------|-------|
| 0x81 | IN | 512 | Scanner image data output |
| 0x02 | OUT | 512 | Host commands to scanner |

---

## 3. GL843 Indirect Addressing Protocol

GL843 uses **register 0** as an indirect addressing mechanism:

```
Step 1: WRITE_REG(0, ADDR)    — Set pointer to internal register ADDR
Step 2: READ_EXT(bank=0x32)   — Extended status read (always returns 0x55 when online)
Step 3: READ_REG(0)           — Returns value at indirect address ADDR
```

### 3.1 Key Indirect Register Addresses

| Address | Name | Idle Value | Description |
|---------|------|-----------|-------------|
| 0x06 | CHIP_VERSION | 0x18 | GL843 chip version / init status |
| 0x41 | DEVICE_STATUS | 0xC8 | Main scanner status |
| 0x42 | MOTOR_STATUS | — | Motor state |
| 0x43 | SENSOR_STATUS | — | Paper sensors + button GPIO |
| 0x44 | ERROR_FLAGS | — | Error conditions |

### 3.2 Status Values (from indirect read 0x41)

| Value | Meaning |
|-------|---------|
| 0xC8 | IDLE — scanner ready, no paper |
| 0xC0 | READY — scanner alive |
| 0x00 | SCANNING — active data transfer |
| 0xC4 | Paper detected |
| 0x17 | Waiting for motor |
| 0x22 | Data ready for read |
| 0x30 | Line scanning active |
| 0xA2 | Scan complete |
| 0xE0 | End of document |
| 0xE1 | Error state |

### 3.3 Extended Register Banks

| Bank | Phase | Description |
|------|-------|-------------|
| 0x32 (50) | init/idle | General device status (returned always 0x55) |
| 0x20 (32) | scan | Scan status polling (6025 reads in capture) |
| 0x33 (51) | init | One-time read during init (returned 0x20) |
| 0x21 (33) | init | GPIOB read (for button, Linux/SANE only) — NOT in Windows capture |

---

## 4. Protocol Phases (from USB capture)

### Phase 1: INIT (frames 1-804)
- Standard USB enumeration (GET_DESCRIPTOR, SET_CONFIGURATION)
- Continuous polling loop:
  ```
  WRITE_INDIRECT(0x41) -> READ_EXT(0x32) -> READ_INDIRECT -> 0xC8
  ```
- 812 control packets (setup frames only)

### Phase 2: PRESCAN (frames 805-811)
- bReq=4 WRITE_REGBLOCK commands (3 packets):
  - Frame 1612: wLen=16, regs=(LPERIOD, EXPxx, MULTDLMY) 
  - Frame 1616: wLen=4, regs=(GMMNRR, GMMNGG)
  - Frame 1624: SCAN_CMD FEED (0x01,0x00,0x00,0x00,0x40,0x02,0x00,0x00) size=576

### Phase 3: SCAN (frames 812-3053)
- 1644 bulk packets + 1409 control packets
- **Bulk cluster 1** (frames 1628-1629): EP 0x02 OUT (512 bytes + zero-length status)
  - 1 sec gap
- **Bulk cluster 2** (frames 1888-6093, 5.86 sec):
  - 20x EP 0x02 OUT (commands: 14848, 1536, 512, 64 bytes)
  - 1622x EP 0x81 IN (scan data: mostly 29696 bytes, some 18432/64/168)
  - Interspersed with SCAN_CMD and register polling

### Phase 4: POSTSCAN (frames 3054-19255)
- Return to idle polling (15390 control packets)
- Cleanup bReq=4 commands at frames 6096, 6100, 6344, 6348

---

## 5. SCAN_CMD Structure (8 bytes)

From capture analysis:

| Byte | Field | Values | 
|------|-------|--------|
| 0 | direction | 0x01=FEED (motor feed), 0x00=SCAN_READ (read data) |
| 1 | mode_flags | 0x00=normal, 0x11=ADF/duplex mode |
| 2 | opcode | 0x00=feed command, 0x82=scan data read command |
| 3 | reserved | 0x00 |
| 4-5 | size | Little-endian uint16 |
| 6-7 | reserved | 0x0000 |

### Known SCAN_CMD Patterns:

| Hex | Direction | Size | Interpretation |
|-----|-----------|------|----------------|
| `01:00:00:00:40:02:00:00` | FEED | 576 | Paper bite/feed |
| `01:00:00:00:08:3B:00:00` | FEED | 15112 | Start scan + feed |
| `00:00:82:00:40:74:00:00` | READ | 29760 | Read scan data block |
| `00:11:82:00:40:00:00:00` | READ | 0x0040 | Duplex/ADF mode switch |
| `00:00:82:00:A8:48:00:00` | READ | 18536 | Final scan data read |

---

## 6. Button and Sensor Protocol

### 6.1 Button Configuration (from Plustek_Gl84x.reg)
```
BUTTONS = 7       (7 logical buttons)
BUTTONID = 12,40,4,8,32,64,96   (button bit masks)
```

### 6.2 GPIO Registers

| Reg | Addr | Description |
|-----|------|-------------|
| GPO0_7 | 0x9D | GPIO outputs 0-7 |
| GPO8_15 | 0x9E | GPIO outputs 8-15 |
| GPO16_23 | 0x9F | GPIO outputs 16-23 |
| GPOE0_7 | 0xA0 | Output enable 0-7 |
| GPOE8_15 | 0xA1 | Output enable 8-15 |
| GPOE16_23 | 0xA2 | Output enable 16-23 |
| GPI0_7 | 0xA3 | GPIO inputs 0-7 (button + sensors) |
| GPI8_15 | 0xA4 | GPIO inputs 8-15 |
| GPI16_23 | 0xA5 | GPIO inputs 16-23 |

### 6.3 Sensor Registers (Standard GL843)

| Reg | Addr | Description |
|-----|------|-------------|
| HOMESNR | 0x86 | Home position sensor |
| ADFSNR | 0x87 | ADF paper sensor |
| DOCSNR | 0x8A | Document sensor |
| MOTMFLG | 0x76 | Motor flag |
| SCANFSH | 0xA9 | Scan finished status |
| DOCJAM | 0x74 | Document jam detect |

**NOTE:** In the capture, no direct reads of these sensor registers were observed. Sensors are likely accessed via the indirect addressing mechanism (register 0x43 = SENSOR_STATUS).

---

## 7. Paper Feeding Protocol ("Bite")

1. Document inserted -> DEVICE_STATUS (indirect 0x41) changes from 0xC8
2. Driver sends SCAN_CMD FEED (576 motor steps):
   `01:00:00:00:40:02:00:00`
3. Motor pulls paper ~5-10mm
4. Scanner waits for button press or automatic scan trigger

---

## 8. Key Decompilation Findings (Hex-Rays)

### 8.1 Core Register Access (`sub_324E0`, line 32149)
```c
v9 = sanei_usb_control_msg(
    v6,                              // device number
    v8,                              // bmRequestType: 0x40 or 0xC0
    *(DWORD*)(a3 + 4) < 2u ? 12 : 4,  // bRequest: 12 or 4
    *(DWORD*)a3,                     // wValue
    *(DWORD*)(a3 + 16),              // wIndex
    *(DWORD*)(a3 + 4),               // wLength
    *(QWORD*)(a3 + 8));              // data pointer
```

### 8.2 SANE API Functions
```
j_sane_pl84x_init()            -> libusb_init, get devices
j_sane_pl84x_open()            -> libusb_open, claim interface
j_sane_pl84x_get_option_descriptor() -> register enumeration
j_sane_pl84x_control_option()  -> w_SCAN, w_DPIHW, etc.
j_sane_pl84x_start()           -> scan start
j_sane_pl84x_read()            -> bulk read loop
j_sane_pl84x_cancel()          -> scan cancel
j_sane_pl84x_close()           -> release, close
```

### 8.3 Key Function Pointers (from .so strings)
- `g_pfn_motor` — motor control function
- `g_pfn_control` — control transfer function
- `g_pfn_register` — register access function
- `g_pfn_scan` — scan data function
- `g_pfn_afe` — AFE chip configuration (WM8140/9826/8199/8236)

### 8.4 State Tracking Variables
- `g_AdfCap` — ADF capability
- `g_AdfScanningState` — ADF scanning state
- `g_fPrefetchScan` — prefetch scan flag
- `g_fAutoAdfScanning` — auto ADF scanning
- `g_fDirectScan` — direct scan mode
- `g_last_scan_property` — last scan properties
- `g_last_start_scan` — last start scan timestamp

---

## 9. Known Register Addresses (non-indirect)

From GL843 datasheet + SANE option names + .reg file cross-reference:

| Addr | SANE Name | Description |
|------|-----------|-------------|
| 0x01 | SCAN | Scan control (bit0=start, bit1=reset) |
| 0x04 | DPIHW | Hardware DPI base |
| 0x06 | LPERIOD | Line period |
| 0x10-11 | DPISET | DPI divider (16-bit) |
| 0x12-15 | LINCNT | Line counter (32-bit) |
| 0x16 | STEPNO | Motor steps per line |
| 0x17 | STEPSEL | Step select / motor mode |
| 0x18 | FWDSTEP | Forward step count |
| 0x19 | BWDSTEP | Backward step count |
| 0x1A | FASTNO | Fast feed step count |
| 0x1C | SCANMOD | Scan mode (0=mono,1=color,2=lineart) |
| 0x1E | MTRPWM | Motor PWM |
| 0x20 | CHSET | Channel count (1=mono, 3=RGB) |
| 0x22-24 | GAINx | RGB gains |
| 0x2E-30 | EXPx | RGB exposure times |
| 0x38-39 | TG/TGMODE | AFE timing generator |
| 0x3F | STAGGER | Line stagger |
| 0x67 | GAIN4 | Sensor gain 4 |
| 0x6C | MTRCUR | Motor current |
| 0x70 | HISPD | High speed |
| 0x80 | SCANRESET | Scan reset / lamp |
| 0x81 | MOTORENB | Motor enable |
| 0x82 | SCANFED | Scan feed control |
| 0x8C | ENBDRAM | Enable DRAM |
| 0xAB | CLKSET | System clock |
| 0xA6-A8 | SCANCNT | Scan count (24-bit) |
| 0xA9 | SCANFSH | Scan finished |
| 0x9D-9F | GPOx | GPIO output |
| 0xA0-A2 | GPOEx | GPIO output enable |
| 0xA3-A5 | GPIx | GPIO input |

**Complete map:** See `gl843_regmap.h` (80+ registers defined).

---

## 10. Device Capabilities (from deviceCap.json)

```json
{
    "devicekey": "7C6U",
    "sourceFlag": "2",           // ADF/sheet-fed only
    "duplex1": "1",              // DUPLEX SUPPORTED (EP1/back sensor)
    "maxDPI1": "600",            // Max 600 DPI
    "colorMode1": "7",           // BW(1)+Gray(2)+Color(4)=7
    "multifeedDetect1": "0",     // No multi-feed detection
    "dpiList1": "100,200,300,400,500,600"
}
```

---

## 11. Things to Do in Next Session

### HIGH PRIORITY

1. **Button GPIO mask for D600** — Need capture with button press events to determine exact GPIO pins. The .reg file has button bit masks (12,40,4,8,32,64,96) but pin mapping is unknown.

2. **Validate gl843_driver.c** with actual ESP32-S3 hardware:
   - Test USB enumeration and interface claiming
   - Verify ctrl_transfer works (bReq 12 vs 4 selection)
   - Test indirect register read/write
   - Test bulk reads from EP 0x81

3. **Decipher scan data format** — 29696 bytes per line with CHSET=3 (RGB). Likely format:
   - If 600 DPI @ ~5104 pixels = 5104 x 3 channels x 2 bytes/pixel = 30624 bytes (close to 29696)
   - Determine if 16-bit or 8-bit per channel

4. **Test paper sensor polling** — Verify that DEVICE_STATUS (0x41) changes on paper insertion

### MEDIUM PRIORITY

5. **Decompile additional libraries** (under 2MB each):
   - `libsane-plustek_84x_A320.so` (345 KB) — same GL843 family, likely identical reg access
   - `LinuxActionII` (982 KB) — main scanner application binary with button/feed logic

6. **Capture duplex scan** — Separate USBPcap capture with duplex scan enabled. Will show:
   - Does D600 use separate EP (e.g., 0x83) for back sensor?
   - Or does it use SCAN_CMD.mode_flags=0x11 with same EP?

7. **Test init sequence** — Write the register blocks from capture to scanner and verify status transitions

### LOW PRIORITY

8. **LED control** — Scan LED registers (LEDCNT, LEDADD) for scanner indicator light
9. **Motor calibration** — Understand MTRTBL register for motor speed profiles
10. **AFE configuration** — WM8140/9826/8199/8236 AFE chip register sequences

---

## 12. Known Issues / Open Questions

1. **Register address mapping** — The GL843 datasheet register addresses may differ from actual silicon. Need to verify by writing known values and reading back.

2. **Indirect register 0x43 (SENSOR_STATUS)** — Not observed in this capture. Button/sensor reads may use a different mechanism. Need capture with button events.

3. **AFE chip model** — Unknown which AFE chip D600 uses (WM8140, WM9826, WM8199, or WM8236). Affects exposure/gain register values.

4. **Duplex implementation** — Confirmed supported but no capture data. May use:
   - EP 0x83 for back-side data
   - SCAN_CMD mode_flags=0x11 (observed once in capture)
   
5. **SDK-level protocol** — libplkscansdk may add higher-level framing (packet headers, checksums) beyond raw GL843 registers. Need to test if direct register access works or if SDK wrappers are required.

---

## 13. Key Corrections from Verification

### 13.1 Button Handling — CRITICAL FINDING

**Previous assumption:** Button is polled via USB READ_EXT(wIdx=33) every 2 seconds.

**Verified fact:**
- The SANE backend (`sub_2E8A0`) DOES implement GPIOB polling via wIdx=33
- BUT this capture was made on **Windows** using WIA driver (`usbscan.sys + WIA7C105.dll`)
- Windows uses **STI/WIA event mechanism**, not USB GPIOB polling
- In this capture, wIdx=33 appears **only once** (frame 17, init phase)
- The scan in this capture was **software-triggered** (DocuAction app), not button-triggered

**Implication for ESP32-S3:**
- Do NOT implement USB button polling (it's Linux/SANE-specific)
- Use **software trigger** from host, or local GPIO button on ESP32
- The SANE backend's button logic (`sub_20080`) is reference-only for Linux compatibility

### 13.2 Scan Sequence — CORRECTED

**Previous assumption:** Paper bite → immediate scan.

**Verified fact:**
```
F1624: SCAN_CMD FEED 512        ← initial bite
F1628-1629: BULK OUT 512 → 0   ← motor

F1884: SCAN_CMD FEED 15112      ← advance to sensor
F1888: BULK OUT 14848           ← SETUP data (not scan data!)
F1890: BULK OUT 512 → 0         ← more setup
F1902: SCAN_CMD FEED 15112      ← advance again
F1930-2038: 7x FEED 512-1536    ← final positioning

F2780: SCAN_CMD READ 29760      ← FIRST SCAN DATA
F2780-6020: ~380 blocks         ← main scan data
F6028: SCAN_CMD READ 18600      ← last partial block
F6088: SCAN_CMD FEED 512        ← eject
```

**Total:** 9 FEED commands between bite and scan data. ~3 seconds delay.

### 13.3 Frame 1888 — CORRECTED

**Previous assumption:** Frame 1888 = scan data.

**Verified fact:** Frame 1888 = **BULK OUT 14848 bytes** (setup data TO scanner). Scan data starts at **frame 2780** (BULK IN 29696 bytes).

---

## 14. How to Resume This Session

Load these files for context:
1. `SESSION_NOTES.md` (this file) — complete summary
2. `scanner_protocol.md` — detailed protocol report
3. `gl843_driver.h` — API reference
4. `gl843_driver.c` — implementation to validate

Key directories:
- `decompile/hexrays/` — decompiled SANE backend (51K lines)
- `linux.drv/` — Linux driver package with reg files
- `capture.json` — USB traffic to re-parse if needed

Script to re-run analysis:
```
cd C:\Workbench\scanner
$env:PYTHONIOENCODING='utf-8'; python parse_capture.py
```