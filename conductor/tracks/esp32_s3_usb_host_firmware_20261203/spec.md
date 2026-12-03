# Specification: ESP32-S3 USB Host Scanner Firmware

> **Single Source of Truth (SSOT):** [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md)

---

## 1. Track Goal
Implement a standalone ESP-IDF v5.x firmware on ESP32-S3 (with Octal PSRAM) acting as USB Host for the Plustek MobileOffice D600 (`0x07B3:0x0C27`), capable of autonomous paper detection, intake bite, button trigger, scan acquisition, dynamic end-of-page stop, reverse ejection, and streaming/saving scanned output.

## 2. Key Technical Constraints
- **USB Full-Speed Limit:** ESP32-S3 USB OTG operates at **USB 1.1 Full-Speed (12 Mbps, 64-byte Bulk MPS)**, unlike PC USB 2.0 High-Speed (480 Mbps, 512-byte Bulk MPS). Validate Bulk IN throughput and GL843 line pacing / NAK behavior starting with 300 DPI Grayscale (`9,920 B/block`) and 300 DPI Color (`29,760 B/block`).
- **Pre-SSOT Cleanup:** Existing `firmware/esp32/gl843_driver.{c,h}` contain pre-SSOT assumptions (e.g., button `0x0C` instead of `0x04`, missing no-ZLP Bulk OUT rule, missing cold-boot sensor arming `6b326c126d406eff6fc0a608`, missing reverse eject) and must be brought strictly into alignment with `docs/HARDWARE_SSOT.md`.

## 3. Acceptance Criteria
- [ ] Valid ESP-IDF v5.x project structure (`CMakeLists.txt`, `main/`, `sdkconfig.defaults` with USB Host + PSRAM enabled).
- [ ] Reliable enumeration, sensor arming (`Reg 0x41`), paper bite, and button readout (`Bank 0x21` bit `0x04`) on ESP32-S3.
- [ ] Successful end-to-end scan, `EP 0x83 = 0x20` dynamic EOP, reverse eject, and hardware safe stop without stalls.
