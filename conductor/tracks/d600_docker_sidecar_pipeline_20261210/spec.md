# Specification: D600 Docker Sidecar, Post-Processing & LLM OCR Pipeline

## 1. Agreed Architecture (from `/grill-me`)
1. **Single Docker Container for Portainer:**
   - FastAPI HTTP receiver + async background worker queue + `bin2pdf` CLI + (in final phase) `llm-pdf-ocr` CLI.
   - Volumes: `/consume` (final PDFs delivered atomically to Paperless-ngx) and `/data` (raw `.bin` + `.meta.json` + debug artifacts).
2. **Async Ingestion Contract:**
   - Receiver accepts `POST` chunked binary stream from ESP32-S3 with `X-D600-*` headers (`X-D600-Mode-Id`, `X-D600-Side`, `X-D600-Color`, `X-D600-DPI`, `X-D600-Duplex`, optional `X-Profile`) and optional `D600_AUTH_TOKEN`.
   - Saves raw `.bin` + `.meta.json` and returns `HTTP 200` to ESP32 immediately; background worker runs `bin2pdf` (and later `llm-pdf-ocr`) before atomic move to `/consume`.
3. **Debug & Raw Retention (`D600_DEBUG` / `D600_RAW_TTL_DAYS`):**
   - `D600_DEBUG=true|false`: when enabled, preserves raw `.bin`, `.meta.json`, and intermediate pre/post-processed PNGs for tuning and reprocessing.
   - `D600_RAW_TTL_DAYS` (e.g. `14`, `0` = delete immediately after PDF creation): background cleanup purges expired raw/debug files.
4. **Commercial-Grade Post-Processing & `bin2pdf` Compression:**
   - **`docG` Profile (Grayscale Receipts & Text Docs):** Large-kernel Background Division (paper whitening) -> Auto-Crop black scanner margins -> Deskew -> Black/White point stretch -> lossless Flate PDF at exact DPI.
   - **`docC` Profile (Color Documents / Receipts on Colored Paper / Stamps & Signatures):** Luminance-channel (`L` in `LAB`) Background Division preserving color saturation -> Auto-Crop -> Deskew -> JPEG `4:4:4` (`subsampling=0`, `quality=88`) PDF at exact DPI.
   - **`photo` Profile (ID Cards, Driver's Licenses, Insurance Cards, Photos):** CIS `front`/`rear` white-balance calibration (no paper whitening) -> mild `LAB` CLAHE -> Auto-Crop -> Deskew -> JPEG `4:4:4` (`subsampling=0`, `quality=90`) PDF at exact DPI.
   - **`--raw` flag:** Disables tonal enhancement (keeps crop/deskew optional) for raw inspection.
   - **Duplex:** Assembles `front` + `rear` into a 2-page PDF.
5. **Final Phase — `llm-pdf-ocr` CLI (Tesseract Replacement):**
   - Standalone CLI: `llm-pdf-ocr input.pdf output.pdf` (configurable via args and env vars for `llama-swap` / `glm-ocr` OpenAI-compatible API).
   - Usable both inside the sidecar worker and externally as a drop-in replacement for Tesseract / `PAPERLESS_PRE_CONSUME_SCRIPT`.
