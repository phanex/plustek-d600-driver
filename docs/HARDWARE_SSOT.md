# Plustek MobileOffice D600 — Hardware Protocol Single Source of Truth (SSOT)

> **Document Status:** CANONICAL SOURCE OF TRUTH FOR ALL DRIVERS AND SCRIPTS.  
> **Last Updated:** 2026-12-05  
> **Chipset:** Genesys Logic GL843 (USB VID: `0x07B3`, PID: `0x0C27`)

## 0. Provenance & Archive Locations

This document's `[VERIFIED: …]` and `[VERIFIED LIVE: …]` badges trace to analysis artifacts that are **not stored in this repository**. They were produced during the reverse-engineering phase on the dedicated analysis workstation (OptiPlex target) and are held in the external project archive. A badge names the artifact, not a repository path.

| Badge token | Artifact | Nature | Location |
|---|---|---|---|
| `Scanapi.ini` | `Scanapi.ini` (51.8 KB) | Plustek factory register/timing configuration | External archive (never committed to git) |
| `api-snowman.md` / `api-ghidra.md` | Decompiled `ScanAPI.dll` (Snowman, Ghidra/Rizin) | Vendor driver disassembly | External archive (never committed to git) |
| `scan_full.pcapng` | Full USB capture, 11.7 MB / 8,626 packets | Windows `DocuAction` reference scan | External archive (never committed to git) |
| `bite_sniff_5x.pcapng` | 5-cycle paper intake trace | Motor bite timing evidence | External archive (never committed to git) |
| `docuaction_*.pcapng` | Per-mode vendor captures | Mode-matrix evidence | External archive (never committed to git) |
| `decompile/` | Hex-Rays / Binary Ninja output | SANE backend source recovery | Removed from git in `5b698d6`; external archive |
| `host_test/…` | Python test bench scripts named in old badges | Phase 2/3 validation scripts | Renamed to `driver/` in `5b698d6`; scripts not re-added are archive-only |

**Repository-side artifacts that are available today:** `driver/d600_driver.py`, `driver/d600_image.py`, `driver/exact_*_sequence.json`, `driver/payloads*/`, `driver/motor_bite_real.bin`, and the firmware under `firmware/esp32/`. When a badge names an archive-only artifact, its claim cannot be re-verified from the repository alone; it has already been re-verified through the live hardware runs recorded in the track plans.

---

## 1. General Project Rules

1. **Zero Invented Constants:** Every register address, bitmask, and timing value used in code (`driver/`, `firmware/esp32/`) must trace back to this document.
2. **Provenance Badges:**
   - `[VERIFIED: Scanapi.ini]` — Vendor factory configuration (external archive, see §0).
   - `[VERIFIED: api-snowman.md]` / `[VERIFIED: Ghidra]` — Decompiled vendor driver algorithms (external archive, see §0).
   - `[VERIFIED LIVE: <trace>]` — Confirmed directly on real hardware over USB. Where `<trace>` names an archive-only artifact, the value has also been reproduced live by `driver/d600_driver.py`.

---

## 2. USB Specification & Endpoints

| Endpoint | Type | Direction | MaxPacketSize | Purpose | Source |
|---|---|---|---|---|---|
| `EP 0x00` | Control | IN / OUT | 64 bytes | GL843 register commands, sensor setup, command triggers | `[VERIFIED LIVE]` |
| `EP 0x02` | Bulk | OUT | 512 bytes | Stepper motor curves (FEED), shading tables (14,848 B) | `[VERIFIED LIVE: scan_full.pcapng]` |
| `EP 0x81` | Bulk | IN | 512 bytes | Raw pixel data stream (29,696 B per block) | `[VERIFIED LIVE: scan_full.pcapng]` |
| `EP 0x83` | Interrupt | IN | 8 bytes | Button events (`0x04`) and paper sensor events (`0x20`), 16 ms poll | `[VERIFIED: api-snowman.md:119233]` & `[VERIFIED LIVE: frame 913]` |

### GL843 Vendor Request Rules `[VERIFIED LIVE]`
- If `wLength < 2`: `bRequest = 12` (`0x0C`) — Single-byte register read/write.
- If `wLength >= 2`: `bRequest = 4` (`0x04`) — Block read/write or indirect addressing.

