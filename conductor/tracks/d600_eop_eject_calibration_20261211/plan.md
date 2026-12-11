# Implementation Plan: D600 Short-Media EOP & Reverse Eject Calibration

> **Specification:** [spec.md](./spec.md)

---

## Phase 1: Targeted `DocuAction` Capture (Windows Analysis PC)
- [ ] Task 1.1: Capture USBPcap trace of `DocuAction` scanning `10x15` cm photo in **300 DPI Simplex Color** (with front return eject) and **300 DPI Simplex Grayscale**.
- [ ] Task 1.2: Extract block count, `EP 0x83 = 0x20` trigger block, `Reg 0x3D..0x3F` step counts, and `eject` register writes; diff against `gl843_driver.c` and `driver/exact_*_sequence.json`.

## Phase 2: Firmware Fix & Live Calibration
- [ ] Task 2.1: Test calibrated `trailing_blocks`, `eject_per_blk`, and `eject_extra_steps` via `POST /api/config` (`http://<esp-ip>/api/config`), and patch any `pre-stream` / `SCAN_CMD` / `eject` discrepancy in `firmware/esp32/main/gl843_driver.c`.
- [ ] Task 2.2: Verify 100% full-length scan (with clean black transport margin at bottom) + clean front return eject on `10x15` photo, DM receipt, and A4 sheet (`Simplex Color`, `Simplex Gray`, `Duplex Color`).

## Phase 3: Lock Defaults & SSOT Update
- [ ] Task 3.1: Hardcode verified defaults into `gl843_driver.c` / `gl843_sequences.c` (`0` override needed) and update `docs/HARDWARE_SSOT.md`.
