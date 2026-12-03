# Implementation Plan: 600 DPI Duplex (Color & Grayscale) Capture & Validation

> **Canonical Hardware Specification:** [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md)

---

## Phase 1: Windows USBPcap Capture (Prerequisite)
- [x] Task 1.1: Capture `host_test/docuaction_600_duplex_color.pcapng` in Windows using Wireshark/USBPcap + DocuAction (600 DPI Duplex Color).
- [x] Task 1.2: Capture `host_test/docuaction_600_duplex_gray.pcapng` in Windows using Wireshark/USBPcap + DocuAction (600 DPI Duplex Grayscale).
- [ ] Task 1.3: (Optional) Capture `host_test/docuaction_600_gray.pcapng` (600 DPI Simplex Grayscale).

## Phase 2: Protocol Extraction & Driver/Decoder Support
- [x] Task 2.1: Extract `host_test/exact_600_duplex_color_sequence.json` + `host_test/payloads_600_duplex_color/` and verify `0x82` block size (`118,784 + 256 = 119,040 B`).
- [x] Task 2.2: Extract `host_test/exact_600_duplex_gray_sequence.json` + `host_test/payloads_600_duplex_gray/` and verify grayscale line layout (`4,960 B/line`, `39,424 + 256 = 39,680 B`).
- [x] Task 2.3: Add `--600dpi --duplex` and `--600dpi --duplex --gray` modes to `host_test/d600_driver.py` and `host_test/d600_image.py`.

## Phase 3: Live Hardware Verification & SSOT Update
- [x] Task 3.1: Run live `--600dpi --duplex` (Color) scan on real hardware and inspect decoded Front + Rear PNGs (`task-1820`: 189 blocks, `2013x1305` / `2014x1304` RGB, reverse eject `659ms`).
- [x] Task 3.2: Run live `--600dpi --duplex --gray` (Grayscale + `--bw`) scan on real hardware and inspect decoded Front + Rear PNGs (`task-1828`: 192 blocks, `2013x1317` L / 1-bit BW, reverse eject `644ms`).
- [x] Task 3.3: Update `docs/HARDWARE_SSOT.md` with verified 600 DPI Duplex specifications.
