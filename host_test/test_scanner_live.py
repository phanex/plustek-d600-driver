#!/usr/bin/env python3
"""
Plustek MobileOffice D600 (GL843) Live Hardware Verification Tool
Tests communication with the physical scanner attached to Windows via USB.

Usage:
  python host_test/test_scanner_live.py --info
  python host_test/test_scanner_live.py --poll
  python host_test/test_scanner_live.py --scan
"""

import sys
import time
import argparse
import usb.core
import usb.util
import libusb_package

# Scanner USB Identification
VID = 0x07B3
PID = 0x0C27

# GL843 Vendor Control Requests
BMREQ_OUT = 0x40  # Host to Device
BMREQ_IN  = 0xC0  # Device to Host

def find_scanner():
    """Find Plustek D600 device via libusb backend."""
    print(f"Searching for Plustek D600 (VID=0x{VID:04X}, PID=0x{PID:04X})...")
    
    # Try finding device using libusb-package backend
    for dev in libusb_package.find(find_all=True):
        if dev.idVendor == VID and dev.idProduct == PID:
            return dev
            
    # Fallback to default backend
    dev = usb.core.find(idVendor=VID, idProduct=PID)
    return dev

def main():
    parser = argparse.ArgumentParser(description="Plustek D600 Live Scanner Verification Tool")
    parser.add_argument("--info", action="store_true", help="Print scanner USB descriptors and exit")
    parser.add_argument("--poll", action="store_true", help="Poll document sensor state")
    parser.add_argument("--scan", action="store_true", help="Run full scan and save image")
    args = parser.parse_args()

    dev = find_scanner()
    if dev is None:
        print("[!] Scanner NOT found. Ensure the scanner is plugged in and powered on.")
        sys.exit(1)

    print(f"[+] Scanner found! Device address: {dev.address}")
    
    if args.info or len(sys.argv) == 1:
        print("\n--- USB Device Info ---")
        print(f"  VID:PID      : 0x{dev.idVendor:04X}:0x{dev.idProduct:04X}")
        print(f"  Bus          : {dev.bus}")
        print(f"  Address      : {dev.address}")
        try:
            print(f"  Manufacturer : {usb.util.get_string(dev, dev.iManufacturer)}")
            print(f"  Product      : {usb.util.get_string(dev, dev.iProduct)}")
        except Exception as e:
            print(f"  [!] Could not read string descriptors ({e})")
            print("  [!] Reason: Windows usbscan.sys driver is currently controlling the device.")
            print("  [!] To allow direct Python USB access, replace driver with WinUSB using Zadig.")
        
        for cfg in dev:
            print(f"  Configuration: {cfg.bConfigurationValue}")
            for intf in cfg:
                print(f"    Interface  : {intf.bInterfaceNumber}, AltSetting: {intf.bAlternateSetting}")
                for ep in intf:
                    print(f"      Endpoint : 0x{ep.bEndpointAddress:02X} (Type: {ep.bmAttributes & 0x03})")
        return

if __name__ == "__main__":
    main()
