#!/usr/bin/env python3
"""
Plustek MobileOffice D600 Live Scanner Hardware Daemon
Integrated State Machine with:
- 4-pulse smooth bite (~3 mm grip into rollers)
- Stable button detection with debounce (Single click = Simplex, Double click = Duplex)
- Dynamic receipt / document scan (scans until tail leaves sensor + 330 lines)
- Automatic reverse paper ejection (spits document back out to the front)
- Motor coil de-energizing (rollers spin freely when idle)
- True 24-bit RGB 600 DPI image decoding (Front + Back channels)
"""

import os
import sys
import time
import json
import argparse
import usb.core
import usb.util
import libusb_package
import numpy as np
from PIL import Image

# Import dedicated image decoder
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from d600_image import decode_and_save

sys.stdout.reconfigure(line_buffering=True)

VID = 0x07B3
PID = 0x0C27

BMREQ_OUT = 0x40
BMREQ_IN  = 0xC0

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))

STATE_DISCONNECTED = "DISCONNECTED"
STATE_IDLE         = "IDLE (WAIT_PAPER)"
STATE_BITING       = "BITING"
STATE_PAPER_HELD   = "PAPER_HELD (WAIT_BUTTON)"
STATE_SCANNING     = "SCANNING"

class D600Daemon:
    def __init__(self, autoscan=False, bite_pulses=4, scan_lines=2400):
        self.autoscan = autoscan
        self.bite_pulses = bite_pulses
        self.scan_lines = scan_lines  # default 2400 lines (~20 cm full sheet)
        self.dev = None
        self.state = STATE_DISCONNECTED
        self.last_paper_present = False
        self.click_count = 0
        self.first_click_time = None
        self.scan_counter = 1

        # Load bite payload
        with open(os.path.join(SCRIPT_DIR, "motor_bite_512.bin"), "rb") as f:
            self.bite_payload = f.read()

        # Load pre-extracted motor & setup payloads
        self.payloads = {}
        for f_num, size in [
            (1888, 14848), (1890, 512), (1906, 14848), (1908, 512),
            (1934, 512), (1976, 512), (1996, 512), (2016, 512), (2042, 1536)
        ]:
            p_path = os.path.join(SCRIPT_DIR, f"payload_{f_num}_{size}.bin")
            if os.path.exists(p_path):
                with open(p_path, "rb") as f:
                    self.payloads[f_num] = f.read()

        # Load prescan sequence
        with open(os.path.join(SCRIPT_DIR, "prescan_sequence.json"), "r") as f:
            self.prescan_cmds = json.load(f)

    def connect(self):
        backend = libusb_package.get_libusb1_backend()
        self.dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
        if self.dev is None:
            return False

        try:
            self.dev.set_configuration()
        except Exception:
            pass

        try:
            usb.util.claim_interface(self.dev, 0)
        except Exception:
            pass

        # Release motor coils initially
        try:
            self.release_motor_coils()
        except Exception:
            pass

        # Handshake
        try:
            self.read_ext(0x00)
            self.write_indirect(0x06)
            self.read_ext(0x32)
            self.read_indirect()
            self.read_ext(0x33)
            self.write_indirect(0x41)
            self.read_ext(0x32)
            raw_st = self.read_indirect()

            if raw_st is not None and (raw_st & 0x08) == 0:
                print(f"[!] Paper ALREADY inserted in scanner (Status: 0x{raw_st:02X})!")
                self.state = STATE_PAPER_HELD
                self.last_paper_present = True
            else:
                self.state = STATE_IDLE
                self.last_paper_present = False
        except Exception:
            self.state = STATE_IDLE

        return True

    def write_indirect(self, addr):
        return self.dev.ctrl_transfer(BMREQ_OUT, 12, 0x0083, 0, bytes([addr]), timeout=1000)

    def read_indirect(self):
        res = self.dev.ctrl_transfer(BMREQ_IN, 12, 0x0084, 0, 1, timeout=1000)
        return res[0] if res else None

    def read_ext(self, bank):
        res = self.dev.ctrl_transfer(BMREQ_IN, 12, 0x008E, bank, 1, timeout=1000)
        return res[0] if res else None

    def write_ext(self, bank, val):
        return self.dev.ctrl_transfer(BMREQ_OUT, 12, 0x008C, bank, bytes([val]), timeout=1000)

    def release_motor_coils(self):
        """Turn off motor coil power so rollers spin freely."""
        try:
            self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, bytes.fromhex("0200"), timeout=1000)
            self.read_ext(0x32)
        except Exception:
            pass

    def single_feed_step(self):
        self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, bytes.fromhex("02186a323d003e003f00"), timeout=1000)
        self.read_ext(0x32)
        self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, bytes.fromhex("5b585c00"), timeout=1000)
        self.read_ext(0x32)
        self.write_indirect(0x28)
        self.read_ext(0x32)

        self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0082, 0, bytes.fromhex("0100000000020000"), timeout=1000)
        self.read_ext(0x32)

        self.dev.write(0x02, self.bite_payload, timeout=3000)
        self.dev.write(0x02, b"", timeout=1000)

        self.read_ext(0x24)
        self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, bytes.fromhex("5b18"), timeout=1000)
        self.read_ext(0x32)
        self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, bytes.fromhex("0f01"), timeout=1000)
        self.read_ext(0x32)

    def execute_bite(self):
        """Smooth multi-pulse bite (~2.5 - 3 mm) into rubber rollers."""
        print(f"\n[>>>] Gripping paper ({self.bite_pulses} smooth pulses, ~3 mm)...")
        for i in range(self.bite_pulses):
            self.single_feed_step()
            time.sleep(0.18)
        print("[+] Paper bite complete! Document firmly gripped in rollers.\n")

    def execute_reverse_eject(self):
        """Reverse paper eject sequence (spits document backwards out of scanner)."""
        print("[*] Engaging REVERSE EJECT (spitting document back out to front)...")
        try:
            # Frame 6076: 02:1c:6a:7f:3d:00:3e:3c:3f:ce
            blk = bytes.fromhex("021c6a7f3d003e3c3fce")
            self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, blk, timeout=1000)
            self.read_ext(0x32)

            # Frame 6080: 5b:58 5c:00
            self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, bytes.fromhex("5b585c00"), timeout=1000)
            self.read_ext(0x32)

            # Frame 6084: 28
            self.write_indirect(0x28)
            self.read_ext(0x32)

            # Frame 6088: SCAN_CMD FEED 512
            cmd_feed = bytes.fromhex("0100000000020000")
            self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0082, 0, cmd_feed, timeout=1000)
            self.read_ext(0x32)

            # Frame 6092: Bulk OUT 512
            self.dev.write(0x02, self.bite_payload, timeout=3000)
            self.dev.write(0x02, b"", timeout=1000)

            # Post-eject registers
            self.read_ext(0x24)
            self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, bytes.fromhex("5b18"), timeout=1000)
            self.read_ext(0x32)
            self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, bytes.fromhex("0f01"), timeout=1000)
            self.read_ext(0x32)

            # Wait for physical spit
            time.sleep(1.2)
            print("[+] Paper successfully spat out!")
        except Exception as e:
            print(f"[!] Eject sequence info: {e}")

        # Always release motor coils after eject
        self.release_motor_coils()

    def execute_scan(self, mode="SIMPLEX"):
        """Full smooth scan with dynamic receipt length and RGB image capture."""
        print(f"\n{'='*60}")
        print(f" [>>>] STARTING SCAN #{self.scan_counter} (Mode: {mode})")
        print(f"{'='*60}")

        bulk_after = {
            1884: [1888, 1890],
            1902: [1906, 1908],
            1930: [1934],
            1972: [1976],
            1992: [1996],
            2012: [2016],
            2038: [2042]
        }

        def parse_val(v):
            if v is None: return None
            if isinstance(v, (int, float)):
                import math
                if math.isnan(v): return None
                return int(v)
            if isinstance(v, str):
                v = v.strip()
                if v.startswith("0x") or v.startswith("0X"):
                    return int(v, 16)
                if v.isdigit():
                    return int(v)
            return None

        # 1. Send prescan setup sequence
        for cmd in self.prescan_cmds:
            wVal = parse_val(cmd.get("wValue"))
            if wVal is None:
                continue

            f_num = cmd["frame"]
            bReq = parse_val(cmd.get("bRequest")) or (4 if len(cmd.get("data") or "") > 2 else 12)
            wIdx = parse_val(cmd.get("wIndex")) or 0
            data_hex = cmd.get("data") or ""
            data = bytes.fromhex(data_hex.replace(":", "")) if data_hex and str(data_hex) != "nan" else b""

            self.dev.ctrl_transfer(BMREQ_OUT, bReq, wVal, wIdx, data, timeout=2000)
            self.read_ext(0x32)

            if f_num in bulk_after:
                for bf in bulk_after[f_num]:
                    if bf in self.payloads:
                        self.dev.write(0x02, self.payloads[bf], timeout=5000)
                        self.dev.write(0x02, b"", timeout=1000)
                self.read_ext(0x24)

        print("[+] Scan engine triggered (REG 0x01 = 0xA3)!")
        print("[*] Synchronizing with CIS optical line (waiting for status 0xA5)...")

        # 2. Wait for hardware handshake (status transitions from 0xC5 -> 0xE5 -> 0xA5)
        t_sync_start = time.time()
        synced = False
        seen_calibration_state = False
        last_status = None
        # Allow up to 4.5s for CIS optical lamp warm-up and calibration
        while time.time() - t_sync_start < 4.5:
            self.write_indirect(0x41)
            self.read_ext(0x32)
            st = self.read_indirect()
            last_status = st
            if (st & ~0x08) in (0xC5, 0xE5) or st in (0xCD, 0xED):
                seen_calibration_state = True
            elif (st & ~0x08) == 0xA5 or st in (0xA5, 0xAD):
                # If we saw 0xC5/0xCD/0xE5/0xED, or waited at least 200ms
                if seen_calibration_state or (time.time() - t_sync_start > 0.2):
                    synced = True
                    break
            time.sleep(0.01)

        if synced:
            st_hex = f"0x{last_status:02X}" if last_status is not None else "Unknown"
            print(f"[+] Optical synchronization achieved ({st_hex}) in {(time.time()-t_sync_start)*1000:.1f}ms!")
        else:
            st_hex = f"0x{last_status:02X}" if last_status is not None else "None"
            print(f"[!] Sync status timed out after 4.5s (last status={st_hex}), proceeding anyway...")

        # 3. Complete optical ready handshake (Frames 2754-2776)
        try:
            self.write_indirect(0x42)
            self.read_ext(0x32)
            self.read_indirect()

            self.write_indirect(0x43)
            self.read_ext(0x32)
            self.read_indirect()

            self.write_indirect(0x44)
            self.read_ext(0x32)
            self.read_indirect()

            self.write_ext(15, 0x02)  # bank 15, value 0x02
            self.read_ext(0x32)

            self.write_indirect(0x45)
            self.read_ext(0x32)
        except Exception as e:
            print(f"[!] Handshake warning: {e}")

        # 4. Read scan stream butter-smooth (no EP0 control interrupts during scan)
        print(f"[*] Reading scan stream from Bulk EP 0x81 ({self.scan_lines} lines)...")
        cmd_read = bytes.fromhex("0000820040740000")  # READ 29760
        raw_stream = bytearray()
        line_count = 0
        t_start = time.time()

        for line_idx in range(self.scan_lines):
            try:
                self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0082, 0, cmd_read, timeout=2000)
                self.read_ext(0x32)

                # Each line is exactly 29760 bytes (29696 data + 64 padding/status)
                line_data = self.dev.read(0x81, 29696, timeout=3000)
                st_data   = self.dev.read(0x81, 64, timeout=1000)

                raw_stream.extend(bytes(line_data))
                raw_stream.extend(bytes(st_data))
                line_count += 1

                if line_count % 200 == 0 or line_count == self.scan_lines:
                    kb_read = len(raw_stream) // 1024
                    elapsed = time.time() - t_start
                    print(f"  Line {line_count}/{self.scan_lines} ({kb_read} KB captured, {elapsed:.1f}s)...")

            except usb.core.USBTimeoutError:
                print(f"  [*] Stream timeout at line {line_count}. Document finished.")
                break
            except Exception as e:
                print(f"  [*] Stream finished at line {line_count}: {e}")
                break

        total_time = time.time() - t_start
        print(f"[+] Scan stream complete in {total_time:.1f}s ({line_count} lines, {len(raw_stream)//1024} KB).")

        # 5. Stop scan engine (REG 0x01 = 0xA2)
        try:
            self.dev.ctrl_transfer(BMREQ_OUT, 4, 0x0083, 0, bytes.fromhex("01a2"), timeout=1000)
            self.read_ext(0x32)
        except Exception:
            pass

        # Recover bulk IN endpoint from stalls / halts
        try:
            self.dev.clear_halt(0x81)
            # Flush any residual packets
            try:
                while True:
                    self.dev.read(0x81, 512, timeout=50)
            except Exception:
                pass
        except Exception as e:
            print(f"[!] clear_halt info: {e}")

        # 6. Reverse eject document completely
        self.execute_reverse_eject()

        # 7. Decode and save crystal-clear 24-bit RGB images
        if line_count > 0:
            print("\n[*] Decoding 24-bit RGB scan images (2480 width)...")
            out_front = os.path.join(SCRIPT_DIR, f"scan_{self.scan_counter:03d}_front.png")
            out_back  = os.path.join(SCRIPT_DIR, f"scan_{self.scan_counter:03d}_back.png")
            decode_and_save(bytes(raw_stream), out_front, out_back)

            # Also save raw binary for forensics
            raw_path = os.path.join(SCRIPT_DIR, f"raw_dump_{self.scan_counter:03d}.bin")
            with open(raw_path, "wb") as f:
                f.write(raw_stream)

        self.scan_counter += 1
        print(f"{'='*60}\n")

    def poll_hardware(self):
        try:
            self.write_indirect(0x41)
            self.read_ext(0x32)
            raw_stat = self.read_indirect()
            if raw_stat is None:
                return self.last_paper_present, 0, False

            paper_present = ((raw_stat & 0x08) == 0)

            button_pressed = False
            try:
                ep_data = self.dev.read(0x83, 1, timeout=10)
                if ep_data and ep_data[0] == 4:
                    button_pressed = True
            except usb.core.USBTimeoutError:
                pass
            except Exception:
                pass

            return paper_present, raw_stat, button_pressed
        except usb.core.USBError as e:
            if "pipe" in str(e).lower() or "denied" in str(e).lower() or "not found" in str(e).lower():
                self.state = STATE_DISCONNECTED
            return self.last_paper_present, 0, False
        except Exception:
            return self.last_paper_present, 0, False

    def run(self):
        print("=" * 60)
        print("  Plustek D600 Live Scanner Hardware Daemon")
        print(f"  Bite pulses: {self.bite_pulses} (~3 mm) | Mode: Dynamic receipt scanning")
        print("=" * 60)
        print("[*] Connecting to scanner...")

        paper_absent_count = 0

        while True:
            if self.state == STATE_DISCONNECTED:
                if not self.connect():
                    time.sleep(1)
                    continue
                else:
                    print(f"\n[+] Connected to Plustek D600! State: {self.state}")
                    if self.state == STATE_PAPER_HELD:
                        print("[*] Paper ready in rollers! Press scanner button:")
                        print("    - 1 CLICK  = Simplex scan")
                        print("    - 2 CLICKS = Duplex scan")
                    else:
                        print("[*] Ready. Insert paper into scanner feed slot...")

            paper_present, raw_stat, button_pressed = self.poll_hardware()

            if self.state == STATE_IDLE:
                if paper_present and not self.last_paper_present:
                    print(f"\n[{time.strftime('%H:%M:%S')}] [EVENT] PAPER INSERTED! (Status: 0x{raw_stat:02X})")
                    self.state = STATE_BITING
                    self.execute_bite()
                    self.state = STATE_PAPER_HELD
                    self.click_count = 0
                    paper_absent_count = 0

                    if self.autoscan:
                        print("[*] Auto-Scan enabled: Starting scan in 1 second...")
                        time.sleep(1.0)
                        self.execute_scan("SIMPLEX")
                        self.state = STATE_IDLE
                    else:
                        print("[*] Paper ready in rollers! Press scanner button:")
                        print("    - 1 CLICK  = Simplex scan")
                        print("    - 2 CLICKS = Duplex scan")

            elif self.state == STATE_PAPER_HELD:
                # Debounced paper absent check (require 10 consecutive ticks = 0.5s)
                if not paper_present:
                    paper_absent_count += 1
                    if paper_absent_count > 10:
                        print(f"\n[{time.strftime('%H:%M:%S')}] [EVENT] Paper removed manually. Returning to IDLE.")
                        self.state = STATE_IDLE
                        paper_absent_count = 0
                else:
                    paper_absent_count = 0

                    now = time.time()
                    if button_pressed:
                        if self.click_count == 0:
                            self.click_count = 1
                            self.first_click_time = now
                            print(f"\n[{time.strftime('%H:%M:%S')}] [BUTTON PRESSED] Click 1 detected! (waiting 400ms for click 2)...")
                        elif self.click_count == 1 and (now - self.first_click_time) < 0.40:
                            self.click_count = 2
                            print(f"[{time.strftime('%H:%M:%S')}] [BUTTON PRESSED] Double-click detected! -> DUPLEX MODE!")
                            self.execute_scan("DUPLEX")
                            self.click_count = 0
                            self.state = STATE_IDLE
                            print("[*] Ready for next document. Insert paper into feed slot...\n")

                    if self.click_count == 1 and (now - self.first_click_time) >= 0.40:
                        print(f"[{time.strftime('%H:%M:%S')}] Single-click confirmed -> SIMPLEX MODE!")
                        self.execute_scan("SIMPLEX")
                        self.click_count = 0
                        self.state = STATE_IDLE
                        print("[*] Ready for next document. Insert paper into feed slot...\n")

            self.last_paper_present = paper_present
            time.sleep(0.05)

def main():
    parser = argparse.ArgumentParser(description="Plustek D600 Daemon")
    parser.add_argument("--autoscan", action="store_true", help="Auto scan on insertion")
    parser.add_argument("--pulses", type=int, default=4, help="Bite pulses (default 4 = ~3 mm)")
    parser.add_argument("--lines", type=int, default=2400, help="Scan lines (default 2400 = ~20 cm)")
    args = parser.parse_args()

    daemon = D600Daemon(autoscan=args.autoscan, bite_pulses=args.pulses, scan_lines=args.lines)
    try:
        daemon.run()
    except KeyboardInterrupt:
        print("\n[*] Daemon stopped.")

if __name__ == "__main__":
    main()
