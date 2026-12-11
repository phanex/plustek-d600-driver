# Track: ESP32-S3 Phase 4 Hardening & Documentation Truth-Up

## Summary
Follow-up track to `esp32_s3_usb_host_firmware_20261203`. The Phase 4 code (status LED, `BOOT` button, outbound-only / on-demand admin mode, idle reminder) was written after the last successful cloud build and has never been compiled or run. This track records the 2026-12-05 review findings (two S1 crash risks, four S2 defects, three S3 robustness issues, documentation/provenance drift) and schedules test-first fixes plus a full documentation truth-up so every `[VERIFIED LIVE: …]` badge in the SSOT resolves to a located artifact.

Protocol extraction is closed and stays closed: this track does not change `gl843_driver.c`, the scan sequences, timings, or payloads. Firmware builds continue to run exclusively in GitHub Actions.

## Documents
- [Specification](./spec.md)
- [Implementation Plan](./plan.md)
