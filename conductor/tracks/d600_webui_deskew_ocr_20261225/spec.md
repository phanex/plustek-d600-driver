# Specification: Web UI Simplification & Reliable A6 Deskew/Crop

## 1. Confirmed Hardware Baseline
- **Scanner:** Plustek MobileOffice D600 — **A6 sheetfed** (`105 mm` / `1,240 px` at 300 DPI), receipts and small documents on solid black (`~0`) transport background.
- **Firmware:** `526701e` (`ota_0`, `BUFSEL=0x0F` for `Simplex 300 DPI Color`, `7 MB` PSRAM ring buffer, `/api/dbg_ctrl` & `/api/logs` removed, `/api/ota` at index `0` + `_Static_assert`) — verified live: *"Сам процес добре."*

## 2. Final Agreed Web UI Design
- **Remove completely:**
  - `Send processed image(s) to API` card (and any `Send` button on the preview card — local browser scan is strictly for local view/save; server pipeline handles automated ingestion).
  - `Manual crop (%)` collapsible sliders.
  - `Reset Crop` button.
  - `Mirror` checkbox (Front mirrored / Rear upright automatically per `HARDWARE_SSOT.md §8`).
  - Extra rotate buttons (`-90°`, `+90°`, `180°`).
- **Keep minimal top controls:**
  - `Auto-crop` (on by default)
  - `Auto-deskew` (on by default)
  - `Auto-levels` (on by default — adaptive histogram; **no** `Paper white` checkbox needed on D600's uniform CIS lamp)
- **Preview container (no deceptive dark frame):**
  - Remove `.cwrap` dark background/padding (`padding: 0; background: transparent; border: 0;`) so users never mistake container padding for uncropped black scanner margins.
  - Keep `align-items: flex-start` + vertical scroll so tall receipts always start at the top.
- **Single logical action bar — duplicated at BOTH top and bottom of each page card:**
  - `[↻ 90°]` (single button; 4 clicks = 0°, 2 clicks = 180°)
  - `[JPEG (92%) | PNG]` dropdown
  - `[Save]` button (downloads file in selected format)

## 3. Reliable A6 Deskew & Crop Pipeline (Portable to JS & Python Sidecar)
Because the D600 is an **A6 sheetfed scanner**, receipts/cards sit on a solid black transport background with crisp straight edges. No heavy OpenCV.js/jscanify WASM and no A4 fallback bloat.

**Strict order of operations (fixes both inaccurate skew AND white corner wedges):**
1. **Paper-edge fit on raw uncropped image** (before any crop or enhancement):
   - Threshold bright paper vs black background (`lum > 36`).
   - Sample left-most and right-most paper pixels across the middle `10%..90%` of rows (ignoring empty top/bottom rows and outliers).
   - Compute robust **median / RANSAC slope** of the left and right edges (ignores torn/folded corners and dark ink touching the edge).
   - Clamp to `[-10°, +10°]`; skip rotation if `|angle| < 0.15°`.
2. **Rotate around center on black background (`#000`)** (no white corner wedges ever).
3. **Run `auto_crop` AFTER rotation** (requires `>= 15%` bright pixels in row/column, small pad; trims black transport cleanly inside the straightened paper rectangle).
4. **Run `Doc enhance` LAST** (strictly on the cropped paper interior: 8× downsampled morphological closing + box blur + division + percentile stretch + mild gamma, preserving colored stamps/logos).

## 4. Scope Boundary
- **Client-side / ESP32 Web UI:** Clean scan, reliable A6 deskew/crop/adaptive `Auto-levels`, local PNG/JPG save.
- **Visual design variants (optional):** Maintainer may ask Muse on GitHub to propose alternative HTML/CSS layouts on a separate branch, preserving the exact JS functional contract and keeping `/api/ota` at index `0` (`_Static_assert` in `web_server.c`).
- **OCR / Searchable "Sandwich PDF":** Out of scope here — handled on the server sidecar (`d600_docker_sidecar_pipeline_20261210`) with lightweight **Tesseract/OCRmyPDF** + optional LLM-assisted correction/JSON extraction (no heavy Surya).
