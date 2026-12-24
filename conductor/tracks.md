# Tracks Registry

---
- [ ] **Track: D600 Reverse Eject & ESP32-S3 Sensor Diagnostics (Deferred)**
  *Link: [./tracks/d600_reverse_eject_sensors_debug_20261212/index.md](./tracks/d600_reverse_eject_sensors_debug_20261212/index.md)*
  *Status: Deferred until server-side Docker sidecar is operational; firmware runs clean forward passthrough (`passthrough = true`).*

- [ ] **Track: D600 Short-Media EOP & Reverse Eject Calibration (DocuAction Capture)**
  *Link: [./tracks/d600_eop_eject_calibration_20261211/index.md](./tracks/d600_eop_eject_calibration_20261211/index.md)*

- [x] **Track: Plustek D600 Simplex Protocol Replay & Host Replay**
  *Link: [./tracks/d600_protocol_replay_and_esp32_firmware_20261113/index.md](./tracks/d600_protocol_replay_and_esp32_firmware_20261113/index.md)*

- [x] **Track: Plustek D600 600 DPI Duplex (Color & Grayscale) Capture & Validation**
  *Link: [./tracks/d600_600dpi_duplex_validation_20261203/index.md](./tracks/d600_600dpi_duplex_validation_20261203/index.md)*

- [ ] **Track: ESP32-S3 USB Host Scanner Firmware**
  *Link: [./tracks/esp32_s3_usb_host_firmware_20261203/index.md](./tracks/esp32_s3_usb_host_firmware_20261203/index.md)*

- [ ] **Track: D600 Docker Sidecar, Post-Processing & LLM OCR Pipeline**
  *Link: [./tracks/d600_docker_sidecar_pipeline_20261210/index.md](./tracks/d600_docker_sidecar_pipeline_20261210/index.md)*
  *Status: Phases 1–3 verified live. Phase 4 (`[~]`) implemented but never compiled or run — see the hardening track.*

- [~] **Track: ESP32-S3 Phase 4 Hardening & Documentation Truth-Up**
  *Link: [./tracks/d600_esp32_phase4_hardening_20261205/index.md](./tracks/d600_esp32_phase4_hardening_20261205/index.md)*
  *Status: `[~]` in progress. CI baseline green (`51668103819`, `f4f025e`; `51682677272`, `526701e`). Permanent `mode=0` `BUFSEL=0x0F` fix verified live.*

- [~] **Track: ESP32-S3 Web UI Simplification & Reliable A6 Deskew/Crop**
  *Link: [./tracks/d600_webui_deskew_ocr_20261225/index.md](./tracks/d600_webui_deskew_ocr_20261225/index.md)*
  *Status: Agreed scope — ready to implement & test JS locally before 1 CI build. (OCR/sandwich PDF moved to `d600_docker_sidecar_pipeline_20261210`.)*
