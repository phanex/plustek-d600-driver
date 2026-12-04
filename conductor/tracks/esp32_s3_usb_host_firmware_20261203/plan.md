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

## Phase 4: Hardware LEDs, ESP32 GPIO Buttons & On-Demand Admin Mode (Planned)
- [ ] Task 4.1: Status LED Feedback (`status_led.{h,c}`, configurable GPIO / WS2812 RGB or single LED via Kconfig)
  - Encode scanner & network state via LED color/blink patterns (`Disconnected`, `SoftAP Setup`, `Armed`, `Clamped`, `Biting / Scanning / Uploading`, `Error`).
  - Flash confirmation pulses (`1x` / `2x` / `3x`) when button presses register.
- [ ] Task 4.2: ESP32 Hardware GPIO Buttons (`BOOT` `GPIO0` + optional external pins via Kconfig)
  - Debounced GPIO input supporting quick press vs held recovery action without conflicting with the scanner's own `EP 0x83` `1x/2x/3x` button.
  - Hold `BOOT` (`~3 s`) to force SoftAP + Admin UI (ESP3D-style failsafe provisioning); optional long factory-reset hold (`~10 s`) or enclosure preset/eject trigger.
- [ ] Task 4.3: Outbound-Only Mode & On-Demand Web/AP Setup Mode (`web_server_stop` / timeout)
  - Add NVS option for **Outbound-Only Runtime** (Web UI `httpd` disabled during normal scanning; ESP32 only initiates outbound HTTP/HTTPS `POST` uploads to `upload_url`).
  - Pressing the ESP32 setup button (or scanner `Setup Wi-Fi` button action) starts the HTTP admin server (and optional `D600-Scanner` SoftAP at `192.168.4.1`) with an inactivity auto-shutoff timer (e.g. `10 min`) or button toggle off.
  - Keep existing automatic ESP3D-style SoftAP fallback (`wifi_mgr.c`) when `wifi_ssid` is blank or STA fails for `> 15 s`.
