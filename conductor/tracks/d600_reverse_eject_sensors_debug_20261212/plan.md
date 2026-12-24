# Implementation Plan: D600 Reverse Eject & ESP32-S3 Sensor Diagnostics

> **Specification:** [spec.md](./spec.md)

---

## Phase 1: Isolate `EP 0x83 = 0x20` & `MOTOR_BUSY` Root Cause on ESP32-S3
- [ ] Task 1.1: Compare ESP-IDF `usb_host` Full-Speed interrupt pipe (`EP 0x83` `bInterval` / URB resubmit) and `SCAN_CMD` timing against Windows USB 2.0 High-Speed trace (`docuaction_eop_300_color.pcapng`).
- [ ] Task 1.2: Test whether `EP 0x83 = 0x20` mid-page triggers and `Reg 0x41` `MOTOR_BUSY` early-clear disappear when matching `DocuAction` pre-eject (`0x7E=0x00`, `0x03=0x40` for all modes) and post-eject (`0x6C=0x90`, `0x02=0x18`) sequences and polling cadence (`51 ms`).
  - *Observed 2026-12-24 (`f4f025e`):* `EP 0x83 = 0x20` fires independently of `BUFSEL` (`0x63` → blk 171/178, `0x0C` → blk 171/318/370, `0x0F` → blk 344, `0xC5` → blk 329) and fires 2× within 1 ms in idle right after `bite` (`B21=0x00`, `R41=0xE5`), including when paper intake fails to latch. Optical EOP + `seen_paper=1` safely ignores mid-scan `0x20`. Post-scan twitching/strobing in `mode=0` was fixed separately via `BUFSEL=0x0F` (`docs/d600-twitch-root-cause.md`); reverse eject itself remains deferred pending Task 2.1.

## Phase 2: Reliable Front Reverse Eject
- [ ] Task 2.1: Determine exact physical distance between pinch rollers and Front/Rear CIS sensors, and verify whether `DocuAction`'s `EP 0x83 = 0x20 + 26 trailing` stops *before* the trailing edge clears the pinch rollers (`0.0 mm` black margin).
- [ ] Task 2.2: Validate 10 consecutive clean reverse ejects across 300/600 DPI Simplex/Duplex on short receipts, `10x15` photos, and A4 sheets without paper chatter or rear drop-out, then re-enable reverse eject in the Web UI.
