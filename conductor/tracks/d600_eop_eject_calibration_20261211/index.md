# Track: D600 Short-Media EOP & Reverse Eject Calibration (DocuAction Capture)

## Summary
Resolve the end-of-page (`EP 0x83 = 0x20` + `trailing_blocks`) and reverse-eject travel discrepancy observed on short media (`10x15` photo and thermal receipts) by capturing a targeted Wireshark/USBPcap trace from vendor `DocuAction` on the Windows analysis workstation and aligning `firmware/esp32/main/gl843_driver.c`.

## Documents
- [Specification](./spec.md)
- [Implementation Plan](./plan.md)
