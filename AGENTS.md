# Plustek D600 Scanner Reverse Engineering

## Context
Reverse-engineering USB protocol of Plustek MobileOffice D600 (Genesys Logic GL843 chipset,
USB VID=0x07B3 PID=0x0C27) for ESP32-S3 implementation. Goal: simplex receipt scanning via
ESP-IDF USB Host API.

## Key Files & Directories
- `docs/SESSION_NOTES.md` — Complete session summary (453 lines, with corrections)
- `docs/VERIFICATION_REPORT.md` — Full verification of decompiled code vs USB capture
- `docs/scanner_protocol.md` — Full protocol analysis report (670 lines)
- `docs/CODE_AUDIT.md` — Driver code audit report
- `firmware/esp32/` — ESP32-S3 driver (`gl843_driver.h`, `gl843_driver.c`, `gl843_regmap.h`)
- `host_test/` — Live Windows Python test scripts & verification tools
- `tools/` — Protocol analysis scripts (`parse_capture.py`, `debug_scripts/`)
- `scanner_commands.csv` — Parsed USB packets with annotations (19255 rows)
- `capture.json` — USB traffic capture (Wireshark/USBPcap export)
- `decompile/` — Decompiled SANE backend libsane-pl84x.so (Hex-Rays & BinaryNinja)
- `linux.drv/` — Extracted .deb with SANE driver, .reg files, .ini configs
- `win.drv/` — Windows WIA driver

## To Run Analysis
```powershell
cd C:\Workbench\scanner
$env:PYTHONIOENCODING = 'utf-8'
python tools/parse_capture.py
```

## Current State

### Verified Findings (2026-07-06)
- USB protocol fully reverse-engineered (control bReq=12/4, bulk EP 0x81/0x02)
- GL843 indirect register addressing: bRequest = (wLength < 2) ? 12 : 4
- Status polling: WRITE_REG(0,addr) -> READ_EXT(bank) -> READ_REG(0)
- SCAN_CMD: 8 bytes (direction, mode_flags, opcode, reserved, size LE16)
- Scan data: 29696 bytes/line (404 lines, ~12MB total)
- Paper feed sequence: 9 FEED commands (bite -> position -> scan -> eject)

### Corrections from Verification
- Frame 1888 = BULK OUT 14848 (setup data), NOT scan data
- Scan data starts at frame 2780, not 1888
- Button GPIOB polling (wIdx=33) is Linux/SANE-specific, NOT in Windows capture
- Windows uses WIA/STI events, not USB polling for button

### Driver Status
- `gl843_driver.c` implements: ctrl_transfer, bulk transfer, polling, scan state machine
- `gl843_regmap.h` has 80+ GL843 register definitions
- Button: use software trigger from host, NOT USB polling (Windows-compatible)

### TODO
- **CRITICAL:** Fix `ctrl_transfer()` — IN data not copied back (bug #1)
- **CRITICAL:** Fix `bulk_read()` — async submit without waiting (bug #2)
- **CRITICAL:** Replace `init_regblock_1` — from PID_0c20, not D600 (bug #3)
- Fix MAXWD register addresses (0x0A/0B, not 0x0B/0C)
- Implement full 9+ FEED/BULK_OUT paper positioning
- Switch button to interrupt EP 0x83 (not GPIO polling)
- Add 64-byte status block reads between scan lines
- Capture isochronous EP 0x83 data (Linux usbmon or ESP32)
- Full audit report: `CODE_AUDIT.md`