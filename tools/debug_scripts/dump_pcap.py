"""Dump first 15 packets - raw fields"""
import struct

pcap_file = r'C:\Workbench\scanner\scanner.pcap'

with open(pcap_file, 'rb') as f:
    global_hdr = f.read(24)
    magic = struct.unpack('<I', global_hdr[0:4])[0]
    is_be = (magic == 0xA1B2C3D4)
    endian = '>' if is_be else '<'

    for i in range(15):
        pkt_hdr = f.read(16)
        if len(pkt_hdr) < 16:
            break
        ts_sec, ts_usec, cap_len, orig_len = struct.unpack(endian + 'IIII', pkt_hdr)
        pkt_data = f.read(cap_len)

        hdr_len = pkt_data[0]
        # Dump raw USBPcap header bytes
        hdr_bytes = pkt_data[:min(hdr_len, 28)]
        print(f"PKT#{i+1}: cap_len={cap_len} orig_len={orig_len} hdr_len={hdr_len}")
        print(f"  HDR: {hdr_bytes.hex()}")
        if len(pkt_data) > hdr_len:
            payload = pkt_data[hdr_len:]
            print(f"  PAYLOAD ({len(payload)} bytes): {payload[:32].hex()}")

        # Parse with correct endian
        ttype = struct.unpack_from(endian + 'H', pkt_data, 2)[0]
        fn = struct.unpack_from(endian + 'I', pkt_data, 7)[0]
        ep = struct.unpack_from(endian + 'B', pkt_data, 10)[0]
        dev = struct.unpack_from(endian + 'B', pkt_data, 17)[0]
        dl = struct.unpack_from(endian + 'I', pkt_data, 19)[0]
        print(f"  TYPE={ttype} FN={fn} EP=0x{ep:02X} DEV={dev} DL={dl}")
        print()
