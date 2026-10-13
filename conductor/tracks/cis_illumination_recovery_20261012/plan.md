# Implementation Plan: CIS Illumination & USB Endpoint Recovery

## Phase 1: CIS Illumination & Optical Calibration Sequence [checkpoint: e2de45d]

- [x] Task: Write failing unit/regression test for prescan sequence and status cycle b67500e
  - [x] Create test in `host_test/test_prescan_sequence.py` verifying `prescan_sequence.json` includes frames 1758–1770 and optical sync logic
  - [x] Run test and confirm failure (Red Phase)
- [x] Task: Update prescan sequence and optical sync in host test bench b1c5b95
  - [x] Re-extract and add frames 1758–1770 (`Reg 0x03=0x40`, `0x03=0x50`, `Bank 0x16=0xA4`) into `prescan_sequence.json`
  - [x] Implement robust optical status cycle detection (wait for `0xC5`/`0xE5` transition -> `0xA5`) in `scanner_daemon.py`
  - [x] Rerun test to pass (Green Phase)
- [x] Task: Phase Verification & Checkpoint (Refer to workflow.md) e2de45d

## Phase 2: USB Bulk Endpoint Recovery & Consecutive Scanning [checkpoint: 3c9e1fc]

- [x] Task: Write failing unit test for endpoint halt clearing and recovery 4e6dcf9
  - [x] Create test in `host_test/test_endpoint_recovery.py` verifying `clear_halt(0x81)` invocation upon simulated transfer timeout/completion
  - [x] Run test and confirm failure (Red Phase)
- [x] Task: Implement endpoint stall recovery in scanner daemon 3c9e1fc
  - [x] Add `dev.clear_halt(0x81)` and buffer flush in try/finally cleanup of scan routine in `scanner_daemon.py`
  - [x] Rerun test to pass (Green Phase)
- [x] Task: Phase Verification & Checkpoint (Refer to workflow.md) 3c9e1fc

## Phase 3: Live Hardware Verification & End-to-End Image Capture

- [ ] Task: Execute live hardware test with real document
  - [ ] Run live scan via `scanner_daemon.py`, verifying physical CIS LED light and smooth feed
  - [ ] Verify scanned image in `host_test/d600_image.py` produces valid non-black 24-bit RGB (mean luminance > 50)
  - [ ] Execute consecutive scan run to confirm endpoint recovery without process restart
- [ ] Task: Phase Verification & Checkpoint (Refer to workflow.md)
