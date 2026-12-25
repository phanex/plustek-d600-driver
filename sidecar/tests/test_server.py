"""Integration tests for zero-retention FastAPI sidecar receiver."""

from __future__ import annotations

import os
import re
import sys
import time
import zlib
from pathlib import Path

import cv2
import numpy as np
from fastapi.testclient import TestClient

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from driver import d600_image  # noqa: E402
from sidecar.server import SidecarConfig, create_app  # noqa: E402


def _make_gray_receipt_bin(w: int = 1240, h: int = 1600, angle: float = 3.0) -> bytes:
    img = np.zeros((h, w), dtype=np.uint8)
    cv2.rectangle(img, (340, 140), (900, 1460), 215, -1)
    for y in range(260, 1340, 80):
        cv2.rectangle(img, (390, y), (850, y + 18), 45, -1)
    mat = cv2.getRotationMatrix2D((w / 2.0, h / 2.0), angle, 1.0)
    tilted = cv2.warpAffine(img, mat, (w, h), borderValue=0)
    # Mirror horizontally so decoder mirror restores orientation
    raw_lines = cv2.flip(tilted, 1)[: (h // 8) * 8]
    blk_payload = w * 8
    out = bytearray()
    for off in range(0, raw_lines.shape[0], 8):
        out.extend(raw_lines[off : off + 8].tobytes())
        out.extend(b"\x00" * (d600_image.BLOCK_SIZE_GRAY_SIMPLEX - blk_payload))
    return bytes(out)


def _pdf_mediaboxes(pdf: bytes) -> list[tuple[float, ...]]:
    return [tuple(float(x) for x in b.split()) for b in re.findall(rb"/MediaBox\s*\[([\d. ]+)\]", pdf)]


def test_upload_auth_empty_and_atomic_zero_retention(tmp_path: Path):
    cfg = SidecarConfig(
        consume_dir=tmp_path / "consume",
        auth_header="Authorization",
        auth_token="secret-token-hex",
        default_profile="auto",
    )
    app = create_app(cfg)
    raw = _make_gray_receipt_bin()

    with TestClient(app) as client:
        assert client.get("/health").status_code == 200
        assert client.get("/").status_code == 404
        assert client.get("/docs").status_code == 404
        assert client.get("/upload").status_code == 404
        assert client.post("/upload", content=raw).status_code == 404

        auth = {"Authorization": "secret-token-hex"}
        assert client.get("/upload", headers=auth).status_code == 200
        assert client.post("/upload", content=b"", headers=auth).status_code == 400

        r_ok = client.post(
            "/upload",
            content=raw,
            headers={
                **auth,
                "X-D600-Mode-Id": "3",
                "X-D600-Side": "front",
                "X-D600-Color": "gray",
                "X-D600-DPI": "300",
            },
        )
        assert r_ok.status_code == 200
        job_id = r_ok.json()["job_id"]

        pdf_path = cfg.consume_dir / f"{job_id}.pdf"
        for _ in range(100):
            if pdf_path.exists():
                break
            time.sleep(0.05)

        assert pdf_path.exists()
        pdf_bytes = pdf_path.read_bytes()
        assert pdf_bytes.startswith(b"%PDF-")

        # Cropped receipt width ~560 px @ 300 DPI = 134 pt (full frame would be 297.6 pt)
        boxes = _pdf_mediaboxes(pdf_bytes)
        assert len(boxes) == 1
        w_pt = boxes[0][2] - boxes[0][0]
        assert 115 < w_pt < 165, f"unexpected cropped width {w_pt} pt"

        # Zero leftover temp or raw files anywhere
        assert [p.name for p in cfg.consume_dir.iterdir()] == [f"{job_id}.pdf"]
        assert [p.name for p in tmp_path.iterdir()] == ["consume"]


def test_upload_deflate_compressed_stream(tmp_path: Path):
    cfg = SidecarConfig(
        consume_dir=tmp_path / "consume",
        auth_header="Authorization",
        auth_token="secret-token-hex",
        default_profile="auto",
    )
    app = create_app(cfg)
    raw = _make_gray_receipt_bin()
    comp = zlib.compress(raw, level=1)
    assert len(comp) < len(raw)

    with TestClient(app) as client:
        auth = {"Authorization": "secret-token-hex"}
        # Reject corrupt deflate
        r_bad = client.post("/upload", content=b"not-zlib", headers={**auth, "Content-Encoding": "deflate"})
        assert r_bad.status_code == 400
        # Reject unsupported encoding
        r_unsup = client.post("/upload", content=raw, headers={**auth, "Content-Encoding": "br"})
        assert r_unsup.status_code == 415
        # Valid deflate stream decodes byte-for-byte into cropped PDF
        r_ok = client.post(
            "/upload",
            content=comp,
            headers={
                **auth,
                "Content-Encoding": "deflate",
                "X-D600-Mode-Id": "3",
                "X-D600-Side": "front",
                "X-D600-Color": "gray",
                "X-D600-DPI": "300",
            },
        )
        assert r_ok.status_code == 200
        data = r_ok.json()
        assert data["bytes"] == len(raw)
        assert data["wire_bytes"] == len(comp)
        pdf_path = cfg.consume_dir / f"{data['job_id']}.pdf"
        for _ in range(100):
            if pdf_path.exists():
                break
            time.sleep(0.05)
        assert pdf_path.exists()
        assert pdf_path.read_bytes().startswith(b"%PDF-")
