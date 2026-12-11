#!/usr/bin/env python3
"""Reprocess archived raw .bin scans in /data/raw with updated bin2pdf settings."""

from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
if REPO_ROOT not in sys.path:
    sys.path.insert(0, REPO_ROOT)

from sidecar.bin2pdf import convert_bin_to_pdf  # noqa: E402
from sidecar.decoder import ScanMeta  # noqa: E402
from sidecar.pipeline import ProcessOptions  # noqa: E402


def reprocess_directory(
    raw_dir: Path,
    out_dir: Path,
    profile: str | None = None,
    raw: bool = False,
    debug_root: Path | None = None,
) -> list[Path]:
    """Re-run bin2pdf on every .bin file in raw_dir that has a matching .meta.json (or default meta)."""
    out_dir.mkdir(parents=True, exist_ok=True)
    produced: list[Path] = []

    for bin_path in sorted(raw_dir.glob("*.bin")):
        meta_path = bin_path.with_suffix(".meta.json")
        meta = ScanMeta.from_json_file(meta_path) if meta_path.exists() else ScanMeta()
        if profile is not None:
            meta.profile = profile

        opts = ProcessOptions(profile=meta.profile, raw=raw)
        dbg = (debug_root / bin_path.stem) if debug_root else None
        pdf_bytes, profs = convert_bin_to_pdf(bin_path.read_bytes(), meta, opts, debug_dir=dbg)

        pdf_path = out_dir / f"{bin_path.stem}.pdf"
        pdf_path.write_bytes(pdf_bytes)
        produced.append(pdf_path)
        print(f"[+] Reprocessed {bin_path.name} -> {pdf_path} ({len(pdf_bytes)} B, profiles={profs})")
    return produced


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Reprocess archived D600 .bin files")
    parser.add_argument("--raw-dir", default="out/data/raw", help="Directory with *.bin + *.meta.json")
    parser.add_argument("--out-dir", default="out/reprocessed", help="Output directory for PDFs")
    parser.add_argument("--profile", choices=["auto", "docG", "docC", "photo"], default=None)
    parser.add_argument("--raw", action="store_true", help="Disable tonal enhancement")
    parser.add_argument("--debug-dir", default=None, help="Optional directory for intermediate PNGs")
    args = parser.parse_args(argv)

    reprocess_directory(
        raw_dir=Path(args.raw_dir),
        out_dir=Path(args.out_dir),
        profile=args.profile,
        raw=args.raw,
        debug_root=Path(args.debug_dir) if args.debug_dir else None,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