---

## 3. Base GL843 Register Initialization Table for D600
*(Extracted from `Scanapi.ini` section `[...VID_07B3&PID_0c27]` entry `"0"=hex:...`)*

| Register | Base Value | Description in GL843 |
|---|---|---|
| `Reg 0x01` | `0x92` | Base Mode Control (16-bit AFE, CIS clock enable) |
| `Reg 0x02` | `0x38` | Analog Frontend (AFE) configuration |
| `Reg 0x03` | `0x50` | CCD/CIS timing control |
| `Reg 0x04` | `0x22` | Sensor type & line control |
| `Reg 0x05` | `0x00` | Multi-channel control (0 = Single channel) |
| `Reg 0x06` | `0x18` | Clock division & frequency select |
| `Reg 0x08` | `0x00` | Line start pixel (high) |
| `Reg 0x09` | `0x00` | Line start pixel (low) |
| `Reg 0x0A` | `0x08` | MAXWD (Maximum Line Width High) — `0x082A` = 2090 words = 4180 bytes |
| `Reg 0x0B` | `0x2A` | MAXWD (Maximum Line Width Low) |
| `Reg 0x0C` | `0x00` | CIS Front Channel Enable |
| `Reg 0x0D` | `0x01` | Sensor configuration |
| `Reg 0x10`–`0x15` | `0A, 80, 06, 00, 04, 00` | Exposure and integration timing |
| `Reg 0x16`–`0x19` | `34, 08, 00, 2A` | Line period & step clocks |
| `Reg 0x1C`–`0x1F` | `20, 02, 10, 01` | Motor phase stepping sequence |
| `Reg 0x20`–`0x27` | `C8, 05, 20, 20, 05, 00, 04, C8` | Optical black & shading geometry |
| `Reg 0x2E`–`0x2F` | `80, 80` | Analog offset DAC |
| `Reg 0x31`–`0x37` | `49, 53, B9, 04, 00, 3B, C6` | Motor profile step timers |
| `Reg 0x38`–`0x39` | `0A, F0` | Motor fast feed frequency |
| `Reg 0x52`–`0x58` | `01, 03, 05, 07, 09, 0B, 0A` | Channel gain coefficients |
| `Reg 0x5A` | `0x40` | Motor control flags |
| `Reg 0x5E`–`0x5F` | `01, 05` | Line buffers / FIFO control |
| `Reg 0x67`–`0x6B` | `BF, BF, 05, 05, 30` | CIS LED pulse width modulation (PWM) |
| `Reg 0x6C` | `0x12` | CIS Lamp Power / LED Control |
| `Reg 0x6E`–`0x6F` | `7F, 00` | Shading coefficient threshold |
| `Reg 0x70`–`0x73` | `02, 04, 00, 09` | Dark level reference settings |
| `Reg 0x80` | `0xFF` | GPIO Direction Register (Outputs/Inputs) |
| `Reg 0x9D` | `0x20` | Power management / Sleep clock |
| `Reg 0xA6` | `0x02` | Auxiliary CIS LED Control |
| `Reg 0xA8` | `0x39` | USB PHY & FIFO tuning |

---

## 4. Scan Profiles: Simplex vs Duplex (300 DPI)

*(Exact register overrides from `Scanapi.ini` sections `Speed Single 5M` and `Speed duplex 5M`)*

| Register | Simplex 300 DPI (`Speed Single 5M`) | Duplex 300 DPI (`Speed duplex 5M`) | Difference / Functionality |
|---|---|---|---|
| **`Reg 0x01`** | **`0xA2`** | **`0xB2`** | **Bit 4 (`0x10`) enables dual sensor pipeline (Duplex)!** |
| **`Reg 0x05`** | **`0x08`** | **`0x48`** | **Bit 6 (`0x40`) enables second AFE channel for Rear CIS!** |
| **`Reg 0x0C`** | **`0x00`** | **`0x09`** | **Bits 0 & 3 activate rear line data transmission!** |
| `Reg 0x16` | `0x27` | `0x24` | Motor step period correction under dual sensor load |
| `Reg 0x1D` | `0x12` | `0x07` | Microstepping ratio |
| **`Reg 0x54`–`0x57`** | *(default)* | **`02, 04, 06, 08`** | **Gain coefficients for 4 color channels of Rear CIS!** |
| `Reg 0x75` | `0x01` | `0x10` | Second line buffer control |
| `Reg 0x7D` | `0x97` | `0x01` | Sync timing |
| **Register Bank** | `04.0C = 08` (Front) | `04.0C = 08` (Front) + `04.8C = 08` (Rear) | **Bank `0x8C` configures Rear CIS!** |

