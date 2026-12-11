"""Integration tests for FastAPI sidecar receiver, async worker, TTL purge, and reprocess."""

from __future__ import annotations

import os
import sys
import time
from pathlib import Path

from fastapi.testclient import TestClient

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from driver import d600_image  # noqa: E402
from sidecar.reprocess import reprocess_directory  # noqa: E402
from sidecar.server import SidecarConfig, create_app, purge_expired_raw  # noqa: E402


def _make_gray_bin(blocks: int = 4) -> bytes:
    blk = bytearray(d600_image.BLOCK_SIZE_GRAY_SIMPLEX)
    blk[: 8 * d600_image.LINE_SIZE_GRAY_SIMPLEX] = b"\xd8" * (8 * d600_image.LINE_SIZE_GRAY_SIMPLEX)
    return bytes(blk) * blocks


def test_upload_auth_and_async_pdf_generation(tmp_path: Path):
    cfg = SidecarConfig(
        consume_dir=tmp_path / "consume",
        data_dir=tmp_path / "data",
        auth_header="Authorization",
        auth_token="Bearer secret-token",
        default_profile="auto",
        debug=True,
        raw_ttl_days=14,
    )
    app = create_app(cfg)
    raw = _make_gray_bin()

    with TestClient(app) as client:
        assert client.get("/health").status_code == 200

        r_unauth = client.post("/upload", content=raw)
        assert r_unauth.status_code == 401

        r_ok = client.post(
            "/upload",
            content=raw,
            headers={
                "Authorization": "Bearer secret-token",
                "X-D600-Mode-Id": "3",
                "X-D600-Side": "front",
                "X-D600-Color": "gray",
                "X-D600-DPI": "300",
            },
        )
        assert r_ok.status_code == 200
        job_id = r_ok.json()["job_id"]

        # Wait briefly for async worker
        pdf_path = cfg.consume_dir / f"{job_id}.pdf"
        for _ in range(40):
            if pdf_path.exists():
                break
            time.sleep(0.05)

        assert pdf_path.exists()
        assert pdf_path.read_bytes().startswith(b"%PDF-")
        assert (cfg.raw_dir / f"{job_id}.bin").exists()
        assert (cfg.raw_dir / f"{job_id}.meta.json").exists()
        assert (cfg.debug_dir / job_id / "front_01_raw.png").exists()

    # Reprocess archived .bin with explicit profile
    reproc = reprocess_directory(cfg.raw_dir, tmp_path / "reproc", profile="docG")
    assert len(reproc) == 1
    assert reproc[0].read_bytes().startswith(b"%PDF-")


def test_purge_expired_raw_respects_ttl(tmp_path: Path):
    cfg = SidecarConfig(
        consume_dir=tmp_path / "consume",
        data_dir=tmp_path / "data",
        auth_header="Authorization",
        auth_token="",
        default_profile="auto",
        debug=True,
        raw_ttl_days=7,
    )
    cfg.raw_dir.mkdir(parents=True, exist_ok=True)
    old_file = cfg.raw_dir / "old.bin"
    new_file = cfg.raw_dir / "new.bin"
    old_file.write_bytes(b"123")
    new_file.write_bytes(b"456")

    now = time.time()
    os.utime(old_file, (now - 8 * 86400, now - 8 * 86400))
    os.utime(new_file, (now - 1 * 86400, now - 1 * 86400))

    removed = purge_expired_raw(cfg, now_ts=now)
    assert removed == 1
    assert not old_file.exists()
    assert new_file.exists()
