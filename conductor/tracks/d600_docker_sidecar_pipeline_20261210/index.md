# Track: D600 Docker Sidecar, Post-Processing & LLM OCR Pipeline

## Summary
Build a Portainer-ready Docker sidecar and standalone CLI tools (`bin2pdf` and `llm-pdf-ocr`) that receive raw GL843 `.bin` streams from the ESP32-S3, apply commercial-grade per-profile post-processing (`gray` receipts including colored-paper channel selection + Background Division; `color` ID cards/licenses with CIS white-balance + mild LAB CLAHE + auto-crop + deskew), produce optimally compressed PDFs for Paperless-ngx `/consume`, and add a standalone LLM sandwich-PDF OCR CLI (`glm-ocr` via `llama-swap`) in the final phase.

## Documents
- [Specification](./spec.md)
- [Implementation Plan](./plan.md)
