#!/usr/bin/env python3
"""
Plustek MobileOffice D600 (GL843) Live Full Scan Test
Replays exact pre-scan register sequence & motor binaries from USB capture,
conducts a full paper scan, reads bulk scan data from EP 0x81, and saves PNG image.

Usage:
  python host_test/test_full_scan.py --output scanned_receipt.png
"""

import os
import sys
import time
import argparse
import usb.core
import usb.util
import libusb_package
from PIL import Image

VID = 0x07B3
PID = 0x0C27

BMREQ_OUT = 0x40
BMREQ_IN  = 0xC0

# Exact setup register blocks extracted from USB capture
REGBLOCK_1 = bytes.fromhex("02383d003e003f01380539781c001004118012041380140315e001a2042205080618080009000a080b2a0c000d01160417011800192a1a001b001d121e101f01")
REGBLOCK_2 = bytes.fromhex("20c821052220232024052500260427c82e802f8030003149325333b934043500363b37c65202530454065508560a5700580a5a005e015f0567bf68bf69056a05")
REGBLOCK_3 = bytes.fromhex("6b326c906d406eff6fc070027104720073097400750176c77700780079007a007b007c007d977e007f3080ff870094009d209f02a204a7ffab00acffad00a608")
REGBLOCK_4 = bytes.fromhex("1c00380539781004118012041380140315e0342530003189320533612c022d5804221e1021ff24ff02186a7f3d003e003f9c")

# Standard scan control commands
CMD_BITE       = bytes.fromhex("0100000040020000")  # FEED 576
CMD_START_SCAN = bytes.fromhex("01000000083b0000")  # FEED 15112
CMD_READ_DATA  = bytes.fromhex("0000820040740000")  # READ 29760
CMD_EJECT      = bytes.fromhex("0100000040020000")  # EJECT 512

class Scanner:
    def __init__(self):
        backend = libusb_package.get_libusb1_backend()
        self.dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
        if self.dev is None:
            raise RuntimeError("Scanner D600 not found!")
        try:
            self.dev.set_configuration()
        except Exception:
            pass
        try:
            usb.util.claim_interface(self.dev, 0)
        except Exception:
            pass

    def write_reg(self, addr):
        return self.dev.ctrl_transfer(BMREQ_OUT, 12, 0x0083, 0, bytes([addr]))

    def read_reg(self):
        res = self.dev.ctrl_transfer(BMREQ_IN, 12, 0x0084, 0, 1)
        return res[0] if res else None

    def read_ext(self, bank):
        res = self.dev.ctrl_transfer(BMREQ_IN, 12, 0x008E, bank, 1)
        return res[0] if res else None

    def poll_status(self, addr=0x41, bank=0x32):
        self.write_reg(addr)
        self.read_ext(bank)
        return self.read_reg()

    def scan_cmd(self, cmd_bytes):
        return self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0082, 0, cmd_bytes)

    def write_regblock(self, reg_pairs):
        return self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, reg_pairs)

    def bulk_write(self, ep, data, timeout=3000):
        return self.dev.write(ep, data, timeout)

    def bulk_read(self, ep, size, timeout=3000):
        return self.dev.read(ep, size, timeout)

def do_scan(output_path="scanned_receipt.png"):
    print("[+] Connecting to scanner D600...")
    sc = Scanner()
    
    stat = sc.poll_status(0x41, 0x32)
    print(f"  Device Status: 0x{stat:02X} ({'Paper present' if stat != 0xC8 else 'No paper'})")

    print("[+] Step 1: Executing paper bite sequence (FEED 576 + EP 0x02 payload)...")
    sc.scan_cmd(CMD_BITE)
    with open("host_test/motor_bite_512.bin", "rb") as f:
        bite_payload = f.read()
    sc.bulk_write(0x02, bite_payload, timeout=3000)
    sc.bulk_write(0x02, b"", timeout=1000)
    time.sleep(0.5)

    print("[+] Step 2: Writing prescan register configuration blocks...")
    sc.write_regblock(REGBLOCK_1)
    sc.write_regblock(REGBLOCK_2)
    sc.write_regblock(REGBLOCK_3)
    time.sleep(0.2)

    print("[+] Step 3: Paper positioning & setup payload (14848 + 512 bytes)...")
    sc.scan_cmd(CMD_START_SCAN)
    with open("host_test/setup_14848.bin", "rb") as f:
        setup_payload = f.read()
    sc.bulk_write(0x02, setup_payload, timeout=5000)
    sc.bulk_write(0x02, b"", timeout=1000)
    
    with open("host_test/setup_512.bin", "rb") as f:
        setup_512 = f.read()
    sc.bulk_write(0x02, setup_512, timeout=3000)
    sc.bulk_write(0x02, b"", timeout=1000)
    
    sc.write_regblock(REGBLOCK_4)
    time.sleep(0.5)

    print("[+] Step 4: Reading scan lines via Bulk EP 0x81...")
    raw_lines = []
    max_blocks = 404  # 404 scan lines in full capture

    for i in range(max_blocks):
        try:
            # 1. Send READ SCAN_CMD
            sc.scan_cmd(CMD_READ_DATA)
            sc.read_ext(0x32)

            # 2. Read 29696 bytes scan line data
            data = sc.bulk_read(0x81, 29696, timeout=3000)
            
            # 3. Read 64 bytes status block
            status_blk = sc.bulk_read(0x81, 64, timeout=1000)

            raw_lines.append(bytes(data))
            if (i + 1) % 50 == 0 or i == max_blocks - 1:
                print(f"  Captured line block {i+1}/{max_blocks} ({len(data)} bytes)...")
        except Exception as e:
            print(f"  [!] Scan loop finished at line {i+1}: {e}")
            break

    print("[+] Step 5: Ejecting paper...")
    try:
        sc.scan_cmd(CMD_EJECT)
        sc.bulk_write(0x02, bite_payload, timeout=3000)
        sc.bulk_write(0x02, b"", timeout=1000)
    except Exception as e:
        print(f"  [!] Eject info: {e}")

    total_bytes = sum(len(b) for b in raw_lines)
    print(f"[+] Scan complete! Captured {len(raw_lines)} line blocks ({total_bytes} bytes).")

    if raw_lines:
        raw_dump_path = "host_test/scan_raw_dump.bin"
        with open(raw_dump_path, "wb") as f:
            for b in raw_lines:
                f.write(b)
        print(f"  Raw image data saved to: {raw_dump_path}")

        # Render image
        try:
            full_raw = b"".join(raw_lines)
            width = 5104
            height = len(raw_lines)
            if len(full_raw) >= width * height:
                # If grayscale / 8-bit per pixel
                img = Image.frombytes("L", (width, height), full_raw[:width * height])
                img.save(output_path)
                print(f"[+] Saved scanned image to: {output_path}")
        except Exception as e:
            print(f"[!] Note on PNG encoding: {e}")

def main():
    parser = argparse.ArgumentParser(description="Plustek D600 Full Scan Verification Tool")
    parser.add_argument("--output", default="scanned_receipt.png", help="Output PNG image filepath")
    args = parser.parse_args()
    do_scan(args.output)

if __name__ == "__main__":
    main()
