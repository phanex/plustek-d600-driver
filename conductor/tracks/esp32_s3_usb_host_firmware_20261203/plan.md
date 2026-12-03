# Implementation Plan: ESP32-S3 USB Host Scanner Firmware

> **Canonical Hardware Specification:** [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md)

---

## Phase 1: ESP-IDF Project Setup & SSOT Driver Alignment
- [ ] Task 1.1: Initialize ESP-IDF v5.x project layout under `firmware/esp32/` (`CMakeLists.txt`, `main/`, `sdkconfig.defaults` with Octal PSRAM + USB Host).
- [ ] Task 1.2: Audit and rewrite `gl843_driver.{c,h}` strictly from `docs/HARDWARE_SSOT.md` (Control EP0 `bRequest` 4/12, Bulk OUT without ZLP, Interrupt `EP 0x83`, safe stop watchdog).
- [ ] Task 1.3: Export verified pre-stream tables, motor curves, and shading payloads into embedded C headers/partitions.

## Phase 2: Hardware Bring-Up on ESP32-S3
- [ ] Task 2.1: Verify USB Host enumeration of `07b3:0c27` (Full-Speed 64 B bulk MPS) and `Reg 0x41` / `Bank 0x21` polling.
- [ ] Task 2.2: Verify paper intake bite (`motor_bite_real.bin`), button trigger (`0x04`), and reverse eject (`frame_4969_512.bin`) on real hardware.

## Phase 3: Scan Streaming & Output Pipeline
- [ ] Task 3.1: Verify 300 DPI Simplex Grayscale & Color block streaming (`EP 0x81`) into PSRAM with `EP 0x83 = 0x20` dynamic EOP.
- [ ] Task 3.2: Evaluate USB 1.1 Full-Speed bandwidth limits for 300 DPI Duplex and 600 DPI Simplex modes.
- [ ] Task 3.3: Implement output transport (SD card / Wi-Fi / serial or JPEG encoding).