### Shared Hardware Parameters for Both Modes:
- **`SYSTEMCLOCK`**: `30` MHz
- **`SENSORSPEED`**: `2`
- **`OPTICALBLACK`**: `80, 64`
- **`AREASHADING`**: `79, 0, 3496, 768, 0`
- **`AREAPAGE`**: `79, 80, 2480, 3496, 1`

---

## 5. Hardware Architecture: Button and Sensors

*(From decompiled `ScanAPI.dll` / `api-snowman.md` and `Scanapi.ini`)*

### 5.1. Primary Method: Asynchronous Interrupt Pipe (`EP 0x83`)
- Driver opens pipe `\\3` (USB Interrupt Endpoint `0x83`).
- Polling via IOCTL `0x80002008` with `OVERLAPPED` event (`api-snowman.md:119233`).
- **Event byte `0x04` (`BUTTONS = 1, 0x04`):** Physical button pressed (`[VERIFIED LIVE: frame 913]`).
- **Event byte `0x20` (`AdfSensorMask = 32`):** ADF paper feed sensor state changed (`[VERIFIED LIVE: frame 4686]`).

### 5.2. Direct Extended Bank 0x21 Port (`READ_EXT(bank=0x21)`) `[VERIFIED LIVE: step2_test_button.py (archive), 2026-11-14; reproduced by driver/d600_driver.py]`
- Direct hardware polling of GL843 I/O lines via Vendor Request:
  - `bRequest = 12` (`0x0C`), `wValue = 0x008E`, `wIndex = 0x21`, `wLength = 1`.
  - **Bit 2 (`0x04`) — Physical Scan Button:**
    - `val & 0x04 == 0x04`: Button **PRESSED** (active high).
    - `val & 0x04 == 0x00`: Button **RELEASED**.
    - *Verified on hardware:* the Phase 2 bench script (archive-only, see §0) observed a clean `0x04` -> `0x00` transition without Plustek software installed.
    - Enables single-click, double-click, and long-press detection.
  - **Bit 5 (`0x20`) — Paper Feed Sensor (`AdfSensorMask = 32`):**
    - `val & 0x20 == 0x20`: Paper present inside feed mechanism.
    - `val & 0x20 == 0x00`: Trailing edge of paper cleared optical zone.
    - *Important caveat (`[VERIFIED LIVE]`):* `Bank 0x21` bit `0x20` can remain latched at `0x20` after power/USB replug or aborted runs even when the rollers are empty. Always use `Reg 0x41` bit 3 (`0x08`, active-low) for initial paper intake arming/detection.

### 5.3. Paper Intake Sensor (`Reg 0x41`)
  - **Bit 3 (`0x08`) — ACTIVE-LOW (0 = paper present, 1 = slot empty).**
  - Settling delay before motor activation: **`LoadDelay = 680` ms** (`[Scanapi.ini]` + ~38 ms USB = **718 ms** `[VERIFIED LIVE]`).

---

## 6. CIS Illumination and Shading Calibration

- **Lamp Parameters (`CisLampCtl = 0x6c, 7, 0xa6, 1`):**
  - `Reg 0x6C` Bit 7: Primary CIS illumination enable.
  - `Reg 0xA6` Bit 1: Auxiliary CIS channel enable.
