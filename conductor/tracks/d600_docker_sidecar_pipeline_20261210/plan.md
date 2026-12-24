# Implementation Plan: D600 Docker Sidecar, Post-Processing & LLM OCR Pipeline

> **Specification:** [spec.md](./spec.md)

---

## Phase 1: `bin2pdf` Core Converter & Per-Profile Post-Processing
- [x] Task 1.1: Create `sidecar/` package structure (`requirements.txt`, `decoder.py`, `pipeline.py`, `pdf_pack.py`, `bin2pdf.py`) accepting `--profile docG|docC|photo|auto`, `--raw`, `--mode-id`, `--side`, `--color`, `--dpi`, or `--meta`.
- [x] Task 1.2: Implement geometry pipeline in OpenCV: Auto-Crop (scanner transport margins & document bounds) + Deskew (`minAreaRect` contour/text-line angle correction).
- [x] Task 1.3: Implement `docG`, `docC`, and `photo` tonal/color profiles (Background Division, luminance whitening preserving color accents, CIS `front`/`rear` white-balance + mild LAB CLAHE).
- [x] Task 1.4: Implement optimal PDF assembly (`img2pdf` with exact DPI metadata, Flate for `docG`, JPEG `4:4:4` for `docC`/`photo`, 2-page PDF for `duplex`) and unit tests (`7 passed`).

## Phase 2: FastAPI Sidecar Receiver, Async Queue & Debug/TTL Retention
- [x] Task 2.1: Implement FastAPI receiver (`POST /upload` + `POST /` + `GET /health`) with optional `D600_AUTH_TOKEN`, immediate `.bin` + `.meta.json` persistence, and instant `HTTP 200` response to ESP32-S3.
- [x] Task 2.2: Implement async background worker queue (`bin2pdf` -> atomic move to `/consume`) plus `D600_DEBUG` artifact saving and `D600_RAW_TTL_DAYS` scheduled cleanup.
- [x] Task 2.3: Add CLI reprocessing helper (`sidecar/reprocess.py`) to re-run `bin2pdf` on archived `/data/raw/*.bin` files when tuning post-processing (`9 passed` total).

## Phase 3: Docker & Portainer Deployment
- [ ] Task 3.1: Add `sidecar/Dockerfile` and `sidecar/docker-compose.yml` (Portainer-ready stack with `/consume` and `/data` volumes + env vars).
- [ ] Task 3.2: Verify end-to-end flow with `firmware/esp32/tools/mock_receiver.py` / real ESP32-S3 scan payloads.

## Phase 4: `llm-pdf-ocr` Sandwich PDF CLI (`glm-ocr` via `llama-swap`)
- [ ] Task 4.1: Build standalone `llm-pdf-ocr input.pdf output.pdf` CLI (OpenAI-compatible `glm-ocr` API, env + CLI flags, retry for `llama-swap` model switching).
  - *Decision 2026-12-25:* Replace heavy **Surya** line-box detector with lightweight **Tesseract / `ocrmypdf` (`hOCR` / word+line bounding boxes)** — CPU-only, tens of MB, <1 s per A6 receipt — feeding coordinates into the invisible PDF text layer, with optional LLM (`glm-ocr`) correction / structured JSON extraction. (Browser `tesseract.js` is also viable only on client side if ever needed; not hosted on ESP32.)
- [ ] Task 4.2: Integrate optional `D600_OCR_ENABLE=true|false` hook in the sidecar async worker before moving PDFs to `/consume`, and verify both CLI standalone mode and sidecar mode.
