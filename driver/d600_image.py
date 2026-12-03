#!/usr/bin/env python3
"""
Plustek MobileOffice D600 Image Decoder & Post-Processor.

Protocol Specification:
- Simplex 300 DPI Color:     29,760 B/block (29,696 B pixels + 64 B status), 8 lines/block x 3,720 B/line (1,240 px RGB).
- Duplex 300 DPI Color:      59,520 B/block (59,392 B pixels + 128 B status), 8 lines/block x 7,440 B/line.
  Each 7,440-byte line splits into h0 (0..3720) and h1 (3720..7440) reshaped as (1240, 3):
    Front RGB = [h0[:,:,0], h1[:,:,1], h0[:,:,2]] (requires horizontal mirror)
    Rear  RGB = [h1[:,:,0], h0[:,:,1], h1[:,:,2]] (no horizontal mirror)
- Simplex 600 DPI Color:     59,520 B/block (59,392 B pixels + 128 B status), 8 lines/block x 7,440 B/line (2,480 px RGB).
- Simplex 300 DPI Grayscale:  9,920 B/block (9,728 B pixels + 192 B status), 8 lines/block x 1,240 B/line (1,240 px L).
- Duplex 300 DPI Grayscale:  19,840 B/block (19,456 B pixels + 384 B status), 8 lines/block x 2,480 B/line (1,240 B Front + 1,240 B Rear).
"""

import argparse
import os
import sys
from PIL import Image, ImageOps

try:
    import numpy as np
    HAS_NUMPY = True
except ImportError:
    np = None
    HAS_NUMPY = False

LINE_SIZE_SIMPLEX = 3720
BLOCK_SIZE_SIMPLEX = 29760
LINE_SIZE_DUPLEX = 7440
BLOCK_SIZE_DUPLEX = 59520
LINE_SIZE_600 = 7440
BLOCK_SIZE_600 = 59520
LINE_SIZE_GRAY_SIMPLEX = 1240
BLOCK_SIZE_GRAY_SIMPLEX = 9920
LINE_SIZE_GRAY_DUPLEX = 2480
BLOCK_SIZE_GRAY_DUPLEX = 19840
LINES_PER_BLOCK = 8
PIXEL_WIDTH = 1240
PIXEL_WIDTH_600 = 2480

def _build_levels_gamma_lut(gamma, white_point, black_point):
    span = max(white_point - black_point, 1e-3)
    inv_gamma = 1.0 / gamma
    lut = []
    for v in range(256):
        x = min(1.0, max(0.0, ((v / 255.0) - black_point) / span))
        x = x ** inv_gamma
        lut.append(int(round(min(1.0, max(0.0, x)) * 255.0)))
    return lut


def postprocess_image(img, is_rear=False, gamma=1.22, white_point=0.96, black_point=0.02):
    """Apply calibrated white/black levels and gamma correction."""
    if HAS_NUMPY:
        arr = np.asarray(img, dtype=np.float32) / 255.0
        span = max(white_point - black_point, 1e-3)
        arr = np.clip((arr - black_point) / span, 0.0, 1.0)
        arr = arr ** (1.0 / gamma)
        out = (np.clip(arr, 0.0, 1.0) * 255.0).astype(np.uint8)
        return Image.fromarray(out, mode=img.mode)

    lut = _build_levels_gamma_lut(gamma, white_point, black_point)
    return img.point(lut if img.mode == "L" else lut * 3)


def autocrop_black_margins(img, thresh=28, pad=4):
    """Crop dark scanner roller background around the scanned sheet/card."""
    w, h = img.size
    if HAS_NUMPY:
        arr = np.array(img)
        gray = arr.mean(axis=2) if arr.ndim == 3 else arr
        # Ignore isolated hot pixels by requiring >2% of row/col to exceed threshold
        row_mask = (gray > thresh).mean(axis=1) > 0.02
        col_mask = (gray > thresh).mean(axis=0) > 0.02
        ys = np.where(row_mask)[0]
        xs = np.where(col_mask)[0]
        if len(ys) == 0 or len(xs) == 0:
            return img
        y0 = max(0, int(ys[0]) - pad)
        y1 = min(h, int(ys[-1]) + 1 + pad)
        x0 = max(0, int(xs[0]) - pad)
        x1 = min(w, int(xs[-1]) + 1 + pad)
        return img.crop((x0, y0, x1, y1))

    gray_img = img.convert("L") if img.mode != "L" else img
    raw = gray_img.tobytes()
    min_row_hits = int(w * 0.02)
    min_col_hits = int(h * 0.02)
    ys = [y for y in range(h) if sum(1 for b in raw[y * w:(y + 1) * w] if b > thresh) > min_row_hits]
    if not ys:
        return img
    xs = [x for x in range(w) if sum(1 for b in raw[x::w] if b > thresh) > min_col_hits]
    if not xs:
        return img
    return img.crop((
        max(0, xs[0] - pad),
        max(0, ys[0] - pad),
        min(w, xs[-1] + 1 + pad),
        min(h, ys[-1] + 1 + pad),
    ))


