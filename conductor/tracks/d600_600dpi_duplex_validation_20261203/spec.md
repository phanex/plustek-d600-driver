# Specification: 600 DPI Duplex (Color & Grayscale) Capture & Validation

> **Single Source of Truth (SSOT):** [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md)  
> **Factory Config Reference:** [docs/Scanapi.ini](../../../docs/Scanapi.ini) (`Speed duplex 2.5M`, `Speed Single 2.5M`)

---

## 1. Gap Statement
All 300 DPI modes (Simplex Color, Duplex Color, Simplex Grayscale/BW, Duplex Grayscale/BW) and 600 DPI Simplex Color are live-verified on hardware. The remaining modes defined in `docs/Scanapi.ini` are **not yet captured or live-verified**:
- **600 DPI Duplex Color** (`Sheetfed\DUPLEX\Color\600` -> `Speed duplex 2.5M`)
- **600 DPI Duplex Grayscale / BW** (`Sheetfed\DUPLEX\Gray\600` / `BW\600` -> `Speed duplex 2.5M` + `04.0C=08` / `04.8C=08`)
- **600 DPI Simplex Grayscale / BW** (`Sheetfed\SINGLE\Gray\600` / `BW\600` -> `Speed Single 2.5M` + `04.0C=08` / `04.8C=08`)

Per the **Zero Invented Constants** rule, the following unknowns must come from real `DocuAction` USBPcap captures on Windows before adding them to `host_test/d600_driver.py`:
1. Rear CIS 600 DPI shading calibration tables (`2 × (30,208 + 512 B)` for Rear CIS).
2. Exact `0x82` Bulk IN block size and split (`59,520 B` vs `119,040 B` at 600 DPI Duplex).
3. Exact `Reg 0x10..0x15` exposure, motor timers, and 512 B/1536 B feed payloads for 600 DPI Grayscale and 600 DPI Duplex.
4. Exact trailing block count after `EP 0x83 = 0x20` for Rear CIS at 600 DPI (`~80` blocks vs `40` at 300 DPI Duplex).

## 2. Acceptance Criteria
- [ ] USBPcap traces captured from Windows `DocuAction` (`docuaction_600_duplex_color.pcapng`, `docuaction_600_duplex_gray.pcapng`, and optionally `docuaction_600_gray.pcapng`).
- [ ] Exact JSON sequences and `bulk_out` payloads extracted and stored under `host_test/`.
- [ ] `host_test/d600_driver.py` and `host_test/d600_image.py` updated and live-verified on Linux (`libusb-1.0`) / Windows (`usbscan.sys`).
- [ ] `docs/HARDWARE_SSOT.md` updated with verified block sizes, pixel interleaving, and trailing block counts.
