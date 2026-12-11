"""Optimal PDF assembly (Flate for docG, JPEG 4:4:4 for docC/photo) with exact DPI."""

from __future__ import annotations

import io
from typing import Iterable, Tuple

import img2pdf
import numpy as np
from PIL import Image


def encode_page_bytes(img: np.ndarray, profile: str) -> bytes:
    """Encode an OpenCV image into an optimal PDF-ready image stream."""
    if img.ndim == 2:
        pil_img = Image.fromarray(img, mode="L")
        buf = io.BytesIO()
        pil_img.save(buf, format="PNG", optimize=True)
        return buf.getvalue()

    # BGR -> RGB
    pil_img = Image.fromarray(img[:, :, ::-1], mode="RGB")
    buf = io.BytesIO()
    if profile == "docC":
        pil_img.save(buf, format="JPEG", quality=88, subsampling=0, optimize=True)
    elif profile == "photo":
        pil_img.save(buf, format="JPEG", quality=90, subsampling=0, optimize=True)
    else:
        pil_img.save(buf, format="PNG", optimize=True)
    return buf.getvalue()


def build_pdf(pages: Iterable[Tuple[np.ndarray, str, int]]) -> bytes:
    """Assemble (image, profile, dpi) pages into a multi-page PDF with exact physical dimensions."""
    encoded_streams = []
    dpi_val = 300
    for img, profile, dpi in pages:
        dpi_val = dpi
        encoded_streams.append(encode_page_bytes(img, profile=profile))

    if not encoded_streams:
        raise ValueError("No pages to pack into PDF")

    layout_fun = img2pdf.get_fixed_dpi_layout_fun((dpi_val, dpi_val))
    return img2pdf.convert(encoded_streams, layout_fun=layout_fun)
