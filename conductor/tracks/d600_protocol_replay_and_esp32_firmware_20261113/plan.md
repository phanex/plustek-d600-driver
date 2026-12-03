# Implementation Plan: Plustek D600 Protocol Reverse Engineering & Autonomous Host Replay

> **Canonical Hardware Specification:** [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md)  
> All constants, command bytes, bitmasks, and timings are derived strictly from SSOT.

---

## Phase 1: Protocol Extraction & SSOT Consolidation
*Goal: Extract and analyze all hardware parameters (Wireshark dumps, Scanapi.ini config, decompiled ScanAPI.dll).*

- [x] Task 1.1: Paper Bite & Sensor Calibration Capture `[VERIFIED LIVE]`
  - [x] Confirmed `Reg 0x41` polarity (Active-LOW Bit 3: 0 = paper present, 1 = empty).
  - [x] Measured hardware settling delay: 718 ms (`LoadDelay=680` + USB overhead).
  - [x] Captured 5 consecutive intake cycles (`bite_sniff_5x.pcapng`).
  - [x] Extracted identical 512-byte motor acceleration curve: [host_test/motor_bite_real.bin](../../../host_test/motor_bite_real.bin).
  - [x] Verified mandatory ZLP (0-byte) to commit Bulk OUT FIFO.
- [x] Task 1.2: Scan Button Trigger & Event Capture `[VERIFIED LIVE: scan_full.pcapng]`
  - [x] Captured button interrupt on `Interrupt EP 0x83` (1 byte = `0x04`, frame 913 at $t = 7.765$ s).
  - [x] Captured scan completion status on `EP 0x83` (byte `0x20`, frame 4686).
- [x] Task 1.3: CIS Lamp Ignition & Shading/Calibration Capture `[VERIFIED LIVE: scan_full.pcapng]`
  - [x] Captured upload of 2x calibration matrices of 14,848 bytes + ZLP (frames 1069, 1087 on EP 0x02).
- [x] Task 1.4: Pre-scan Feed Cascade & Document Positioning Capture `[VERIFIED LIVE: scan_full.pcapng]`
  - [x] Captured positioning cascade: 4x 512 bytes + 1x 1536 bytes on EP 0x02.
- [x] Task 1.5: Simplex Pixel Readout & 64-byte Status Interleaving Capture `[VERIFIED LIVE: scan_full.pcapng]`
  - [x] Captured full stream: 375 blocks of 29,696 bytes via Bulk IN EP 0x81.
  - [x] Verified exactly 376 interleaved status packets of 64 bytes.
  - [x] Obtained official reference image: [host_test/bill_00001_reference.png](../../../host_test/bill_00001_reference.png) (935x2967, 300 DPI).
- [x] Task 1.6: Paper Ejection & Motor De-energization Capture `[VERIFIED LIVE: scan_full.pcapng]`
  - [x] Captured final sheet ejection: 512 bytes FEED (frame 4969) and motor shutoff.
- [x] Task 1.7: Full Consolidation into [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md)
  - [x] Consolidated all GL843 registers from `Scanapi.ini`.
  - [x] Documented interrupt decoding from `api-snowman.md`.

---

## Phase 2: Autonomous Simplex Scan on PC (Step-by-Step Micro-Tests)
*Goal: Autonomous verification of each scanner subsystem using isolated Python scripts on PC without running DocuAction.*

- [x] Step 2.1: Autonomous Paper Bite `[VERIFIED LIVE: task-3613]`
  - [x] Poll `Reg 0x41` (Active-LOW Bit 3), settling delay 718 ms.
  - [x] Send `motor_bite_real.bin` (512 B + ZLP), reliable grab and roller retention.
- [x] Step 2.2: Autonomous Button Readout `[VERIFIED LIVE: task-3680, step2_test_button.py]`
  - [x] Direct port read via `READ_EXT(bank=0x21)` without WIA/STI system services.
  - [x] 100% registration of button press (`0x04`) and release (`0x00`).
