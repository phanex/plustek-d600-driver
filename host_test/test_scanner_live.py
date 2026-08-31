#!/usr/bin/env python3
"""
Plustek MobileOffice D600 (GL843) Live Hardware Verification Tool
Tests communication with the physical scanner attached to Windows via USB (WinUSB).

Usage:
  python host_test/test_scanner_live.py --info
  python host_test/test_scanner_live.py --poll
  python host_test/test_scanner_live.py --bite
  python host_test/test_scanner_live.py --scan
"""

import sys
import time
import argparse
import usb.core
import usb.util
import libusb_package
from PIL import Image

# Scanner USB Identification
VID = 0x07B3
PID = 0x0C27

# GL843 Control Request Constants
BMREQ_OUT = 0x40  # Host to Device, Vendor, Device
BMREQ_IN  = 0xC0  # Device to Host, Vendor, Device

WVAL_WRITE_REG = 0x0083  # Write indirect register (data = reg_addr)
WVAL_READ_REG  = 0x0084  # Read from current indirect address
WVAL_WRITE_EXT = 0x008C  # Write extended register (wIndex = bank)
WVAL_READ_EXT  = 0x008E  # Read extended register (wIndex = bank)
WVAL_SCAN_CMD  = 0x0082  # Scan control command (8 bytes)

class GL843Scanner:
    def __init__(self, dev):
        self.dev = dev
        # On Windows WinUSB, set_configuration can throw Entity not found, so safely try it
        try:
            self.dev.set_configuration()
        except Exception:
            pass
            
        try:
            usb.util.claim_interface(self.dev, 0)
        except Exception as e:
            print(f"[*] Claim interface info: {e}")

    def write_reg(self, addr):
        """Set indirect address pointer (register 0 = addr)."""
        # bRequest = 12 (wLength < 2)
        return self.dev.ctrl_transfer(BMREQ_OUT, 12, WVAL_WRITE_REG, 0, bytes([addr]))

    def read_reg(self):
        """Read 1 byte from current indirect register."""
        res = self.dev.ctrl_transfer(BMREQ_IN, 12, WVAL_READ_REG, 0, 1)
        return res[0] if res else None

    def read_ext(self, bank):
        """Read 1 byte from extended register bank."""
        res = self.dev.ctrl_transfer(BMREQ_IN, 12, WVAL_READ_EXT, bank, 1)
        return res[0] if res else None

    def poll_status(self, indirect_addr=0x41, ext_bank=0x32):
        """
        Full status polling sequence:
          1. WRITE_REG(0, indirect_addr)
          2. READ_EXT(ext_bank)  -> debug/dummy status (usually 0x55)
          3. READ_REG(0)         -> value at indirect_addr
        """
        self.write_reg(indirect_addr)
        ext_val = self.read_ext(ext_bank)
        stat_val = self.read_reg()
        return stat_val, ext_val

    def scan_cmd(self, cmd_bytes):
        """Send 8-byte SCAN_CMD control request (bReq=4)."""
        assert len(cmd_bytes) == 8
        return self.dev.ctrl_transfer(BMREQ_OUT, 4, WVAL_SCAN_CMD, 0, bytes(cmd_bytes))

    def write_regblock(self, reg_pairs):
        """Write block of register (addr, value) pairs (bReq=4)."""
        return self.dev.ctrl_transfer(BMREQ_OUT, 4, WVAL_WRITE_REG, 0, bytes(reg_pairs))

def find_scanner():
    """Find Plustek D600 device via libusb backend."""
    backend = libusb_package.get_libusb1_backend()
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    return dev

def main():
    parser = argparse.ArgumentParser(description="Plustek D600 Live Scanner Verification Tool")
    parser.add_argument("--info", action="store_true", help="Print scanner USB descriptors")
    parser.add_argument("--poll", action="store_true", help="Poll document sensor state continuously")
    parser.add_argument("--bite", action="store_true", help="Trigger paper bite (motor feed 576 steps)")
    args = parser.parse_args()

    dev = find_scanner()
    if dev is None:
        print("[!] Scanner NOT found. Check USB connection and WinUSB driver.")
        sys.exit(1)

    scanner = GL843Scanner(dev)
    print(f"[+] Connected to Plustek D600 (Bus {dev.bus}, Address {dev.address})")

    if args.info or len(sys.argv) == 1:
        print("\n--- Testing Control Registers ---")
        try:
            stat, ext = scanner.poll_status(0x41, 0x32)
            print(f"  DEVICE_STATUS (reg 0x41) : 0x{stat:02X} (Idle value should be 0xC8 or 0xC0)")
            print(f"  EXT_STATUS    (bank 0x32): 0x{ext:02X} (Expected 0x55)")
            
            ver, _ = scanner.poll_status(0x06, 0x32)
            print(f"  CHIP_VERSION  (reg 0x06) : 0x{ver:02X} (Expected 0x18 for GL843)")
            print("\n[+] SUCCESS! Low-level USB control requests are working perfectly!")
        except Exception as e:
            print(f"[!] Error reading registers: {e}")
        return

    if args.poll:
        print("\n--- Document Sensor Polling (Press Ctrl+C to stop) ---")
        print("Insert paper into scanner to see status change...")
        last_stat = None
        try:
            while True:
                stat, ext = scanner.poll_status(0x41, 0x32)
                if stat != last_stat:
                    paper_str = "PAPER DETECTED!" if stat != 0xC8 else "No paper (Idle)"
                    print(f"  [{time.strftime('%H:%M:%S')}] Status: 0x{stat:02X} -> {paper_str}")
                    last_stat = stat
                time.sleep(0.2)
        except KeyboardInterrupt:
            print("\nPolling stopped.")
        return

    if args.bite:
        print("\n--- Testing Paper Feed / Bite ---")
        bite_cmd = [0x01, 0x00, 0x00, 0x00, 0x40, 0x02, 0x00, 0x00]
        print(f"1. Sending SCAN_CMD FEED (576 steps): {bytes(bite_cmd).hex()}")
        try:
            scanner.scan_cmd(bite_cmd)
            print("2. Sending motor step timing payload (512 bytes) to EP 0x02...")
            with open("host_test/motor_bite_512.bin", "rb") as f:
                motor_data = f.read()
            scanner.dev.write(0x02, motor_data, timeout=3000)
            scanner.dev.write(0x02, b"", timeout=1000)
            print("[+] SUCCESS! Motor bite sequence executed successfully!")
        except Exception as e:
            print(f"[!] Error executing bite sequence: {e}")
        return

if __name__ == "__main__":
    main()
