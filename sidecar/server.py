#!/usr/bin/env python3
"""Minimal zero-retention FastAPI receiver and PDF worker for Plustek D600 -> Paperless."""

from __future__ import annotations

import asyncio
import datetime
import hmac
import logging
import os
import sys
import uuid
from contextlib import asynccontextmanager
from dataclasses import dataclass
from pathlib import Path
from typing import Optional

from fastapi import FastAPI, HTTPException, Request, Response

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from sidecar.bin2pdf import convert_bin_to_pdf  # noqa: E402
from sidecar.decoder import ScanMeta  # noqa: E402
from sidecar.pipeline import ProcessOptions  # noqa: E402

logging.basicConfig(level=logging.INFO, format="%(asctime)s [%(levelname)s] %(message)s")
log = logging.getLogger("d600_sidecar")

MAX_UPLOAD_BYTES = 128 * 1024 * 1024  # 128 MB safety ceiling


@dataclass
class SidecarConfig:
    consume_dir: Path
    auth_header: str
    auth_token: str
    default_profile: str
    default_gamma: float = 1.0

    @classmethod
    def from_env(cls) -> "SidecarConfig":
        try:
            gamma = max(0.5, min(2.5, float(os.environ.get("D600_DOC_MIDTONE", "1.0"))))
        except ValueError:
            gamma = 1.0
        return cls(
            consume_dir=Path(os.environ.get("D600_CONSUME_DIR", "/consume")),
            auth_header=os.environ.get("D600_AUTH_HEADER", "Authorization").strip() or "Authorization",
            auth_token=os.environ.get("D600_AUTH_TOKEN", ""),
            default_profile=os.environ.get("D600_DEFAULT_PROFILE", "auto").strip() or "auto",
            default_gamma=gamma,
        )


def process_job_sync(job_id: str, raw_bytes: bytes, meta: ScanMeta, cfg: SidecarConfig) -> Path:
    """Decode in-memory raw stream, enhance, build PDF, and atomically write into consume_dir."""
    opts = ProcessOptions(profile=meta.profile or cfg.default_profile, gamma=meta.gamma)
    pdf_bytes, used_profiles = convert_bin_to_pdf(raw_bytes, meta, opts)

    # Temp file lives inside consume_dir so os.replace() stays atomic on the same filesystem mount
    cfg.consume_dir.mkdir(parents=True, exist_ok=True)
    tmp_pdf = cfg.consume_dir / f".{job_id}.pdf.tmp"
    final_pdf = cfg.consume_dir / f"{job_id}.pdf"
    try:
        tmp_pdf.write_bytes(pdf_bytes)
        os.replace(tmp_pdf, final_pdf)
    except Exception:
        tmp_pdf.unlink(missing_ok=True)
        raise

    log.info(
        "Job %s -> %s (%d B, profiles=%s, gamma=%.2f)",
        job_id,
        final_pdf.name,
        len(pdf_bytes),
        used_profiles,
        opts.gamma,
    )
    return final_pdf


def create_app(cfg: Optional[SidecarConfig] = None) -> FastAPI:
    cfg = cfg or SidecarConfig.from_env()
    job_queue: asyncio.Queue[tuple[str, bytes, ScanMeta]] = asyncio.Queue()

    async def worker_loop():
        while True:
            job_id, raw_bytes, meta = await job_queue.get()
            try:
                await asyncio.to_thread(process_job_sync, job_id, raw_bytes, meta, cfg)
            except Exception as exc:
                log.exception("Job %s failed: %s", job_id, exc)
            finally:
                job_queue.task_done()

    @asynccontextmanager
    async def lifespan(app: FastAPI):
        task = asyncio.create_task(worker_loop())
        app.state.cfg = cfg
        app.state.queue = job_queue
        try:
            yield
        finally:
            task.cancel()
            try:
                await task
            except asyncio.CancelledError:
                pass

    app = FastAPI(title="Plustek D600 Sidecar", lifespan=lifespan, docs_url=None, redoc_url=None, openapi_url=None)

    def _authorized(request: Request) -> bool:
        if not cfg.auth_token:
            return True
        return hmac.compare_digest(request.headers.get(cfg.auth_header, ""), cfg.auth_token)

    @app.get("/health")
    async def health():
        return {"ok": True, "queued": job_queue.qsize()}

    @app.get("/upload")
    async def upload_probe(request: Request):
        if not _authorized(request):
            return Response(status_code=404)
        return {"ok": True, "queued": job_queue.qsize()}

    @app.post("/upload")
    async def upload(request: Request):
        if not _authorized(request):
            return Response(status_code=404)

        buf = bytearray()
        async for chunk in request.stream():
            if chunk:
                if len(buf) + len(chunk) > MAX_UPLOAD_BYTES:
                    raise HTTPException(status_code=413, detail="scan exceeds limit")
                buf.extend(chunk)

        if not buf:
            raise HTTPException(status_code=400, detail="empty scan body")

        ts = datetime.datetime.now().strftime("%Y%m%d_%H%M%S_%f")[:-3]
        mode_str = request.headers.get("X-D600-Mode-Id", "0").strip()
        mode_id = int(mode_str) if mode_str.isdigit() else 0
        dpi_str = request.headers.get("X-D600-DPI", "300").strip()
        dpi = int(dpi_str) if dpi_str.isdigit() else 300
        gamma_hdr = request.headers.get("X-D600-Gamma", "").strip()
        job_id = f"d600_{ts}_m{mode_id}_{uuid.uuid4().hex[:6]}"

        meta = ScanMeta.from_dict(
            {
                "mode_id": mode_id,
                "side": request.headers.get("X-D600-Side", "front"),
                "color": request.headers.get("X-D600-Color", "color"),
                "dpi": dpi,
                "profile": request.headers.get("X-Profile", cfg.default_profile),
                "gamma": gamma_hdr if gamma_hdr else cfg.default_gamma,
            }
        )
        await job_queue.put((job_id, bytes(buf), meta))
        log.info("Accepted %s (%d B, gamma=%.2f) -> queued", job_id, len(buf), meta.gamma)
        return {"ok": True, "job_id": job_id, "bytes": len(buf), "gamma": meta.gamma}

    return app


app = create_app()


if __name__ == "__main__":
    import uvicorn

    port = int(os.environ.get("D600_PORT", "8080"))
    uvicorn.run("sidecar.server:app", host="0.0.0.0", port=port, log_level="info")