- [x] Step 2.3: Autonomous CIS Lamp Ignition `[VERIFIED LIVE: test_stream_block1.py]`
  - [x] Programmatic activation of CIS LEDs via `Reg 0x6C=0x90, 0x6D=0x40, 0x6E=0xFF, 0x6F=0xC0, 0xA6=0x08` + TG clock (`0x01=0xA3, 0x0F=0x01`).
  - [x] Visual verification of bright white CIS sensor illumination across full bar.
- [x] Step 2.4: Autonomous Calibration & Pre-feed Cascade `[VERIFIED LIVE: task-1256]`
  - [x] Upload 2x (`14,848 B` + `512 B`) calibration matrices to `EP 0x02` (`\1`) WITHOUT intermediate/trailing ZLP.
  - [x] Execute FEED cascade (`4x 512 B + 1x 1536 B`) with `wait_reg41` hardware sync (`0x01->0` `0xE4`, `0x40->0` `0xA5`).
- [x] Step 2.5: Autonomous Raw Scan Stream Acquisition `[VERIFIED LIVE: task-1264]`
  - [x] Trigger `SCAN_CMD (0x82)` and read `29,696 B` + `64 B` blocks from `EP 0x81` (`\0`) via `OVERLAPPED` I/O into `host_test/standalone_raw.bin` (400/400 blocks, 11,904,000 B).
  - [x] Execute final sheet eject (`512 B`) and safe motor/lamp de-energization (`0x7E=0, 0x5B=0, 0x02=0, 0x01=0xA2, 0x6C=0x12, 0xA6=0x08`).
  - [x] Dynamic paper-length termination via `IOCTL_WAIT_ON_DEVICE_EVENT` (`0x80002008`, `EP 0x83` `0x20` + 26 trailing blocks) + full reverse eject (`021c6a7f3d003e3c3ffe`, `frame_4969_512.bin`) `[VERIFIED LIVE: task-1437, 86 blocks, 1240x688 RGB]`.
- [x] Step 2.6: Image Decoding & Pixel-Level Verification `[VERIFIED LIVE: host_test/standalone_full_scan.png]`
  - [x] Decoded `host_test/standalone_raw.bin` into `host_test/standalone_full_scan.png` (`1240x3200` RGB) using `host_test/d600_image.py`.
  - [x] Confirmed full-color R/G/B luminance (`223/231/221`) matching `DocuAction` (`docuaction_scan.pcapng`).

---

## Phase 3: Hardware Modes Matrix Validation
*Goal: Verify all hardware modes supported by the device via standalone driver.*

- [x] Task 3.1: Simplex 300 DPI Color (full-color scan with RGB LED cycling) `[VERIFIED LIVE: Windows task-1264/1437 & Linux libusb-1.0, 92 blocks 1240x736 RGB]`.
- [x] Task 3.2: Simplex & Duplex 300 DPI Grayscale & BW (`Reg 0x04 = 0x2A`, `19,840 B` duplex / `9,920 B` simplex 8-bit Grayscale; Brightness/Gamma/BW-threshold 100% PC post-processing) `[VERIFIED LIVE: Linux libusb-1.0, 91 blocks Simplex & 102 blocks Duplex]`.
- [x] Task 3.3: Duplex 300 DPI Color (full duplex color mode) `[VERIFIED LIVE: Windows task-1541 & Linux libusb-1.0, 98 blocks 1240x784 RGB Front+Rear]`.
- [x] Task 3.4: 600 DPI Color Simplex (`docuaction_600_color.pcapng`: 22 reg diffs, `30,208+512 B` shading, `59,392+128 B` blocks, `2,480 px` width) `[VERIFIED LIVE: Linux libusb-1.0, 166 blocks 2480x1328 RGB]`.

---

## Phase 4: Final Protocol Acceptance
*Goal: Finalize verified protocol specification, close track, and prepare clean C implementation.*

- [x] Task 4.1: Update [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md) with results across all modes.
- [x] Task 4.2: Compile final protocol verification report (Simplex 300 Color, Duplex 300 Color, Duplex/Simplex Grayscale/BW, 600 DPI Color, dynamic EOP, reverse eject, and post-processing decoder `host_test/d600_image.py`).
