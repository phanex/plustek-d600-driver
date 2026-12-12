# Specification: D600 Reverse Eject & ESP32-S3 Sensor Diagnostics

> **Status:** Deferred until after the server-side Docker sidecar & post-processing pipeline (`d600_docker_sidecar_pipeline_20261210`) is operational.
> **Debug Snapshot:** Git tag `debug-eop-eject-20261212` (`1ca3df5`) preserves the NVS calibration overrides and diagnostic logging.

## 1. Proven Working Baseline
- **Full-length USB 1.1 streaming:** 300 DPI Simplex Color/Gray and 600 DPI Duplex Color (`1,302` blocks / `154,990,080 B` on a ~44 cm receipt) stream cleanly over Wi-Fi with zero dropped lines.
- **Optical CIS EOP:** Using `tail_mean < 4.0` and `pct_gt20 < 1%` on line 7 of each block reliably detects paper exit across both Front and Rear CIS sensors without premature cutoffs.
- **Front/Rear physical offset:** Front CIS clears paper ~10.2 mm (~15 blocks / 120 lines at 300 DPI; ~30 blocks / 240 lines at 600 DPI) ahead of Rear CIS. Server-side post-processing handles trimming/alignment.
- **Production eject mode:** Forward passthrough (`passthrough = true`) is used as the default/sole UI eject mode until reverse eject is solved.

## 2. Unresolved ESP32-S3 Sensor & Reverse Eject Issues
1. **Premature `EP 0x83 = 0x20` (`AdfSensorMask`) during active scan:**
   - On Windows (`DocuAction` and `driver/d600_driver.py`), `EP 0x83 = 0x20` fires once when the trailing edge leaves the entry sensor (`block 266`/`282` on 20 cm receipt).
   - On ESP32-S3 USB Host (12 Mbps Full-Speed), `EP 0x83 = 0x20` fires prematurely mid-page (`block 104–112` in 300 Color, `block 170` in 300 Gray, `block 493`/`1145` in 600 Duplex Color).
   - `Bank 0x21` bit `0x20` also emits 16 ms pulses (`0x00 -> 0x20 -> 0x00`) in idle while paper is clamped or empty.
2. **Premature `Reg 0x41` `MOTOR_BUSY` (`0x01`) clear during reverse eject:**
   - On Windows (`DocuAction` / `d600_driver.py`), `Reg 0x41 & 0x01` stays `1` for the full `~1.65 s` reverse move (`11,950–12,966` steps).
   - On ESP32-S3, `MOTOR_BUSY` intermittently clears in `48 ms` or `< 1265 ms`, causing `gl843_safe_stop()` to abort the motor unless a `min_ms` floor is enforced.
3. **Short-media reverse grip failure after full scan:**
   - On 600 DPI Duplex (`400` blocks mid-page stop, `8,900` steps), reverse eject returned cleanly to the exact starting position.
   - After a full scan (`299` blocks at 300 DPI, `12` black lines / `1.0 mm` past CIS; or `1,302` blocks at 600 DPI), the pinch rollers chatter/fail to grip the trailing edge reliably and the media either slips or jams/exits out the rear.

## 3. Sensors That Could Not Be Reliably Used on ESP32-S3
- `EP 0x83` interrupt bit `0x20` (`AdfSensorMask`) for dynamic end-of-page detection.
- `Bank 0x21` bit `0x20` (`READ_EXT(0x21)`) for steady-state paper feed presence (and unsafe mid-scan due to bank-switch corruption).
- `Reg 0x41` bit `0x01` (`MOTOR_BUSY`) alone as a sole completion signal during reverse eject without a step-time floor.
