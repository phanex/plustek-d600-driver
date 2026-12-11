# Specification: D600 Short-Media EOP & Reverse Eject Calibration

## 1. Current State (Verified Live on ESP32-S3 `2f7b85a`)
- **Fixed:**
  - Reverse eject motor-state bug (`gl843_safe_stop()` was resetting motor registers before `gl843_execute_eject_steps()`, and `MOTOR_BUSY` was polled without startup delay, causing 22 ms no-op eject). Now runs `884–1692 ms`.
  - Mid-scan `READ_EXT(0x21)` bank-switch corruption causing diagonal static noise.
  - Honest LED state machine (`IDLE_EMPTY` dim white, `PAPER_CLAMPED + server_ok` solid green, `ERROR` double red, `BUSY` cyan) + `keep-alive` probe on `bite`.
  - Live calibration overrides exposed in `GET/POST /api/config` (`NVS` `P402`): `eject_per_blk`, `eject_extra_steps`, `trailing_blocks`.
- **Remaining Issue:**
  - On short media (`10x15` cm photo and `~230 mm` DM receipt), `EP 0x83 = 0x20` fires before the bottom of the media clears the CIS.
  - With `trailing_blocks = 26` (`148` blocks in Grayscale, `120` in Color), ~2–6 cm at the bottom is cut off.
  - With `trailing_blocks = 70` or `120` (`178–201` blocks), the `150 mm` photo exits out the rear rollers completely (`eject = false`), yet ~2 cm of the bottom is still missing from the scanned image.

## 2. Diagnostic Hypothesis to Verify via `DocuAction`
Capture a single targeted USBPcap trace of `DocuAction` scanning the exact `10x15` cm photo (300 DPI Color + 300 DPI Grayscale with front return eject) to inspect:
1. Exact `pre-stream` feed distance vs `Block 1` start position.
2. Exact block count and `EP 0x83 = 0x20` frame timestamp / `trailing_blocks` used by `DocuAction`.
3. Whether `DocuAction` reads black transport lines at the end of the photo.
4. Exact reverse-eject register sequence (`Reg 0x02`, `0x3D..0x3F`, `0x7E`, `0x03`) for short media.
