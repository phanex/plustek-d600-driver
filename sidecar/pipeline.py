"""Commercial-grade document & photo post-processing pipeline for Plustek D600."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Dict, Tuple

import cv2
import numpy as np


@dataclass
class ProcessOptions:
    profile: str = "auto"      # auto | docG | docC | photo
    raw: bool = False          # Skip tonal/color enhancement
    crop: bool = True
    deskew: bool = True
    max_skew_deg: float = 10.0
    gamma: float = 1.0         # Photoshop-style midtone for docG/docC (1.0 = linear, >1 lighter)


def _to_gray(img: np.ndarray) -> np.ndarray:
    if img.ndim == 2:
        return img
    return cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)


def auto_crop(img: np.ndarray, black_thresh: int = 56, trim: int = 2) -> np.ndarray:
    """3-pass auto-crop matching live-verified D600 Web UI (handles dark transport & tilted corners)."""
    h, w = img.shape[:2]
    gray = _to_gray(img)
    bright = gray > black_thresh

    # Pass 1: coarse vertical band where >=12% of row is paper
    row_frac = bright.mean(axis=1)
    ys = np.where(row_frac >= 0.12)[0]
    if len(ys) < 32:
        return img
    top, bot = int(ys[0]), int(ys[-1])

    # Pass 2: horizontal bounds requiring >=55% bright pixels inside vertical band
    col_frac = bright[top : bot + 1, :].mean(axis=0)
    xs = np.where(col_frac >= 0.55)[0]
    if len(xs) < 32:
        return img
    left, right = int(xs[0]), int(xs[-1])

    # Pass 3: tighten top/bottom using >=55% bright pixels inside horizontal bounds
    row_frac2 = bright[top : bot + 1, left : right + 1].mean(axis=1)
    ys2 = np.where(row_frac2 >= 0.55)[0]
    if len(ys2) >= 32:
        bot = top + int(ys2[-1])
        top = top + int(ys2[0])

    # Trim slight edge anti-aliasing border inward
    top = min(bot, top + trim)
    bot = max(top, bot - trim)
    left = min(right, left + trim)
    right = max(left, right - trim)
    if (bot - top) < 32 or (right - left) < 32:
        return img
    return img[top : bot + 1, left : right + 1].copy()


def _edge_fit_skew_angle(gray: np.ndarray, max_angle: float, thr: int = 36) -> float | None:
    """Estimate paper skew via Theil-Sen median slope of left/right paper edges against black transport."""
    h, w = gray.shape
    bright = gray > thr
    ys = np.where(bright.mean(axis=1) >= 0.15)[0]
    if len(ys) < 64:
        return None
    y_top, y_bot = int(ys[0]), int(ys[-1])
    span = y_bot - y_top
    if span < 64:
        return None

    y0 = int(y_top + span * 0.10)
    y1 = int(y_top + span * 0.90)
    step = max(1, (y1 - y0) // 140)
    sample_ys = np.arange(y0, y1 + 1, step)

    # Require 3 consecutive bright pixels from each side to reject dust specks
    left_pts = []
    right_pts = []
    for y in sample_ys:
        row = bright[y]
        run3 = row[:-2] & row[1:-1] & row[2:]
        hits = np.where(run3)[0]
        if len(hits) == 0:
            continue
        lx = int(hits[0])
        rx = int(hits[-1]) + 2
        if rx <= lx + 40:
            continue
        if 4 < lx < w * 0.85:
            left_pts.append((float(y), float(lx)))
        if w * 0.15 < rx < w - 5:
            right_pts.append((float(y), float(rx)))

    def edge_angles(pts: list[tuple[float, float]]) -> list[float]:
        if len(pts) < 12:
            return []
        stride = max(1, len(pts) // 60)
        sp = np.asarray(pts[::stride], dtype=np.float32)
        ys_s, xs_s = sp[:, 0], sp[:, 1]
        dy = ys_s[None, :] - ys_s[:, None]
        dx = xs_s[None, :] - xs_s[:, None]
        mask = dy >= (span * 0.18)
        if not np.any(mask):
            return []
        angs = np.degrees(np.arctan2(dx[mask], dy[mask]))
        angs = angs[np.abs(angs) <= max_angle]
        return angs.tolist()

    cand = []
    for pts in (left_pts, right_pts):
        angs = edge_angles(pts)
        if len(angs) >= 20:
            cand.append(float(np.median(angs)))
    if not cand:
        return None
    final_deg = float(np.median(cand))
    return final_deg if abs(final_deg) >= 0.15 else 0.0


def _estimate_skew_angle(img: np.ndarray, max_angle: float) -> float:
    gray = _to_gray(img)
    edge_deg = _edge_fit_skew_angle(gray, max_angle=max_angle)
    if edge_deg is not None:
        return edge_deg

    # Fallback: text-line orientation via horizontal morphology
    h, w = gray.shape
    blur = cv2.GaussianBlur(gray, (5, 5), 0)
    _, inv = cv2.threshold(blur, 0, 255, cv2.THRESH_BINARY_INV | cv2.THRESH_OTSU)
    kx = max(15, w // 45)
    kernel = cv2.getStructuringElement(cv2.MORPH_RECT, (kx, 1))
    dilated = cv2.dilate(inv, kernel, iterations=1)
    t_contours, _ = cv2.findContours(dilated, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)

    angles = []
    for c in t_contours:
        if cv2.contourArea(c) < 120:
            continue
        rect = cv2.minAreaRect(c)
        rw, rh = rect[1]
        if rw < 10 or rh < 2 or max(rw, rh) / max(min(rw, rh), 1.0) < 2.2:
            continue
        angle = rect[-1]
        if angle < -45.0:
            angle = 90.0 + angle
        elif angle > 45.0:
            angle = angle - 90.0
        if abs(angle) <= max_angle:
            # minAreaRect returns CCW-negative convention matching our edge slope sign negation
            angles.append(-float(angle))

    if len(angles) >= 3:
        med = float(np.median(angles))
        if abs(med) >= 0.15:
            return med
    return 0.0


def deskew(img: np.ndarray, max_angle: float = 10.0, border_black: bool = False) -> Tuple[np.ndarray, float]:
    """Rotate image to correct feed skew; expands canvas so tilted corners are never clipped."""
    edge_slope_deg = _estimate_skew_angle(img, max_angle=max_angle)
    if abs(edge_slope_deg) < 0.15:
        return img, 0.0

    # Positive dx/dy (tilted `\`) needs negative OpenCV angle (CCW in y-down image coords) to straighten
    rot_deg = -edge_slope_deg
    h, w = img.shape[:2]
    center = (w / 2.0, h / 2.0)
    mat = cv2.getRotationMatrix2D(center, rot_deg, 1.0)
    cos_a = abs(mat[0, 0])
    sin_a = abs(mat[0, 1])
    new_w = int(np.ceil(w * cos_a + h * sin_a))
    new_h = int(np.ceil(w * sin_a + h * cos_a))
    mat[0, 2] += (new_w - w) * 0.5
    mat[1, 2] += (new_h - h) * 0.5

    border_val = (0 if img.ndim == 2 else (0, 0, 0)) if border_black else (255 if img.ndim == 2 else (255, 255, 255))
    rotated = cv2.warpAffine(
        img,
        mat,
        (new_w, new_h),
        flags=cv2.INTER_CUBIC,
        borderMode=cv2.BORDER_CONSTANT,
        borderValue=border_val,
    )
    return rotated, edge_slope_deg


def resolve_profile(img: np.ndarray, requested: str, hw_color: str) -> str:
    """Resolve 'auto' into docG, docC, or photo."""
    if requested in ("docG", "docC", "photo"):
        return requested
    if hw_color == "gray" or img.ndim == 2:
        return "docG"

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
    best = l_chan
    best_score = -1.0
    for ch in (l_chan, img[:, :, 0], img[:, :, 1], img[:, :, 2]):
        p10, p95 = np.percentile(ch, [10, 95])
        score = float(p95 - p10)
        if score > best_score:
            best_score = score
            best = ch
    return best


def _background_divide(gray: np.ndarray, dpi: int) -> np.ndarray:
    """Estimate uneven paper illumination via downsampled closing + blur and divide it out."""
    h, w = gray.shape[:2]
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


def _adaptive_levels_pts(gray: np.ndarray) -> Tuple[int, int]:
    """Histogram peak/valley levels (proven on D600 receipts where 90%+ of pixels are paper)."""
    h, w = gray.shape[:2]
    mx, my = int(w * 0.02), int(h * 0.02)
    roi = gray[my : h - my if my > 0 else h, mx : w - mx if mx > 0 else w]
    if roi.size == 0:
        roi = gray

    hist = np.bincount(roi.ravel(), minlength=256).astype(np.float32)
    sm = np.convolve(hist, np.ones(5, dtype=np.float32) / 5.0, mode="same")

    # Dominant bright paper peak (>= 120)
    paper_region = sm[120:255]
    paper_peak = 120 + int(np.argmax(paper_region))
    paper_cnt = float(paper_region[paper_peak - 120])

    # Left shoulder of paper peak (35% of peak height), blended with peak so faint paper cleans cleanly
    wp_floor = max(120, paper_peak - 35)
    wp = paper_peak
    for i in range(paper_peak, wp_floor - 1, -1):
        wp = i
        if sm[i] <= paper_cnt * 0.35:
            break
    wp = int(round(wp * 0.4 + paper_peak * 0.6))

    # Ink peak (10..min(165, paper_peak-45)) catches even very faded thermal ink after bg division
    ink_hi = min(165, max(20, paper_peak - 45))
    ink_region = sm[10 : ink_hi + 1]
    ink_cnt = float(ink_region.max()) if ink_region.size else 0.0
    total_px = float(roi.size)
    bp = 8
    if ink_cnt > total_px * 0.0005:
        ink_peak = 10 + int(np.argmax(ink_region))
        # Walk left from ink peak to its foot (25% of peak height) so faint ink lands near black
        # while anti-aliased strokes remain smooth grayscale (not 1-bit binarized)
        bp = ink_peak
        for i in range(ink_peak, -1, -1):
            bp = i
            if sm[i] <= ink_cnt * 0.25:
                break
        bp = min(bp, int(ink_peak * 0.90))
    bp = max(0, min(wp - 45, bp))
    return bp, max(bp + 45, wp)


def _apply_levels_lut(gray: np.ndarray, bp: int, wp: int, midtone: float = 1.0) -> np.ndarray:
    span = max(40.0, float(wp - bp))
    g = max(0.5, min(2.5, float(midtone)))
    x = np.clip((np.arange(256, dtype=np.float32) - bp) / span, 0.0, 1.0)
    # Photoshop Levels midtone: values > 1.0 lift midtones (exponent = 1 / midtone)
    x = np.power(x, 1.0 / g)
    lut = np.clip(np.round(x * 255.0), 0, 255).astype(np.uint8)
    return cv2.LUT(gray, lut)


def enhance_doc_gray(img: np.ndarray, dpi: int, midtone: float = 1.0) -> np.ndarray:
    """docG: illumination flattening + adaptive histogram levels + clean paper clamp (OCR-friendly)."""
    gray = _best_doc_channel(img)
    norm = _background_divide(gray, dpi=dpi)
    bp, wp = _adaptive_levels_pts(norm)
    out = _apply_levels_lut(norm, bp, wp, midtone=midtone)
    out[out >= 238] = 255
    return out


def enhance_doc_color(img: np.ndarray, dpi: int, midtone: float = 1.0) -> np.ndarray:
    """docC: whiten paper background while preserving colored stamps, pens, and logos."""
    if img.ndim == 2:
        return enhance_doc_gray(img, dpi=dpi, midtone=midtone)

    lab = cv2.cvtColor(img, cv2.COLOR_BGR2LAB)
    l_ch, a_ch, b_ch = cv2.split(lab)

    l_norm = _background_divide(l_ch, dpi=dpi)
    bp, wp = _adaptive_levels_pts(l_norm)
    l_out = _apply_levels_lut(l_norm, bp, wp, midtone=midtone)

    # Protect saturated stamps/ink from paper whitening
    chroma_dist = np.hypot(a_ch.astype(np.float32) - 128.0, b_ch.astype(np.float32) - 128.0)
    color_weight = np.clip((chroma_dist - 12.0) / 18.0, 0.0, 1.0)
    l_final = np.clip(
        l_out.astype(np.float32) * (1.0 - color_weight) + l_ch.astype(np.float32) * color_weight,
        0,
        255,
    ).astype(np.uint8)

    paper_mask = (l_final > 235) & (chroma_dist < 14.0)
    a_f = 128.0 + (a_ch.astype(np.float32) - 128.0) * 1.10
    b_f = 128.0 + (b_ch.astype(np.float32) - 128.0) * 1.10
    a_out = np.where(paper_mask, 128.0, np.clip(a_f, 0.0, 255.0)).astype(np.uint8)
    b_out = np.where(paper_mask, 128.0, np.clip(b_f, 0.0, 255.0)).astype(np.uint8)
    return cv2.cvtColor(cv2.merge([l_final, a_out, b_out]), cv2.COLOR_LAB2BGR)


def enhance_photo(img: np.ndarray, is_rear: bool = False) -> np.ndarray:
    """photo: gentle D600 CIS gamma + bounded white-balance + mild LAB CLAHE (no whitening)."""
    if img.ndim == 2:
        return img

    arr = img.astype(np.float32) / 255.0
    gamma = 1.16 if not is_rear else 1.20
    arr = np.clip((arr - 0.02) / 0.94, 0.0, 1.0)
    arr = np.power(arr, 1.0 / gamma)
    bgr = (arr * 255.0).astype(np.uint8)

    ch_means = bgr.reshape(-1, 3).mean(axis=0)
    avg_mean = float(ch_means.mean())
    if avg_mean > 15.0:
        gains = np.clip(avg_mean / np.maximum(ch_means, 1.0), 0.92, 1.08)
        bgr = np.clip(bgr.astype(np.float32) * gains, 0, 255).astype(np.uint8)

    lab = cv2.cvtColor(bgr, cv2.COLOR_BGR2LAB)
    l_ch, a_ch, b_ch = cv2.split(lab)
    l_eq = cv2.createCLAHE(clipLimit=1.3, tileGridSize=(8, 8)).apply(l_ch)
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
            cur = enhance_doc_gray(cur, dpi=dpi, midtone=opts.gamma)
        elif used_profile == "docC":
            cur = enhance_doc_color(cur, dpi=dpi, midtone=opts.gamma)
        elif used_profile == "photo":
            cur = enhance_photo(cur, is_rear=is_rear)
        stages["04_enhanced"] = cur

    return cur, used_profile, stages
