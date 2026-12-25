"""Unit tests for D600 sidecar decoder, geometry, profiles, and PDF packing."""

from __future__ import annotations

import os
import sys
from pathlib import Path

import cv2
import numpy as np

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from driver import d600_image  # noqa: E402
from sidecar.bin2pdf import convert_bin_to_pdf  # noqa: E402
from sidecar.decoder import ScanMeta  # noqa: E402
from sidecar.pipeline import (  # noqa: E402
    ProcessOptions,
    auto_crop,
    deskew,
    enhance_doc_color,
    enhance_doc_gray,
    enhance_photo,
    resolve_profile,
)


def test_auto_crop_removes_black_transport_borders():
    canvas = np.zeros((600, 800, 3), dtype=np.uint8)
    canvas[100:500, 150:650] = (230, 230, 230)
    cropped = auto_crop(canvas, trim=2)
    h, w = cropped.shape[:2]
    assert 394 <= h <= 400
    assert 494 <= w <= 500


def test_deskew_straightens_tilted_card():
    for tilt in (4.0, -4.0):
        canvas = np.zeros((500, 700, 3), dtype=np.uint8)
        rect = ((350, 250), (360, 220), tilt)
        box = np.int32(cv2.boxPoints(rect))
        cv2.fillPoly(canvas, [box], (240, 240, 240))
        fixed, angle = deskew(canvas, max_angle=10.0, border_black=True)
        assert abs(angle) > 2.5, f"tilt={tilt}, detected={angle}"
        cropped = auto_crop(fixed)
        # Straightened rectangle should closely match 360x220 (+/- small margin)
        h, w = cropped.shape[:2]
        assert 205 <= h <= 235 and 345 <= w <= 375, f"tilt={tilt}, angle={angle}, cropped={(h, w)}"


def test_docG_faint_long_receipt_adaptive_levels():
    # 95% bright gray-yellowed thermal paper with thin faint dark ink
    img = np.full((1800, 600), 192, dtype=np.uint8)
    for y in range(120, 1680, 110):
        cv2.putText(img, "SUMME 12,34 EUR", (60, y), cv2.FONT_HERSHEY_SIMPLEX, 0.9, 68, 2)
    out = enhance_doc_gray(img, dpi=300)
    assert out.ndim == 2
    assert float(np.median(out)) == 255.0
    assert int(out.min()) < 40


def test_docG_whitens_uneven_and_red_receipt():
    # Red thermal paper (BGR: B=70, G=70, R=210) with dark black text
    receipt = np.full((400, 400, 3), (70, 70, 210), dtype=np.uint8)
    # Add uneven gradient
    grad = np.linspace(0.75, 1.0, 400, dtype=np.float32)[None, :, None]
    receipt = np.clip(receipt.astype(np.float32) * grad, 0, 255).astype(np.uint8)
    cv2.putText(receipt, "TK MAXX 19.99", (40, 200), cv2.FONT_HERSHEY_SIMPLEX, 1.0, (15, 15, 15), 2)

    out = enhance_doc_gray(receipt, dpi=300)
    assert out.ndim == 2
    assert float(np.median(out)) >= 245.0
    assert int(out.min()) < 80


def test_docC_whitens_paper_and_keeps_color_stamp():
    page = np.full((400, 400, 3), (205, 220, 225), dtype=np.uint8)  # Slightly warm/gray paper
    cv2.circle(page, (200, 200), 40, (200, 40, 30), -1)  # Blue stamp (BGR)
    out = enhance_doc_color(page, dpi=300)
    # Paper background whitened
    assert float(np.median(out[:, :, 0])) >= 240.0
    # Blue stamp remains clearly blue (B > R + 60)
    center = out[200, 200]
    assert int(center[0]) > int(center[2]) + 60


def test_photo_preserves_saturated_card_background():
    card = np.full((300, 480, 3), (180, 110, 40), dtype=np.uint8)  # Rich blue/teal ID card
    cv2.rectangle(card, (30, 40), (130, 180), (140, 160, 210), -1)  # Portrait patch
    out = enhance_photo(card, is_rear=False)
    # Must NOT whiten the blue card background
    assert float(out[:, :, 0].mean()) < 220.0
    assert float(out[:, :, 2].mean()) < 140.0


def test_resolve_profile_auto():
    doc = np.full((200, 200, 3), (225, 225, 225), dtype=np.uint8)
    cv2.putText(doc, "INVOICE", (20, 100), cv2.FONT_HERSHEY_SIMPLEX, 1.0, (20, 20, 20), 2)
    assert resolve_profile(doc, "auto", "color") == "docC"
    assert resolve_profile(doc, "auto", "gray") == "docG"

    # Multi-tone photo
    photo = np.zeros((200, 200, 3), dtype=np.uint8)
    for x in range(200):
        photo[:, x] = (x, (x * 2) % 255, 255 - x)
    assert resolve_profile(photo, "auto", "color") == "photo"


def test_bin2pdf_simplex_gray_and_duplex_color(tmp_path: Path):
    # Synthetic 4-block Simplex 300 Grayscale (4 * 9920 B)
    gray_blk = bytearray(d600_image.BLOCK_SIZE_GRAY_SIMPLEX)
    gray_blk[: 8 * d600_image.LINE_SIZE_GRAY_SIMPLEX] = b"\xdc" * (8 * d600_image.LINE_SIZE_GRAY_SIMPLEX)
    raw_gray = bytes(gray_blk) * 4

    pdf_gray, profs_gray = convert_bin_to_pdf(
        raw_gray,
        ScanMeta(mode_id=3, side="front", color="gray", dpi=300, profile="auto"),
        ProcessOptions(profile="auto", crop=False, deskew=False),
    )
    assert profs_gray == ["docG"]
    assert pdf_gray.startswith(b"%PDF-")

    # Synthetic 4-block Duplex 300 Color (4 * 59520 B)
    dup_blk = bytearray(d600_image.BLOCK_SIZE_DUPLEX)
    dup_blk[: 8 * d600_image.LINE_SIZE_DUPLEX] = b"\xb4" * (8 * d600_image.LINE_SIZE_DUPLEX)
    raw_dup = bytes(dup_blk) * 4

    dbg = tmp_path / "dbg"
    pdf_dup, profs_dup = convert_bin_to_pdf(
        raw_dup,
        ScanMeta(mode_id=1, side="duplex", color="color", dpi=300, profile="photo"),
        ProcessOptions(profile="photo", crop=False, deskew=False),
        debug_dir=dbg,
    )
    assert profs_dup == ["photo", "photo"]
    assert pdf_dup.startswith(b"%PDF-")
    assert (dbg / "front_01_raw.png").exists()
    assert (dbg / "rear_04_enhanced.png").exists()