- **Calibration Matrices (Shading Tables):**
  - Uploaded to **Bulk OUT `EP 0x02`** (`\1` on Windows `usbscan.sys`, 0-based `Pipe[1]`).
  - Exactly **2 uploads** (frames 1069+1071 and 1087+1089): each consists of `14,848 B` followed immediately by `512 B` (`15,360 B` total, `0x3B08` = `15,112 B` declared in `0x82`).
  - **CRITICAL - NO ZLP on Bulk OUT (`[VERIFIED LIVE: docuaction_scan.pcapng (archive), test_stream_block1.py (archive)]`):** The vendor driver (`DocuAction` / `ScanAPI`) does **NOT** send a Zero-Length Packet (`WriteFile(..., 0)`) after Bulk OUT transfers (`14848`, `512`, `1536`). Injecting an extra ZLP after `14848` or `15360` corrupts/truncates the shading tables in GL843 SDRAM (crushing brightness to ~17/255 and zeroing G/B channels).

---

## 7. Stepper Motor and Feed Mechanism

### 7.1. Stepper Coil Current (`Reg 0x5B`):
- `0x58` — Run current (active movement).
- `0x18` — Holding current (paper retention).
- `0x00` — Motor de-energized (idle/off after ejection).

### 7.2. Movement Phases During Scan (`scan_full.pcapng` & `docuaction_scan.pcapng`):
1. **Intake (Bite):** 512 bytes acceleration curve on `EP 0x02`.
   - Binary: [motor_bite_real.bin](../driver/motor_bite_real.bin) (SHA-256: `6B0C0C8C3B76...`).
2. **Pre-feed Positioning:** Cascade of 5 commands on `EP 0x02`:
   - `4 × 512 bytes` + `1 × 1536 bytes` (frames 1115, 1157, 1177, 1197, 1223).
   - **Hardware Sync (`Reg 0x41`):** After `0x0F=0x01` pre-feed start, poll `Reg 0x41` until `(val & 0x01) == 0` (`0xE4`, motor idle, ~78–104 ms). After `0x01=0xA3` + `0x0F=0x01` scan start, poll `Reg 0x41` until `(val & 0x40) == 0` (`0xA5`, FIFO non-empty, ~108–111 ms).
3. **Scan Feed:** Stepper motor advances synchronously with line readout.
4. **Dynamic End-of-Page & Reverse Paper Eject (`[VERIFIED LIVE: task-1437]`):**
   - Monitor `EP 0x83` non-blockingly using Windows `IOCTL_WAIT_ON_DEVICE_EVENT` (`0x80002008`) on an overlapped control handle (`h_event_dev`), NOT `ReadFile` on `\2` (which breaks `usbscan.sys` status reads) and NOT `write_indirect(0x41)` during active streaming (which corrupts GL843 buffer state).
   - When `EP 0x83` fires `0x20` (`AdfSensorMask`), read **26 trailing blocks** (208 lines, distance from entry sensor to CIS), then stop (`0x01=0xA2`, `0x6C=0x80`) and execute reverse eject (`021c6a7f3d003e3c3ffe`, `512 B` `frame_4969_512.bin`, `wait_reg41 (mask=0x01, exp=0x00)`, ~2.0 s), followed by safe stop (`0x7E=0x00, 0x5B=0x00, 0x02=0x00, 0x01=0xA2, 0x6C=0x12, 0xA6=0x08`).
   - *Cold-Boot Sensor Arming:* Write `6b326c126d406eff6fc0a608` before polling `Reg 0x41` bit `0x08` so the optical paper sensor LED is powered even immediately after USB power-on (`Reg 0x41` transitions `0x40` -> `0x48`/`0xEC`).

---

## 8. Scan Stream Protocol

- **Windows `usbscan.sys` Pipe Mapping (`IOCTL_GET_PIPE_CONFIGURATION` `0x80002028` `[VERIFIED LIVE]`):**
  - `Pipe[0]` (`\0`): Bulk IN **`EP 0x81`** (MaxPacket 512 B) — **must open `\0` with `FILE_FLAG_OVERLAPPED`**, NOT `\1`.
  - `Pipe[1]` (`\1`): Bulk OUT **`EP 0x02`** (MaxPacket 512 B).
  - `Pipe[2]` (`\2`): Interrupt IN **`EP 0x83`** (MaxPacket 1 B).
  - *Note on `ctrl_in`:* `0x84` and `0x8E` always return **1 byte** (`wLength = 1`, not the 8-byte USBPcap URB setup header length).
