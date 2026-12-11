"""Commercial-grade document & photo post-processing pipeline for Plustek D600."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Dict, Optional, Tuple

import cv2
import numpy as np


@dataclass
class ProcessOptions:
    profile: str = "auto"      # auto | docG | docC | photo
    raw: bool = False          # Skip tonal/color enhancement
    crop: bool = True
    deskew: bool = True
    max_skew_deg: float = 8.0


def _to_gray(img: np.ndarray) -> np.ndarray:
    if img.ndim == 2:
        return img
    return cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)


def auto_crop(img: np.ndarray, black_thresh: int = 36, pad: int = 4) -> np.ndarray:
    """Crop dark scanner transport margins around the scanned sheet or card."""
    h, w = img.shape[:2]
    gray = _to_gray(img)

    # Require >=15% of row/col to be bright paper so tilted/torn corner slivers don't leave black borders
    row_hits = (gray > black_thresh).mean(axis=1) > 0.15
    col_hits = (gray > black_thresh).mean(axis=0) > 0.15
    ys = np.where(row_hits)[0]
    xs = np.where(col_hits)[0]
    if len(ys) == 0 or len(xs) == 0:
        return img

    y0 = max(0, int(ys[0]) - pad)
    y1 = min(h, int(ys[-1]) + 1 + pad)
    x0 = max(0, int(xs[0]) - pad)
    x1 = min(w, int(xs[-1]) + 1 + pad)
    if (y1 - y0) < 32 or (x1 - x0) < 32:
        return img
    return img[y0:y1, x0:x1].copy()


def _estimate_skew_angle(img: np.ndarray, max_angle: float) -> float:
    gray = _to_gray(img)
    h, w = gray.shape

    # 1. Try rectangular document/card boundary first (strong contrast against dark transport)
    _, fg = cv2.threshold(gray, 28, 255, cv2.THRESH_BINARY)
    contours, _ = cv2.findContours(fg, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    if contours:
        largest = max(contours, key=cv2.contourArea)
        area = cv2.contourArea(largest)
        if area > (h * w * 0.15) and area < (h * w * 0.92):
            rect = cv2.minAreaRect(largest)
            angle = rect[-1]
            if angle < -45.0:
                angle = 90.0 + angle
            elif angle > 45.0:
                angle = angle - 90.0
            if 0.15 <= abs(angle) <= max_angle:
                return float(angle)

    # 2. Fallback: text-line orientation via horizontal morphology
    blur = cv2.GaussianBlur(gray, (5, 5), 0)
    _, inv = cv2.threshold(blur, 0, 255, cv2.THRESH_BINARY_INV | cv2.THRESH_OTSU)
    kx = max(15, w // 45)
    kernel = cv2.getStructuringElement(cv2.MORPH_RECT, (kx, 1))
    dilated = cv2.dilate(inv, kernel, iterations=1)
    t_contours, _ = cv2.findContours(dilated, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)

    angles = []
    for c in t_contours:
        area = cv2.contourArea(c)
        if area < 120:
            continue
        rect = cv2.minAreaRect(c)
        rw, rh = rect[1]
        if rw < 10 or rh < 2:
            continue
        if max(rw, rh) / max(min(rw, rh), 1.0) < 2.2:
            continue
        angle = rect[-1]
        if angle < -45.0:
            angle = 90.0 + angle
        elif angle > 45.0:
            angle = angle - 90.0
        if abs(angle) <= max_angle:
            angles.append(angle)

    if len(angles) >= 3:
        med = float(np.median(angles))
        if abs(med) >= 0.15:
            return med
    return 0.0


def deskew(img: np.ndarray, max_angle: float = 8.0, border_black: bool = False) -> Tuple[np.ndarray, float]:
    """Rotate image to correct feed skew; returns (deskewed_img, angle_deg)."""
    angle = _estimate_skew_angle(img, max_angle=max_angle)
    if abs(angle) < 0.15:
        return img, 0.0

    h, w = img.shape[:2]
    center = (w / 2.0, h / 2.0)
    mat = cv2.getRotationMatrix2D(center, angle, 1.0)
    if border_black:
        border_val = 0 if img.ndim == 2 else (0, 0, 0)
    else:
        border_val = 255 if img.ndim == 2 else (255, 255, 255)
    rotated = cv2.warpAffine(
        img, mat, (w, h),
        flags=cv2.INTER_CUBIC,
        borderMode=cv2.BORDER_CONSTANT,
        borderValue=border_val,
    )
    return rotated, angle


def resolve_profile(img: np.ndarray, requested: str, hw_color: str) -> str:
    """Resolve 'auto' into docG, docC, or photo."""
    if requested in ("docG", "docC", "photo"):
        return requested
    if hw_color == "gray" or img.ndim == 2:
        return "docG"

    # Histogram check on lightness: documents have a dominant bright paper peak
    lab = cv2.cvtColor(img, cv2.COLOR_BGR2LAB)
    l_chan = lab[:, :, 0]
    hist = cv2.calcHist([l_chan], [0], None, [256], [0, 256]).flatten()
    peak = int(np.argmax(hist))
    lo = max(0, peak - 24)
    hi = min(256, peak + 25)
    paper_ratio = float(hist[lo:hi].sum() / max(hist.sum(), 1.0))
    if peak >= 145 and paper_ratio >= 0.58:
        return "docC"
    return "photo"


def _best_doc_channel(img: np.ndarray) -> np.ndarray:
    """Pick the highest-contrast grayscale projection (handles colored receipt paper)."""
    if img.ndim == 2:
        return img
    l_chan = cv2.cvtColor(img, cv2.COLOR_BGR2LAB)[:, :, 0]
    candidates = [l_chan, img[:, :, 0], img[:, :, 1], img[:, :, 2]]
    best = l_chan
    best_score = -1.0
    for ch in candidates:
        p10, p95 = np.percentile(ch, [10, 95])
        score = float(p95 - p10)
        if score > best_score:
            best_score = score
            best = ch
    return best


def _background_divide(gray: np.ndarray, dpi: int) -> np.ndarray:
    """Estimate uneven paper illumination via downsampled blur + closing and divide it out."""
    h, w = gray.shape[:2]
    # Downsample 8x so large kernel covers >250px stamps/logos without shrinking text contrast
    sw, sh = max(16, w // 8), max(16, h // 8)
    small = cv2.resize(gray, (sw, sh), interpolation=cv2.INTER_AREA)
    se = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (9, 9))
    closed = cv2.morphologyEx(small, cv2.MORPH_CLOSE, se)
    k = 21 if dpi >= 600 else 15
    k = min(k, (min(sw, sh) // 2) | 1)
    k = max(k, 5)
    bg_small = cv2.GaussianBlur(closed, (k, k), 0)
    bg = cv2.resize(bg_small, (w, h), interpolation=cv2.INTER_LINEAR)
    bg = np.maximum(bg, 16)
    return cv2.divide(gray, bg, scale=255)


def enhance_doc_gray(img: np.ndarray, dpi: int) -> np.ndarray:
    """docG: Paper whitening + crisp text contrast."""
    gray = _best_doc_channel(img)
    norm = _background_divide(gray, dpi=dpi)

    black_pt = float(np.clip(np.percentile(norm, 1.5), 0.0, 70.0))
    white_pt = float(np.clip(np.percentile(norm, 90.0), 210.0, 255.0))
    span = max(white_pt - black_pt, 32.0)

    stretched = np.clip((norm.astype(np.float32) - black_pt) / span, 0.0, 1.0)
    # Mild gamma < 1 slightly darkens thin thermal receipt ink while keeping 255 pure white
    stretched = np.power(stretched, 1.12)
    out = (stretched * 255.0).astype(np.uint8)
    # Clamp near-white paper grain to pure 255 for clean look and much smaller Flate PDFs
    out[out >= 238] = 255
    return out


def enhance_doc_color(img: np.ndarray, dpi: int) -> np.ndarray:
    """docC: Whiten paper background while preserving colored stamps, pens, and logos."""
    if img.ndim == 2:
        return enhance_doc_gray(img, dpi=dpi)

    lab = cv2.cvtColor(img, cv2.COLOR_BGR2LAB)
    l_ch, a_ch, b_ch = cv2.split(lab)

    l_norm = _background_divide(l_ch, dpi=dpi)
    black_pt = float(np.clip(np.percentile(l_norm, 1.5), 0.0, 65.0))
    white_pt = float(np.clip(np.percentile(l_norm, 90.0), 212.0, 255.0))
    span = max(white_pt - black_pt, 32.0)
    l_out = np.clip((l_norm.astype(np.float32) - black_pt) / span, 0.0, 1.0)
    l_out = (np.power(l_out, 1.08) * 255.0).astype(np.uint8)

    # Preserve original lightness on saturated stamps/ink so colored elements don't wash out
    chroma_dist = np.hypot(a_ch.astype(np.float32) - 128.0, b_ch.astype(np.float32) - 128.0)
    color_weight = np.clip((chroma_dist - 12.0) / 18.0, 0.0, 1.0)
    l_final = np.clip(l_out.astype(np.float32) * (1.0 - color_weight) + l_ch.astype(np.float32) * color_weight, 0.0, 255.0).astype(np.uint8)

    # Gently neutralize paper tint on near-white pixels while boosting ink saturation
    paper_mask = (l_final > 235) & (chroma_dist < 14.0)
    a_f = 128.0 + (a_ch.astype(np.float32) - 128.0) * 1.12
    b_f = 128.0 + (b_ch.astype(np.float32) - 128.0) * 1.12
    a_out = np.where(paper_mask, 128.0, np.clip(a_f, 0.0, 255.0)).astype(np.uint8)
    b_out = np.where(paper_mask, 128.0, np.clip(b_f, 0.0, 255.0)).astype(np.uint8)

    merged = cv2.merge([l_final, a_out, b_out])
    return cv2.cvtColor(merged, cv2.COLOR_LAB2BGR)


def enhance_photo(img: np.ndarray, is_rear: bool = False) -> np.ndarray:
    """photo: Calibrated CIS tone + bounded white-balance + mild LAB CLAHE (no whitening)."""
    if img.ndim == 2:
        return img

    arr = img.astype(np.float32) / 255.0
    # Calibrated black/white levels for D600 CIS
    black_pt = 0.02
    white_pt = 0.96
    gamma = 1.16 if not is_rear else 1.20
    arr = np.clip((arr - black_pt) / (white_pt - black_pt), 0.0, 1.0)
    arr = np.power(arr, 1.0 / gamma)
    bgr = (arr * 255.0).astype(np.uint8)

    # Bounded white-balance (max +/-10% per channel so saturated cards don't shift)
    ch_means = bgr.reshape(-1, 3).mean(axis=0)
    avg_mean = float(ch_means.mean())
    if avg_mean > 15.0:
        gains = np.clip(avg_mean / np.maximum(ch_means, 1.0), 0.90, 1.10)
        bgr = np.clip(bgr.astype(np.float32) * gains, 0.0, 255.0).astype(np.uint8)

    # Mild CLAHE on L only for crisp micro-text on ID cards/licenses
    lab = cv2.cvtColor(bgr, cv2.COLOR_BGR2LAB)
    l_ch, a_ch, b_ch = cv2.split(lab)
    clahe = cv2.createCLAHE(clipLimit=1.4, tileGridSize=(8, 8))
    l_eq = clahe.apply(l_ch)
    return cv2.cvtColor(cv2.merge([l_eq, a_ch, b_ch]), cv2.COLOR_LAB2BGR)


def process_page(
    img: np.ndarray,
    hw_color: str,
    dpi: int,
    is_rear: bool,
    opts: ProcessOptions,
) -> Tuple[np.ndarray, str, Dict[str, np.ndarray]]:
    """Run geometry + tonal pipeline on one decoded page. Returns (final_img, used_profile, debug_stages)."""
    stages: Dict[str, np.ndarray] = {"01_raw": img}
    cur = img

    if opts.deskew:
        cur, _ = deskew(cur, max_angle=opts.max_skew_deg, border_black=opts.crop)
        stages["02_deskewed"] = cur

    if opts.crop:
        cur = auto_crop(cur)
        stages["03_cropped"] = cur

    used_profile = resolve_profile(cur, opts.profile, hw_color=hw_color)
    if not opts.raw:
        if used_profile == "docG":
            cur = enhance_doc_gray(cur, dpi=dpi)
        elif used_profile == "docC":
            cur = enhance_doc_color(cur, dpi=dpi)
        elif used_profile == "photo":
            cur = enhance_photo(cur, is_rear=is_rear)
        stages["04_enhanced"] = cur

    return cur, used_profile, stages
