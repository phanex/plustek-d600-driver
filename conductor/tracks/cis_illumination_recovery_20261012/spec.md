# Specification: CIS Illumination & USB Endpoint Recovery

## Overview
This track resolves two critical hardware-level issues in the Plustek MobileOffice D600 scanner test bench (`scanner_daemon.py` and supporting host scripts):
1. **Unlit CIS / Dark Scans:** The CIS LED lamp fails to illuminate during scanning because missing prescan register setup frames (frames 1758-1770 in `capture.json`) were omitted from `prescan_sequence.json`, and optical calibration status synchronization exited prematurely on stale status `0xA5`.
2. **USB Bulk Endpoint Stall on Stream End:** When a document finishes or a line read times out, Bulk Endpoint 0x81 remains halted in a STALL condition, preventing consecutive scans without restarting the process.

## Functional Requirements
- **FR1: Complete Prescan Register Configuration:** Include omitted Wireshark capture frames 1758–1770 into the setup sequence:
  - Register `0x03 = 0x40` (CIS lamp enable / AFE mode)
  - Register `0x03 = 0x50` (exposure clock lock)
  - Bank `0x16 = 0xA4` (AFE front/back PGA gain and offset registers)
- **FR2: Robust Optical Calibration Sync:** Implement an active status handshake that waits for the GL843 status cycle (`0xC5`/`0xE5` -> `0xA5`) with a 3.0-second timeout, ensuring CIS illumination stabilizes and optical reference levels are acquired before motor feed starts.
- **FR3: USB Bulk IN Endpoint Recovery:** Implement automatic `clear_halt(0x81)` on both normal scan completion and timeout/error conditions to ensure consecutive scans succeed without device re-enumeration.
- **FR4: Clean Image Generation:** Produce valid, bright 24-bit RGB scans where real text and color features are visible (mean pixel luminance > 50 for white paper/receipts).

## Non-Functional Requirements
- **Zero EP0 Traffic during Bulk IN:** Maintain strict isolation between EP0 control transfers and Bulk IN EP 0x81 reading during the active scan loop to prevent motor PWM jitter.
- **Timing & Latency:** Optical calibration handshake must complete within 3 seconds under normal operation.

## Acceptance Criteria
- [ ] Physical verification: Front (and back) CIS LED illuminates visibly through the scan bar during scan execution.
- [ ] Output verification: Scanned test document yields non-black 24-bit RGB image with clear text/graphics (mean brightness > 50).
- [ ] Consecutive scan test: At least 2 consecutive scan runs can be performed back-to-back without USB errors or script restarts.
- [ ] Paper handling: Paper feeds smoothly without motor shudder, and ejects completely upon tail exit.

## Out of Scope
- ESP-IDF C firmware porting (deferred to Track 2).
- Network streaming (Wi-Fi/HTTP).
