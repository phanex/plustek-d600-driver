"""Find BULK IN payload in pcap by matching known packets"""
import struct

pcap_file = r'C:\Workbench\scanner\scanner.pcap'

with open(pcap_file, 'rb') as f:
    magic = struct.unpack('<I', f.read(4))[0]
    print(f"Magic: 0x{magic:08X}")
    f.read(12)  # rest of global header

    # Read ALL packets and find BULK transfers to device 9
    pkt_idx = 0
    bulk_found = 0
    while True:
        hdr = f.read(16)
        if len(hdr) < 16:
            break
        ts_sec, ts_usec, cap_len, orig_len = struct.unpack('<IIII', hdr)
        pkt_idx += 1
        data = f.read(cap_len)
        if len(data) < 28:
            continue

        usb_hdr_len = data[0]
        usb_endpoint = data[10] if usb_hdr_len >= 11 else 0

        # Match BULK transfers (type=3 in USBPcap is transfer, not bmRT)
        # Device address at some offset...
        # Try: EP at byte 10, then type should be nearby

        # Show raw bytes for first few packets to understand format
        if pkt_idx <= 3:
            print(f"PKT#{pkt_idx}: cap={cap_len} orig={orig_len}")
            print(f"  USB HDR[{usb_hdr_len}]: {data[:usb_hdr_len].hex()}")
            if cap_len > usb_hdr_len:
                print(f"  PAYLOAD[{cap_len-usb_hdr_len}]: {data[usb_hdr_len:usb_hdr_len+32].hex()}")
            print()
