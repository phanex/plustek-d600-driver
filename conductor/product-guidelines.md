# Product Guidelines: Plustek MobileOffice D600 Driver & Firmware

## Design & Physical UX Principles
- **Predictable Mechanical Handling:**
  - **Auto-Bite on Insertion:** When paper reaches `DOCSNR` (sensor trigger), smoothly grip paper by ~2-3 mm without jamming or excessive motor stress.
  - **Safe Idle State:** De-energize motor coils immediately when idle (`REG 0x02 = 0x00`) to prevent motor heating, gear wear, and allow smooth manual insertion/removal.
  - **Deterministic Ejection:** On scan completion or cancel, perform high-speed reverse feed (`REG 0x02 = 0x1C`) to return the sheet to the user safely.
  - **Zero Control Interference:** During active Bulk IN scanning, never issue Control EP0 transfers that perturb the hardware motor PWM clock.

## Embedded System & Reliability Principles
- **Graceful USB Fault Recovery:** Automatically clear endpoint halts (`clear_halt(0x81)`) and perform GL843 soft-resets upon communication timeouts or disconnects.
- **Strict Buffer Safety:** Manage line buffers with bounded allocations in PSRAM; prevent DMA overflows and ensure deterministic frame delimitation.
- **Low-Latency Feedback:** Signal hardware button events (single click for Simplex, double click for Duplex) via onboard status LEDs or serial telemetry without perceptible delay.

## Code Quality & Architecture Standards
- **Separation of Concerns:** Keep raw GL843 register operations (`gl843_regmap.h`) decoupled from high-level scan workflows (`gl843_driver.c`).
- **Parity Between Host Test-Bench and Firmware:** Validate all register sequences and timing on the Python test harness before committing to ESP-IDF C.
- **Observability:** Structured logging with hex codes, line counters, and sensor statuses for rapid field diagnostics.
