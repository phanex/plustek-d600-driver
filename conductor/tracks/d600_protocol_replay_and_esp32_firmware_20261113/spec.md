# Specification: Plustek D600 Protocol Reverse Engineering & Autonomous Host Replay

> **Single Source of Truth (SSOT):** [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md)  
> All hardware constants, byte sequences, and timings are documented in SSOT.

---

## 1. Track Goal
Complete reverse-engineering and autonomous replay of the USB protocol for the Plustek MobileOffice D600 scanner (Genesys Logic GL843, USB `0x07B3:0x0C27`) on PC using custom software (Python / ctypes / libusb) without running or depending on official vendor software (DocuAction.exe / WIA).

> [!IMPORTANT]
> **Scope Boundary:**  
> Further platforms (ESP32, SANE backend, Linux daemons) are planned for subsequent tracks.  
> We focus strictly and exclusively on this track until 100% completion and physical verification.

---

## 2. Acceptance Criteria

### Hardware Control:
- [ ] **Paper Intake & Bite:** Automatic paper detection (`Reg 0x41` bit 3), 680–718 ms hardware settling delay, motor impulse `motor_bite_real.bin` (512 B + ZLP), reliable grab without slippage.
- [ ] **Scan Button Event:** Asynchronous wait and capture of the physical hardware button press on the chassis via USB Interrupt Endpoint `EP 0x83` (byte `0x04`) or `READ_EXT(bank=0x21)` bit 2.
- [ ] **CIS Illumination & Shading:** Programmatic CIS LED activation (`Reg 0x6C`, `0xA6`), uploading 2x calibration shading tables of 14,848 bytes to `EP 0x02` with ZLP.
- [ ] **Paper Positioning (Pre-feed cascade):** Precise feeding of the sheet leading edge to the optical sensor via FEED command cascade (4x 512 B + 1x 1536 B).
- [ ] **Line Stream Acquisition:** Continuous bulk readout of 29,696-byte pixel blocks via Bulk IN `EP 0x81` with proper handling of 64-byte interleaved status packets.
- [ ] **Paper Exit Sensor & Ejection:** Detection of paper clearing the scan zone (`EP 0x83` byte `0x20` / `Bank 0x21` bit `0x20`), final FEED impulse (512 B) for full ejection, and motor coil de-energization (`Reg 0x5B = 0x00`).

### Mode Support from Hardware Configuration:
- [ ] **Simplex 300 DPI Grayscale** (baseline receipt mode).
- [ ] **Simplex 300 DPI Color** (RGB stream 3720 bytes/line).
- [ ] **Duplex 300 DPI Grayscale / Color** (simultaneous dual-head Front + Rear CIS operation using `Speed duplex 5M`, `Reg 0x01 = 0xB2`, `Reg 0x05 = 0x48`, bank `0x8C`).
- [ ] **600 DPI Mode** (`Speed Single 2.5M` / `Speed duplex 2.5M`).

### Output Image Validation:
- [ ] Decoded image matches reference scan quality:
  - Correct vertical geometry (no stretching, compression, or step loss).
  - No color channel shifts, banding, or sawtooth artifacts.
  - Proper framing and active scanning area alignment.

---

## 3. Failure Criteria
- Failure during any lifecycle stage (bite, button poll, shading, feed, eject).
- Paper slipping or jamming due to incorrect timing or acceleration profile.
- Inability to acquire clean image scans in target modes.
