#!/usr/bin/env python3
"""
Decodes scan_raw_dump.bin into PNG images using various color mode formats.
"""

import sys
from PIL import Image

RAW_PATH = "host_test/scan_raw_dump.bin"

def decode():
    if not os.path.exists(RAW_PATH):
        print(f"File {RAW_PATH} not found.")
        return

    with open(RAW_PATH, "rb") as f:
        data = f.read()

    line_bytes = 29696
    num_lines = len(data) // line_bytes
    print(f"Total lines: {num_lines}, Bytes per line: {line_bytes}")

    # Test Format 1: Grayscale (width = 5104 px, 8-bit)
    width = 5104
    # Frame size per line: 5104 * 3 channels = 15312, or 29696 bytes/line
    # 29696 / 3 = 9898 px per line? Or 5104 px * RGB (3 bytes) = 15312 bytes + padding?
    
    # Try 8-bit Grayscale taking first width bytes per line
    g_bytes = bytearray()
    for i in range(num_lines):
        line = data[i * line_bytes : (i + 1) * line_bytes]
        g_bytes.extend(line[:width])
    
    img_g = Image.frombytes("L", (width, num_lines), bytes(g_bytes))
    img_g.save("scanned_gray_5104.png")
    print("[+] Saved scanned_gray_5104.png")

    # Try RGB (5104 px * 3 channels = 15312 bytes per line)
    rgb_bytes = bytearray()
    for i in range(num_lines):
        line = data[i * line_bytes : (i + 1) * line_bytes]
        if len(line) >= 15312:
            rgb_bytes.extend(line[:15312])
    
    if len(rgb_bytes) >= width * num_lines * 3:
        img_rgb = Image.frombytes("RGB", (width, num_lines), bytes(rgb_bytes[:width * num_lines * 3]))
        img_rgb.save("scanned_rgb_5104.png")
        print("[+] Saved scanned_rgb_5104.png")

if __name__ == "__main__":
    import os
    decode()
