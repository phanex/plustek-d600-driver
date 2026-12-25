#!/usr/bin/env python3
"""FastAPI HTTP receiver and async PDF worker for Plustek D600 ESP32-S3."""

from __future__ import annotations

import asyncio
import datetime
import json
import logging
import os
import shutil
import sys
import time
import uuid
from contextlib import asynccontextmanager
from dataclasses import dataclass
from pathlib import Path
from typing import Optional

from fastapi import FastAPI, Header, HTTPException, Request

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from sidecar.bin2pdf import convert_bin_to_pdf  # noqa: E402
from sidecar.decoder import ScanMeta  # noqa: E402
from sidecar.pipeline import ProcessOptions  # noqa: E402

logging.basicConfig(level=logging.INFO, format="%(asctime)s [%(levelname)s] %(message)s")
log = logging.getLogger("d600_sidecar")


@dataclass
class SidecarConfig:
    consume_dir: Path
    data_dir: Path
    auth_header: str
    auth_token: str
    default_profile: str
    debug: bool
    raw_ttl_days: int

    @classmethod
    def from_env(cls) -> "SidecarConfig":
        return cls(
            consume_dir=Path(os.environ.get("D600_CONSUME_DIR", "/consume")),
            data_dir=Path(os.environ.get("D600_DATA_DIR", "/data")),
            auth_header=os.environ.get("D600_AUTH_HEADER", "Authorization").strip() or "Authorization",
            auth_token=os.environ.get("D600_AUTH_TOKEN", ""),
            default_profile=os.environ.get("D600_DEFAULT_PROFILE", "auto").strip() or "auto",
            debug=os.environ.get("D600_DEBUG", "false").lower() in ("1", "true", "yes", "on"),
            raw_ttl_days=max(0, int(os.environ.get("D600_RAW_TTL_DAYS", "14"))),
        )

    @property
    def raw_dir(self) -> Path:
        return self.data_dir / "raw"

    @property
    def debug_dir(self) -> Path:
        return self.data_dir / "debug"


def purge_expired_raw(cfg: SidecarConfig, now_ts: Optional[float] = None) -> int:
    """Delete raw/debug files older than raw_ttl_days (when > 0). Returns deleted count."""
    if cfg.raw_ttl_days <= 0:
        return 0
    now = now_ts if now_ts is not None else time.time()
    cutoff = now - (cfg.raw_ttl_days * 86400.0)
    removed = 0

    for base in (cfg.raw_dir, cfg.debug_dir):
        if not base.exists():
            continue
        for item in base.iterdir():
            try:
                if item.stat().st_mtime < cutoff:
                    if item.is_dir():
                        shutil.rmtree(item)
                    else:
                        item.unlink()
                    removed += 1
            except OSError as exc:
                log.warning("Failed to purge %s: %s", item, exc)
    return removed


def process_job_sync(job_id: str, bin_path: Path, meta_path: Path, cfg: SidecarConfig) -> Path:
    """Decode .bin, run post-processing, and atomically move PDF into consume_dir."""
    meta = ScanMeta.from_json_file(meta_path)
    opts = ProcessOptions(profile=meta.profile or cfg.default_profile)
    dbg = (cfg.debug_dir / job_id) if cfg.debug else None

    raw_bytes = bin_path.read_bytes()
    pdf_bytes, used_profiles = convert_bin_to_pdf(raw_bytes, meta, opts, debug_dir=dbg)

    cfg.consume_dir.mkdir(parents=True, exist_ok=True)
    tmp_pdf = cfg.consume_dir / f".{job_id}.pdf.tmp"
    final_pdf = cfg.consume_dir / f"{job_id}.pdf"
    tmp_pdf.write_bytes(pdf_bytes)
    os.replace(tmp_pdf, final_pdf)

    log.info("Job %s -> %s (%d B, profiles=%s)", job_id, final_pdf, len(pdf_bytes), used_profiles)

    if cfg.raw_ttl_days == 0 and not cfg.debug:
        bin_path.unlink(missing_ok=True)
        meta_path.unlink(missing_ok=True)
    return final_pdf


