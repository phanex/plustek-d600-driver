# Track: ESP32-S3 USB Host Scanner Firmware

## Summary
Port the SSOT-verified Plustek D600 GL843 USB protocol (`docs/HARDWARE_SSOT.md` and `host_test/exact_*_sequence.json`) to an ESP-IDF v5.x firmware project on the ESP32-S3 (`firmware/esp32/`), replacing the early pre-SSOT draft files (`gl843_driver.h`, `gl843_driver.c`, `gl843_regmap.h`).

## Documents
- [Specification](./spec.md)
- [Implementation Plan](./plan.md)
