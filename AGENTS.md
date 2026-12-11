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
- **`conductor/tracks/esp32_s3_usb_host_firmware_20261203/plan.md`** — Active Conductor Track Plan
- **`conductor/tracks/d600_esp32_phase4_hardening_20261205/plan.md`** — Phase 4 hardening & documentation truth-up track (current work)
- `driver/` — Standalone cross-platform driver (`d600_driver.py`), decoder (`d600_image.py`), exact GL843 sequences (`exact_*_sequence.json`), motor intake curve (`motor_bite_real.bin`), shading payloads (`payloads*/`)
- `firmware/esp32/` — ESP32-S3 USB Host appliance firmware
- `.github/workflows/build-esp32.yml` — Cloud firmware build (ESP-IDF v5.4.4, target `esp32s3`)

### External analysis artifacts (NOT in this repository)
These were produced during reverse-engineering on the dedicated analysis workstation (OptiPlex) and are held in the external project archive. They are never referenced by repository path; see `docs/HARDWARE_SSOT.md` §0:
- `Scanapi.ini` — Factory register and timing configuration for D600
- `api-snowman.md` / `api-ghidra.md` / `decompile/` — Decompiled `ScanAPI.dll` sources
- `scan_full.pcapng` — Reference dump of complete scan (11.7 MB, 8626 packets)
- `bite_sniff_5x.pcapng` — 5-cycle paper intake trace
- `docuaction_*.pcapng` — Per-mode vendor captures

## Build & Verification Policy
- **Firmware is built in GitHub Actions only** (`.github/workflows/build-esp32.yml`, ESP-IDF `v5.4.4`). No local ESP-IDF, Python or WSL toolchain is installed on the development workstation, and none is required.
- **Protocol extraction is closed.** It was completed on the OptiPlex analysis workstation; those tools are not to be re-installed here.
- Hardware claims are only `[VERIFIED LIVE]` when backed by a maintainer-observed run on the physical D600.

## Current Status (Active Step)
- **Phase 1 (Protocol Extraction & SSOT):** 100% COMPLETE.
- **Phase 2 (Autonomous Simplex Scan on PC):** 100% COMPLETE (`driver/d600_driver.py` verified on Windows `usbscan.sys` and Linux `libusb-1.0`, dynamic EOP + reverse eject).
- **Phase 3 (Hardware Modes Matrix):** 100% COMPLETE & VERIFIED LIVE on Linux `libusb-1.0` (`Simplex 300 Color`, `Duplex 300 Color`, `Simplex 600 Color`, `Simplex 300 Grayscale`, `Duplex 300 Grayscale`, `Duplex 600 Color`, `Duplex 600 Grayscale`, plus `--bw` post-processing in `driver/d600_image.py`).
- **Phase 4 (LED / BOOT button / on-demand admin mode):** IMPLEMENTED, **NOT YET COMPILED OR RUN**. Track `d600_esp32_phase4_hardening_20261205` covers CI baseline, test harness, fixes and documentation truth-up.
