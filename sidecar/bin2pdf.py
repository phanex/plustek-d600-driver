#!/usr/bin/env python3
"""bin2pdf — Convert raw Plustek D600 .bin scan streams into post-processed PDFs."""

from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path

import cv2

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from sidecar.decoder import ScanMeta, decode_raw_bin  # noqa: E402
from sidecar.pdf_pack import build_pdf  # noqa: E402
from sidecar.pipeline import ProcessOptions, process_page  # noqa: E402


def convert_bin_to_pdf(
    raw_bytes: bytes,
    meta: ScanMeta,
    opts: ProcessOptions,
    debug_dir: Path | None = None,
) -> tuple[bytes, list[str]]:
    """Decode, post-process, and pack a raw .bin stream into PDF bytes."""
    decoded = decode_raw_bin(raw_bytes, meta)
    packed_pages = []
    used_profiles: list[str] = []

    if debug_dir is not None:
        debug_dir.mkdir(parents=True, exist_ok=True)

    for page in decoded:
        final_img, used_profile, stages = process_page(
            page.image,
            hw_color=meta.color,
            dpi=page.dpi,
            is_rear=page.is_rear,
            opts=opts,
        )
        used_profiles.append(used_profile)
        packed_pages.append((final_img, used_profile, page.dpi))

        if debug_dir is not None:
            for stage_name, stage_img in stages.items():
                cv2.imwrite(str(debug_dir / f"{page.name}_{stage_name}.png"), stage_img)

    return build_pdf(packed_pages), used_profiles


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Convert Plustek D600 raw .bin stream to PDF")
    parser.add_argument("input", help="Input raw .bin file")
    parser.add_argument("output", help="Output .pdf file")
    parser.add_argument("--meta", help="Optional JSON metadata file (from sidecar)")
    parser.add_argument("--mode-id", type=int, default=None, help="GL843 mode ID (0..6)")
    parser.add_argument("--side", choices=["front", "back", "duplex"], default=None)
    parser.add_argument("--color", choices=["color", "gray"], default=None)
    parser.add_argument("--dpi", type=int, choices=[300, 600], default=None)
    parser.add_argument("--profile", choices=["auto", "docG", "docC", "photo"], default=None)
    parser.add_argument("--raw", action="store_true", help="Disable tonal/color enhancement")
    parser.add_argument("--no-crop", action="store_true", help="Disable auto-crop")
    parser.add_argument("--no-deskew", action="store_true", help="Disable auto-deskew")
    parser.add_argument("--debug-dir", help="Save intermediate pipeline PNGs to directory")
    args = parser.parse_args(argv)

    meta = ScanMeta.from_json_file(args.meta) if args.meta else ScanMeta()
    if args.mode_id is not None:
        meta = ScanMeta.from_dict({"mode_id": args.mode_id})
    if args.side is not None:
        meta.side = args.side
    if args.color is not None:
        meta.color = args.color
    if args.dpi is not None:
        meta.dpi = args.dpi
    if args.profile is not None:
        meta.profile = args.profile

    opts = ProcessOptions(
        profile=meta.profile,
        raw=args.raw,
        crop=not args.no_crop,
        deskew=not args.no_deskew,
    )

    raw_bytes = Path(args.input).read_bytes()
    debug_dir = Path(args.debug_dir) if args.debug_dir else None
    pdf_bytes, profiles = convert_bin_to_pdf(raw_bytes, meta, opts, debug_dir=debug_dir)

    out_path = Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(pdf_bytes)
    print(f"[+] {out_path} ({len(pdf_bytes)} B, profiles={profiles})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