def to_bw(img, threshold=165):
    """Convert RGB/L image to crisp 1-bit B&W."""
    gray = img.convert("L")
    return gray.point(lambda p: 255 if p >= threshold else 0, mode="1")


def decode_simplex_image(raw_bytes, dpi600=False):
    """Decode raw Simplex 300/600 DPI Color USB stream into a PIL RGB Image."""
    blk_size = BLOCK_SIZE_600 if dpi600 else BLOCK_SIZE_SIMPLEX
    width = PIXEL_WIDTH_600 if dpi600 else PIXEL_WIDTH
    num_blocks = len(raw_bytes) // blk_size
    if num_blocks == 0:
        return None
    usable = raw_bytes[: num_blocks * blk_size]
    return Image.frombytes("RGB", (width, num_blocks * LINES_PER_BLOCK), usable)


def decode_duplex_images(raw_bytes, dpi600=False):
    """Decode raw Duplex Color USB stream (300 or 600 DPI) into (front_img, rear_img) PIL RGB Images."""
    px_w = PIXEL_WIDTH * 2 if dpi600 else PIXEL_WIDTH
    half_line = px_w * 3
    line_sz = px_w * 6
    blk_sz = line_sz * LINES_PER_BLOCK
    num_blocks = len(raw_bytes) // blk_sz
    if num_blocks == 0:
        return None, None
    total_lines = num_blocks * LINES_PER_BLOCK
    usable = raw_bytes[: num_blocks * blk_sz]
    if HAS_NUMPY:
        lines = np.frombuffer(usable, dtype=np.uint8).reshape((total_lines, line_sz))
        h0 = lines[:, :half_line].reshape((-1, px_w, 3))
        h1 = lines[:, half_line:].reshape((-1, px_w, 3))
        front = np.stack([h0[:, :, 0], h1[:, :, 1], h0[:, :, 2]], axis=-1)
        rear = np.stack([h1[:, :, 0], h0[:, :, 1], h1[:, :, 2]], axis=-1)
        return Image.fromarray(front, mode="RGB"), Image.fromarray(rear, mode="RGB")

    # Pure Python byte-slice fallback using memoryview slicing
    mv = memoryview(usable)
    px_count = total_lines * px_w
    front_buf = bytearray(px_count * 3)
    rear_buf = bytearray(px_count * 3)
    for line_idx in range(total_lines):
        base = line_idx * line_sz
        h0 = mv[base : base + half_line]
        h1 = mv[base + half_line : base + line_sz]
        dst = line_idx * half_line
        front_buf[dst + 0 : dst + half_line : 3] = h0[0::3]
        front_buf[dst + 1 : dst + half_line : 3] = h1[1::3]
        front_buf[dst + 2 : dst + half_line : 3] = h0[2::3]
        rear_buf[dst + 0 : dst + half_line : 3] = h1[0::3]
        rear_buf[dst + 1 : dst + half_line : 3] = h0[1::3]
        rear_buf[dst + 2 : dst + half_line : 3] = h1[2::3]
    return (
        Image.frombytes("RGB", (px_w, total_lines), bytes(front_buf)),
        Image.frombytes("RGB", (px_w, total_lines), bytes(rear_buf)),
    )


def decode_gray_simplex_image(raw_bytes):
    """Decode raw Simplex 300 DPI Grayscale USB stream into a PIL L Image."""
    num_blocks = len(raw_bytes) // BLOCK_SIZE_GRAY_SIMPLEX
    if num_blocks == 0:
        return None
    usable = raw_bytes[: num_blocks * BLOCK_SIZE_GRAY_SIMPLEX]
    return Image.frombytes("L", (PIXEL_WIDTH, num_blocks * LINES_PER_BLOCK), usable)


