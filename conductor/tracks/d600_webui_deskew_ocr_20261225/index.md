# Track: ESP32-S3 Web UI Simplification & Reliable A6 Deskew/Crop

- [Specification](./spec.md)
- [Implementation Plan](./plan.md)

**Status:** Agreed scope — ready to prototype/test JS locally before editing `web_server.c` and running 1 CI build.
**Base:** `526701e` (permanent `BUFSEL=0x0F` for `mode=0` verified live on hardware 2026-12-25).
**Note:** OCR / searchable "sandwich PDF" (`Tesseract` / `OCRmyPDF` + LLM-assisted) was explicitly moved to the server-side track [`d600_docker_sidecar_pipeline_20261210`](../d600_docker_sidecar_pipeline_20261210/plan.md).
