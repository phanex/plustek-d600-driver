# Implementation Plan: Web UI Simplification & Reliable A6 Deskew/Crop

> **Specification:** [spec.md](./spec.md)

---

## Phase 1: Pure Algorithm & Local Browser Test (Zero CI Builds)
- [x] Task 1.1: Implement the strict **edge-fit deskew → rotate on `#000` → `auto_crop` → adaptive histogram `Auto-levels`** pipeline in `scratch/test_deskew.html` and verify in browser on real D600 receipt scans (2026-12-25):
  - **Deskew:** Theil-Sen median slope on left/right paper edges (`skew=-2.38°`, `out=890×3767`, `217 ms`) — straight, accepted.
  - **Auto-crop:** 3-pass trim (`thr=64`, `>=55%` bright across real paper height/width + `2 px` inward) — tight; apparent even dark margin in preview was CSS `.cwrap` background/padding (`#020617`, `padding: 6px`), not uncropped pixels.
  - **Auto-levels:** Adaptive histogram (smooth `r=2`, dominant `paperPeak` in `120..254`, `wp` on upper-left slope `0.4*slope + 0.6*peak`, `bp` in valley before `inkPeak` in `15..110`, linear LUT `gamma=1.0`, proportional RGB scaling) — no posterized gray blotches, accepted (*"Не ідеально але краще. Так і залишаємо."*).
  - **Note on `Paper white`:** Optional 8× illumination divide (only useful for uneven creases/shadows; drop or keep off by default when porting to `web_server.c`).
- [ ] Task 1.2: Verify the exact same edge-fit logic translates cleanly to `sidecar/pipeline.py` (portable reference).

## Phase 2: Update `web_server.c` UI
- [x] Task 2.1: Remove `Send processed image(s) to API` card, `Manual crop (%)`, `Reset Crop`, `Paper white`, and 3 rotate buttons (`firmware/esp32/main/web_server.c`).
- [x] Task 2.2: Remove deceptive `.cwrap` dark background/padding (`padding: 0; background: transparent; border: 0;`), keeping `align-items: flex-start`.
- [x] Task 2.3: Add unified `[↻ 90°] [JPEG 92% | PNG] [Save]` bar at **both top and bottom** of each page card, plus the verified Phase 1 JS pipeline (`edge-fit` deskew → rotate on `#000` → 3-pass `auto_crop` → adaptive histogram `Auto-levels`). Also aligned `/config` `btn_window_ms` `min='200'`, added HTTP status check in `doOta()`, and reloaded `/config` form after `resetCfg()`.
- [x] Task 2.4: Merged Muse **Variant B (neutral graphite dark theme)** layout, grouped `/config` sections (`Network`, `Server upload`, `Button`, `Advanced` + separated `Factory reset`, `Firmware`), and UX copy from `origin/exp/webui-variants-muse` (`fe85d6d`), keeping the new JS pipeline, `/config` fixes, and `/api/ota` index `0` + `_Static_assert`.
- [~] Task 2.5: Syntax-check extracted JS with `node --check` and visually test the rendered HTML locally (`node --check` passed on both `/` and `/config` scripts; DOM id cross-check + synthetic skew/crop unit tests passed; `/api/ota` index `0` + `_Static_assert` verified).

## Phase 3: Single CI Build, OTA & Merge
- [ ] Task 3.1: One clean CI build (preserving `/api/ota` at index `0` + `_Static_assert`), OTA-flash, verify live scan on real receipt, record `[CI: <run-id> OK]`, delete `scratch/test_deskew.html`, merge `exp/fs-bufferfull-pre-scan-regs` → `master`, and close track.