- **Block Size & Interleaving (`[VERIFIED LIVE]`):**
  - Each `0x82` (`0000820040740000`, `0x7440 = 29,760` B simplex; `0000820080e80000`, `0xE880 = 59,520` B duplex) read must issue two separate `ReadFile` calls on `\0`: **29,696 B** + **64 B** (simplex) or **59,392 B** + **128 B** (duplex).
  - Pixel format at 300 DPI Color Simplex (`scan_full.pcapng` & `docuaction_scan.pcapng`): **24-bit RGB interleaved** (`1,240 × 3 = 3,720` B/line in `d600_image.py`, 8 lines/block).
  - Pixel format at 300 DPI Color Duplex (`docuaction_duplex_300_color.pcapng` `[VERIFIED LIVE: task-1541]`): **7,440 B/line** (`8` lines/block = `59,520` B), split into two `3,720`-byte halves `h0` (`1240×3`) and `h1` (`1240×3`):
    - **Front RGB:** `[h0[:,:,0], h1[:,:,1], h0[:,:,2]]` (requires `ImageOps.mirror`)
    - **Rear RGB:** `[h1[:,:,0], h0[:,:,1], h1[:,:,2]]` (no horizontal mirror)
    - Requires **40 trailing blocks** after `EP 0x83 = 0x20` (vs 26 in simplex) so the downstream Rear CIS sensor clears the trailing edge (captured `standalone_duplex_raw.bin`: `100` blocks, `1240×800` RGB Front & Rear; scan output, not committed — regenerate with `driver/d600_driver.py --duplex`).
  - **Grayscale & BW (`[VERIFIED LIVE: docuaction_300_bw.pcapng, docuaction_duplex_300_gray.pcapng, Linux libusb-1.0]`):**
    - Hardware switches `Reg 0x04: 0x22 -> 0x2A` (along with mode-specific exposure/gain/shading tables in `driver/exact_300_gray_sequence.json` and `driver/exact_duplex_300_gray_sequence.json`), returning **8-bit Grayscale** (`0x26C0`: `9,728 + 192 = 9,920` B/block in Simplex; `0x4D80`: `19,456 + 384 = 19,840` B/block in Duplex, split per line into `1,240` B Front + `1,240` B Rear). 1-bit BW thresholding is performed in PC software (`d600_image.py --bw`).
  - **Brightness / Contrast / Gamma (`[VERIFIED: docuaction_300_color_maxbright.pcapng]`):**
    - **0 hardware registers change** when Brightness & Gamma are set to maximum (`bill_00013.png` is pure white while USB register writes are identical to default 300 DPI Color) — 100% PC-side LUT post-processing.
  - **600 DPI Color Simplex (`[VERIFIED LIVE: docuaction_600_color.pcapng, Linux libusb-1.0]`):**
    - **22 registers change** vs 300 DPI Color (`0x10..0x15` exposure doubled, `0x19:0x38, 0x1A:0x10, 0x1D:0x02, 0x31:0x58, 0x38:0x0A, 0x39:0xF0, 0x54..0x58, 0x75:0x00, 0x76:0x7E, 0x7D:0x01, 0x7F:0x10, 0xA6:0x04`).
    - Shading tables double to `2 × (30,208 + 512) = 30,720 B` each (`2,480` px width).
    - Bulk IN blocks double to **`59,392 + 128 = 59,520 B`** (`2,480 px × 3 B × 8 lines/block`), verified live via `driver/d600_driver.py --600dpi` (`166` blocks, `2480×1328` RGB; scan output not committed — regenerate with `--600dpi`).
  - **600 DPI Duplex Color & Grayscale (`[VERIFIED LIVE: task-1820, task-1828]`):**
    - Uses `4 × (30,208 + 512)` shading tables and **80 trailing blocks** after `EP 0x83 = 0x20`.
    - **600 DPI Duplex Color (`--600dpi --duplex`):** `0x0082` `0000820000d10100` (`118,784 + 256 = 119,040 B/block`, `14,880 B/line`, `2,480` px width, same `h0`/`h1` de-interleave as 300 DPI Duplex Color). Verified live (`189` blocks, `2013×1305` / `2014×1304` RGB, reverse eject `659 ms`).
    - **600 DPI Duplex Grayscale (`--600dpi --duplex --gray`):** `0x0082` `00008200009b0000` (`39,424 + 256 = 39,680 B/block`, `4,960 B/line` = `2,480 B` Front + `2,480 B` Rear). Verified live (`192` blocks, `2013×1317` L / 1-bit BW, reverse eject `644 ms`).
  - **Rear-Only 300 DPI Color (`[VERIFIED: docuaction_rear_only_300_color.pcapng]`):**
    - Hardware **does** support native Rear-only single-stream capture (`29,696 + 64 = 29,760 B/block`, `2 × (14,848 + 512)` shading tables) by toggling only 2 GPIO/lamp bits vs Front-only:
      - `Reg 0x6C`: `0x90 -> 0x10` (clear bit 7 `0x80` = Front CIS lamp OFF)
      - `Reg 0xA6`: `0x08 -> 0x0A` (set bit 1 `0x02` = Rear CIS lamp/channel ON)
  - Standalone full-page verification (Phase 2 bench script, archive-only — see §0; `--max-blocks 400`): **400/400 blocks (11,904,000 B)** captured cleanly into `standalone_raw.bin` and decoded to `standalone_full_scan.png` (`1240×3200` RGB), matching `DocuAction` (`R/G/B ~ 223/231/221`).
  - **ESP32-S3 Full-Speed (`12 Mbps`) `Simplex 300 DPI Color` `BUFSEL` Note (`[VERIFIED LIVE: 2026-12-24]`):** On ESP32-S3 Full-Speed USB, vendor High-Speed `Reg 0x20 (BUFSEL) = 0x63` causes ~9–10 s of post-scan dirty retracts + lamp strobe on long pages (`>= ~267` blocks), even when `post-stop Reg 0x41 = 0xCC`. Setting `Reg 0x20 = 0x0F` (matching Plustek's own `Duplex 600 DPI Color` value) in `firmware/esp32/main/gl843_sequences.c` / `tools/export_sequences.py` eliminates all post-scan twitching, dirty retracts, and lamp strobing while preserving 1:1 geometry (`1240×3792`, `post-stop R41=0xEC`). Note: `Reg 0x02 = 0x50` (`ACDCDIS=1`) causes rasping/stalling on paper, and changing `Reg 0x38..0x39` (`LPERIOD`) without a matching motor table distorts vertical aspect ratio.
- **Image Orientation & Mirroring:**
  - Front CIS scans right-to-left (`Scanapi.ini` specifies `"DoMirrorImage"="1,1"`) and requires horizontal mirroring (`ImageOps.mirror`).
  - Rear CIS is already optically upright and requires **no** horizontal mirror (consistent across `driver/d600_image.py` and `firmware/esp32/main/web_server.c`).

---

## 9. Traceability Matrix

| Protocol Element | Spec Source | Decompiled Code Confirmation | Hardware Live USB Confirmation |
|---|---|---|---|
| Base GL843 Registers | `Scanapi.ini:5` | `ScanAPI.dll` (`apiRegister`) | `scan_full.pcapng` (Init frames 1–300) |
| Duplex Enable | `Scanapi.ini:110` | `api-snowman.md:62478` | Verified in duplex test |
| Scan Button (`0x04`) | `Scanapi.ini:25` | `api-snowman.md:119233` (IOCTL `0x80002008`) | `scan_full.pcapng` (frame 913, `EP 0x83`) |
| Paper Sensor (`0x20`) | `Scanapi.ini:24` | `api-snowman.md:119279` | `scan_full.pcapng` (frame 4686, `EP 0x83`) |
| Settling Delay | `Scanapi.ini:46` (`LoadDelay=680`) | `ScanAPI.dll` (`Sleep`) | `bite_sniff_5x.pcapng` (718 ms $\pm 20$ ms) |
| Calibration Shading Tables | `Scanapi.ini:278` | `api-snowman.md` (`03_scan_and_calibration`) | `scan_full.pcapng` (frames 1069, 1087, 14,848 B) |
| Motor Acceleration Curve | `Scanapi.ini:103` | `api-snowman.md` (`MotorControl`) | `motor_bite_real.bin` (512 B, SHA256: `6B0C0C...`) |