def decode_gray_duplex_images(raw_bytes, dpi600=False):
    """Decode raw Duplex Grayscale USB stream (300 or 600 DPI) into (front_img, rear_img) PIL L Images."""
    px_w = PIXEL_WIDTH * 2 if dpi600 else PIXEL_WIDTH
    line_sz = px_w * 2
    blk_sz = line_sz * LINES_PER_BLOCK
    num_blocks = len(raw_bytes) // blk_sz
    if num_blocks == 0:
        return None, None
    total_lines = num_blocks * LINES_PER_BLOCK
    usable = raw_bytes[: num_blocks * blk_sz]
    if HAS_NUMPY:
        lines = np.frombuffer(usable, dtype=np.uint8).reshape((total_lines, line_sz))
        front = np.ascontiguousarray(lines[:, :px_w])
        rear = np.ascontiguousarray(lines[:, px_w:])
        return Image.fromarray(front, mode="L"), Image.fromarray(rear, mode="L")

    mv = memoryview(usable)
    front_buf = bytearray(total_lines * px_w)
    rear_buf = bytearray(total_lines * px_w)
    for line_idx in range(total_lines):
        src = line_idx * line_sz
        dst = line_idx * px_w
        front_buf[dst : dst + px_w] = mv[src : src + px_w]
        rear_buf[dst : dst + px_w] = mv[src + px_w : src + line_sz]
    return (
        Image.frombytes("L", (px_w, total_lines), bytes(front_buf)),
        Image.frombytes("L", (px_w, total_lines), bytes(rear_buf)),
    )


def decode_raw_stream(raw_bytes):
    """Legacy helper: returns mirrored PIL RGB Image for Simplex 300 DPI Color."""
    img = decode_simplex_image(raw_bytes, dpi600=False)
    return ImageOps.mirror(img) if img is not None else None


def finalize_and_save(img, out_path, mirror=False, is_rear=False, enhance=True, crop=False, bw=False):
    if enhance:
        img = postprocess_image(img, is_rear=is_rear)
    if mirror:
        img = ImageOps.mirror(img)
    if crop:
        img = autocrop_black_margins(img)
    if bw:
        img = to_bw(img)
    img.save(out_path)
    print(f"[+] Successfully saved {out_path} ({img.size[0]}x{img.size[1]} {img.mode})")
    return img


def main():
    parser = argparse.ArgumentParser(description="Plustek D600 Raw USB Stream Decoder & Post-Processor")
    parser.add_argument("input", nargs="?", default="driver/standalone_raw.bin", help="Input raw .bin file")
    parser.add_argument("output", nargs="?", default="driver/standalone_full_scan.png", help="Output PNG path (or base path for --duplex)")
    parser.add_argument("--duplex", action="store_true", help="Decode Duplex 300 DPI (saves _front.png and _rear.png)")
    parser.add_argument("--600dpi", dest="dpi600", action="store_true", help="Decode Simplex 600 DPI Color (2480 px width)")
    parser.add_argument("--gray", action="store_true", help="Decode 8-bit Grayscale (Simplex or Duplex)")
    parser.add_argument("--raw", action="store_true", help="Disable gamma/levels/color-matrix post-processing")
    parser.add_argument("--crop", action="store_true", help="Auto-crop black scanner margins")
    parser.add_argument("--bw", action="store_true", help="Output 1-bit Black & White image")
    args = parser.parse_args()

    if not os.path.exists(args.input):
        print(f"Error: {args.input} not found.")
        sys.exit(1)

    with open(args.input, "rb") as f:
        data = f.read()

    enhance = not args.raw
    if args.duplex:
        if args.gray:
            front, rear = decode_gray_duplex_images(data, dpi600=args.dpi600)
        else:
            front, rear = decode_duplex_images(data, dpi600=args.dpi600)
        if front is None:
            print("Error: No complete duplex blocks found.")
            sys.exit(1)
        stem, ext = os.path.splitext(args.output)
        ext = ext or ".png"
        finalize_and_save(front, f"{stem}_front{ext}", mirror=True, is_rear=False, enhance=enhance, crop=args.crop, bw=args.bw)
        finalize_and_save(rear, f"{stem}_rear{ext}", mirror=False, is_rear=(not args.gray), enhance=enhance, crop=args.crop, bw=args.bw)
    else:
        if args.gray:
            img = decode_gray_simplex_image(data)
        else:
            img = decode_simplex_image(data, dpi600=args.dpi600)
        if img is None:
            print("Error: No complete blocks found.")
            sys.exit(1)
        finalize_and_save(img, args.output, mirror=True, is_rear=False, enhance=enhance, crop=args.crop, bw=args.bw)


if __name__ == "__main__":
    main()
