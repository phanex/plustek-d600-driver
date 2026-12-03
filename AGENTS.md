# Plustek D600 USB Protocol Reverse Engineering & Replay

## Context & SDD Scope
Reverse-engineering and autonomous host replay of the USB protocol for the Plustek MobileOffice D600 scanner (Genesys Logic GL843 chipset, USB VID=0x07B3 PID=0x0C27) on PC.

> [!IMPORTANT]
> **SDD & TDD DISCIPLINE (SPECIFICATION-DRIVEN & TEST-DRIVEN DEVELOPMENT):**
> 1. Focus strictly on ONE active step from the Conductor Plan at a time. No jumping ahead or anticipating unrelated platforms!
> 2. `docs/HARDWARE_SSOT.md` is the canonical Single Source of Truth (SSOT).
> 3. Success is defined ONLY by physical scan execution with our standalone Python driver on the real scanner without vendor software (DocuAction / WIA).
> 4. All documentation, plans, logs, and artifacts MUST be written in English.

## Key Files & Directories
- **`docs/HARDWARE_SSOT.md`** — Canonical Single Source of Truth (Hardware SSOT)
- **`conductor/tracks/d600_protocol_replay_and_esp32_firmware_20261113/plan.md`** — Active Conductor Track Plan
- `docs/Scanapi.ini` — Factory register and timing configuration for D600
- `api-snowman.md` — Decompiled source code of `ScanAPI.dll` (Snowman)
- `api-ghidra.md` / `decompile/` — Ghidra / Rizin decompiled driver sources
- `scan_full.pcapng` — Reference dump of complete scan (11.7 MB, 8626 packets)
- `bite_sniff_5x.pcapng` — 5-cycle paper intake trace
- `host_test/motor_bite_real.bin` — Verified 512-byte motor acceleration curve
- `host_test/bill_00001_reference.png` — Official reference scan (300 DPI, Grayscale, 935x2967)

## Current Status (Active Step)
- **Phase 1 (Protocol Extraction & SSOT):** 100% COMPLETE.
- **Phase 2 (Autonomous Simplex Scan on PC):** 100% COMPLETE (`host_test/d600_driver.py` verified on Windows `usbscan.sys` and Linux `libusb-1.0`, dynamic EOP + reverse eject).
- **Phase 3 (Hardware Modes Matrix):** 100% COMPLETE & VERIFIED LIVE on Linux `libusb-1.0` (`Simplex 300 Color`, `Duplex 300 Color`, `Simplex 600 Color`, `Simplex 300 Grayscale`, `Duplex 300 Grayscale`, plus `--bw` post-processing in `host_test/d600_image.py`).
- **Next Track:** ESP32-S3 USB Host firmware (`firmware/esp32/`) ported strictly from `docs/HARDWARE_SSOT.md`.