def find_unfinished_jobs(cfg: SidecarConfig) -> list[tuple[str, Path, Path]]:
    """Raw scans on disk whose PDF never reached consume (restart/crash recovery)."""
    jobs = []
    if not cfg.raw_dir.exists():
        return jobs
    for bin_path in sorted(cfg.raw_dir.glob("*.bin")):
        job_id = bin_path.stem
        meta_path = cfg.raw_dir / f"{job_id}.meta.json"
        if meta_path.exists() and not (cfg.consume_dir / f"{job_id}.pdf").exists():
            jobs.append((job_id, bin_path, meta_path))
    return jobs


def create_app(cfg: Optional[SidecarConfig] = None) -> FastAPI:
    cfg = cfg or SidecarConfig.from_env()
    job_queue: asyncio.Queue[tuple[str, Path, Path]] = asyncio.Queue()

    async def worker_loop():
        while True:
            job_id, bin_path, meta_path = await job_queue.get()
            try:
                await asyncio.to_thread(process_job_sync, job_id, bin_path, meta_path, cfg)
                await asyncio.to_thread(purge_expired_raw, cfg)
            except Exception as exc:
                log.exception("Job %s failed: %s", job_id, exc)
            finally:
                job_queue.task_done()

    @asynccontextmanager
    async def lifespan(app: FastAPI):
        cfg.consume_dir.mkdir(parents=True, exist_ok=True)
        cfg.raw_dir.mkdir(parents=True, exist_ok=True)
        if cfg.debug:
            cfg.debug_dir.mkdir(parents=True, exist_ok=True)
        purge_expired_raw(cfg)
        task = asyncio.create_task(worker_loop())
        for job in find_unfinished_jobs(cfg):
            log.info("Recovering unfinished job %s", job[0])
            await job_queue.put(job)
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

    app = FastAPI(title="Plustek D600 Sidecar", lifespan=lifespan)

    @app.get("/")
    @app.get("/health")
    @app.get("/upload")
    async def health():
        return {
            "ok": True,
            "queued": job_queue.qsize(),
            "debug": cfg.debug,
            "raw_ttl_days": cfg.raw_ttl_days,
        }

    async def _ingest_scan(request: Request):
        if cfg.auth_token:
            got = request.headers.get(cfg.auth_header, "")
            if got != cfg.auth_token:
                raise HTTPException(status_code=401, detail="unauthorized")

        ts = datetime.datetime.now().strftime("%Y%m%d_%H%M%S_%f")[:-3]
        mode_id = request.headers.get("X-D600-Mode-Id", "0").strip()
        job_id = f"d600_{ts}_m{mode_id}_{uuid.uuid4().hex[:6]}"

        cfg.raw_dir.mkdir(parents=True, exist_ok=True)
        bin_path = cfg.raw_dir / f"{job_id}.bin"
        meta_path = cfg.raw_dir / f"{job_id}.meta.json"

        total_bytes = 0
        with open(bin_path, "wb") as f:
            async for chunk in request.stream():
                if chunk:
                    f.write(chunk)
                    total_bytes += len(chunk)

        if total_bytes == 0:
            bin_path.unlink(missing_ok=True)
            raise HTTPException(status_code=400, detail="empty scan body")

        meta_dict = {
            "job_id": job_id,
            "mode_id": int(mode_id) if mode_id.isdigit() else 0,
            "side": request.headers.get("X-D600-Side", "front"),
            "color": request.headers.get("X-D600-Color", "color"),
            "dpi": int(request.headers.get("X-D600-DPI", "300"))
            if request.headers.get("X-D600-DPI", "300").isdigit()
            else 300,
            "profile": request.headers.get("X-Profile", cfg.default_profile),
            "bytes": total_bytes,
        }
        meta_path.write_text(json.dumps(meta_dict, indent=2), encoding="utf-8")

        await job_queue.put((job_id, bin_path, meta_path))
        log.info("Accepted %s (%d B) -> queued", job_id, total_bytes)
        return {"ok": True, "job_id": job_id, "bytes": total_bytes}

    @app.post("/")
    @app.post("/upload")
    async def upload(request: Request):
        return await _ingest_scan(request)

    return app


app = create_app()


if __name__ == "__main__":
    import uvicorn

    port = int(os.environ.get("D600_PORT", "8080"))
    uvicorn.run("sidecar.server:app", host="0.0.0.0", port=port, log_level="info")
