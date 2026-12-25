"""Raw GL843 .bin stream decoder wrapper for the D600 sidecar."""

from __future__ import annotations

import json
import os
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import List

import numpy as np
from PIL import Image, ImageOps

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from driver import d600_image  # noqa: E402


MODE_DEFAULTS = {
    0: ("front", "color", 300, False),
    1: ("duplex", "color", 300, True),
    2: ("front", "color", 600, False),
    3: ("front", "gray", 300, False),
    4: ("duplex", "gray", 300, True),
    5: ("duplex", "color", 600, True),
    6: ("duplex", "gray", 600, True),
}


@dataclass
class ScanMeta:
    mode_id: int = 0
    side: str = "front"      # front | back | duplex
    color: str = "color"     # color | gray
    dpi: int = 300           # 300 | 600
    profile: str = "auto"    # auto | docG | docC | photo
    gamma: float = 1.0       # Photoshop-style midtone (0.5..2.5, 1.0 = linear)

    @classmethod
    def from_dict(cls, data: dict) -> "ScanMeta":
        mode_id = int(data.get("mode_id", data.get("X-D600-Mode-Id", 0)))
        def_side, def_color, def_dpi, _ = MODE_DEFAULTS.get(mode_id, ("front", "color", 300, False))
        side = str(data.get("side", data.get("X-D600-Side", def_side))).lower()
        color = str(data.get("color", data.get("X-D600-Color", def_color))).lower()
        if color not in ("color", "gray"):
            color = def_color
        dpi = int(data.get("dpi", data.get("X-D600-DPI", def_dpi)))
        dpi = 600 if dpi >= 600 else 300
        profile = str(data.get("profile", data.get("X-Profile", "auto"))).strip()
        if profile not in ("auto", "docG", "docC", "photo"):
            profile = "auto"
        raw_g = data.get("gamma", data.get("X-D600-Gamma", 1.0))
        try:
            gamma = max(0.5, min(2.5, float(raw_g)))
        except (TypeError, ValueError):
            gamma = 1.0
        return cls(mode_id=mode_id, side=side, color=color, dpi=dpi, profile=profile, gamma=gamma)

    @classmethod
    def from_json_file(cls, path: str | Path) -> "ScanMeta":
        with open(path, "r", encoding="utf-8") as f:
            return cls.from_dict(json.load(f))


@dataclass
class DecodedPage:
    name: str          # "front" or "rear"
    image: np.ndarray  # BGR uint8 (H, W, 3) or Gray uint8 (H, W)
    is_rear: bool
    dpi: int


def _pil_to_cv(img: Image.Image) -> np.ndarray:
    arr = np.asarray(img)
    if arr.ndim == 2:
        return arr
    # RGB -> BGR for OpenCV
    return arr[:, :, ::-1].copy()


def decode_raw_bin(raw_bytes: bytes, meta: ScanMeta) -> List[DecodedPage]:
    """Decode raw GL843 USB stream into oriented OpenCV arrays without tonal post-processing."""
    _, def_color, def_dpi, def_duplex = MODE_DEFAULTS.get(meta.mode_id, ("front", "color", 300, False))
    dpi600 = (meta.dpi >= 600) or (def_dpi >= 600)
    is_gray = (meta.mode_id in (3, 4, 6)) or (meta.color == "gray" and def_color == "gray")
    is_duplex = def_duplex or (meta.side in ("duplex", "back"))

    pages: List[DecodedPage] = []
    if is_duplex:
        if is_gray:
            front_pil, rear_pil = d600_image.decode_gray_duplex_images(raw_bytes, dpi600=dpi600)
        else:
            front_pil, rear_pil = d600_image.decode_duplex_images(raw_bytes, dpi600=dpi600)

        front_pil = ImageOps.mirror(front_pil)
        if meta.side != "back":
            pages.append(DecodedPage("front", _pil_to_cv(front_pil), is_rear=False, dpi=meta.dpi))
        if meta.side != "front":
            pages.append(DecodedPage("rear", _pil_to_cv(rear_pil), is_rear=True, dpi=meta.dpi))
    else:
        if is_gray:
            img_pil = d600_image.decode_gray_simplex_image(raw_bytes)
        else:
            img_pil = d600_image.decode_simplex_image(raw_bytes, dpi600=dpi600)
        img_pil = ImageOps.mirror(img_pil)
        pages.append(DecodedPage("front", _pil_to_cv(img_pil), is_rear=False, dpi=meta.dpi))

    return pages
