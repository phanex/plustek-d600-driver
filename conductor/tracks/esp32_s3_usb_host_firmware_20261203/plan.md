# Implementation Plan: ESP32-S3 USB Host Scanner Firmware

> **Canonical Hardware Specification:** [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md)

---

## Phase 1: ESP-IDF Project Setup & SSOT Driver Alignment
- [x] Task 1.1: Initialize ESP-IDF v5.x project layout under `firmware/esp32/` (`CMakeLists.txt`, `main/`, `sdkconfig.defaults` with Octal PSRAM + USB Host).
- [x] Task 1.2: Audit and rewrite `gl843_driver.{c,h}` strictly from `docs/HARDWARE_SSOT.md` (Control EP0 `bRequest` 4/12, Bulk OUT without ZLP, Interrupt `EP 0x83`, safe stop watchdog).
- [x] Task 1.3: Export verified pre-stream tables, motor curves, and shading payloads into embedded C headers (`firmware/esp32/main/gl843_sequences.{h,c}`, 22 unique blobs / 144,384 B).

## Phase 2: Hardware Bring-Up on ESP32-S3
- [x] Task 2.1: Verify USB Host enumeration of `07b3:0c27` (Full-Speed 64 B bulk MPS) and `Reg 0x41` / `Bank 0x21` polling. `[VERIFIED LIVE: VID=0x07B3 PID=0x0C27, EP 0x81/0x02 64B, EP 0x83 1B, Reg 0x41=0xE8, Bank 0x21=0x00]`
- [x] Task 2.2: Verify paper intake bite (`motor_bite_real.bin`), button trigger (`0x04`), and reverse eject (`frame_4969_512.bin`) on real hardware. `[VERIFIED LIVE: bite + Bank 0x21=0x04 trigger + reverse eject in 579 ms]`

## Phase 3: Scan Streaming & Output Pipeline
- [x] Task 3.1: Verify 300 DPI Simplex Grayscale & Color block streaming (`EP 0x81`) into PSRAM with `EP 0x83 = 0x20` dynamic EOP. `[VERIFIED LIVE: Grayscale 74 blocks / 734,080 B @ 8 ms/block + Color 16 blocks / 476,160 B -> HTTPS 200]`
- [x] Task 3.2: Evaluate USB 1.1 Full-Speed bandwidth limits for 300 DPI Duplex and 600 DPI Simplex modes. `[VERIFIED LIVE over HTTPS chunked upload: Duplex 300 Color 261 KB/s, Simplex 600 Color 247 KB/s, Duplex 300 Gray 174 KB/s, Duplex 600 Color 171 KB/s, Duplex 600 Gray 196 KB/s]`
- [x] Task 3.3: Implement output transport (SD card / Wi-Fi / serial or JPEG encoding). `[VERIFIED LIVE: 16MB Dual-OTA (ota_0->ota_1 tested), NVS config, Wi-Fi STA+SoftAP, Web UI + REST API, 4MB PSRAM ring + Core-1 chunked HTTP/HTTPS uploader with CA/mTLS/auth, and cross-platform mock_receiver.py -> d600_image.py]`

## Phase 4: Hardware LEDs, ESP32 GPIO Buttons & On-Demand Admin Mode

> **Status: `[~]` — implemented, NOT compiled and NOT run on hardware.**
> The Phase 4 sources were written *after* the last green CI build (`47425395782`, 2026-12-04 21:07Z, commit `2ddb7d6`). `status_led.c.obj` is absent from `firmware/esp32/build/esp-idf/main/CMakeFiles/__idf_main.dir/` and `.ninja_log` contains no `status_led` / `Kconfig.projbuild` / `p4_cfg` entry, so ESP-IDF has never seen this code. Markers stay `[~]` until CI supplies a run id **and** the maintainer supplies a hardware note.
>
> Hardening, tests and evidence: [`../d600_esp32_phase4_hardening_20261205/`](../d600_esp32_phase4_hardening_20261205/index.md)

- [~] Task 4.1: Status LED Feedback (`status_led.{h,c}`, `Kconfig.projbuild` for WS2812 RGB via RMT or single GPIO LED)
  - Encode practical states: Ready (USB + Wi-Fi + Server OK), Busy/Uploading, Admin/SoftAP, Error (USB/Wi-Fi/Server unreachable or upload failed), and `idle_remind_min` power-off beacon.
  - Flash result (`1.5 s` green on `HTTP 200` / `3 s` red on failure) + periodic 20 s server health probe (`uploader_probe_health`).
  - *Known defects:* the health probe runs on the 4096 B supervisor stack and blocks it up to 8 s (F-01, F-02); `s_flash_until_us` is a non-atomic 64-bit read on a 32-bit core (F-07).
- [~] Task 4.2: ESP32 Hardware `BOOT` (`GPIO0`) Button
  - Debounced `GPIO0` input: short press toggles on-demand Admin Web UI + SoftAP, `3 s` hold forces Admin UI + SoftAP, `10 s` hold triggers NVS factory reset + reboot.
  - *Known defects:* no actual debounce and a 250 ms poll against a 50 ms threshold (F-06); the short-press toggle is gated on `outbound_only`, so with factory defaults the second press is a no-op (F-04); leaving admin mode never tears the SoftAP down (F-05).
- [~] Task 4.3: Outbound-Only Mode & On-Demand Web/AP Setup Mode (`web_server_stop` / `admin_timeout_min`)
  - Added NVS + Web UI options (`outbound_only`, `admin_timeout_min`, `idle_remind_min`) with automatic `httpd_stop` after inactivity.
  - *Known defects:* the inactivity auto-shutoff is also gated on `outbound_only` (F-04); `s_last_http_us` is a non-atomic 64-bit read (F-07).
