"""
Read pcap file directly - binary format parser.
USBPcap structure: 27-byte header + USB payload
"""
import struct

pcap_file = r'C:\Workbench\scanner\scanner.pcap'

with open(pcap_file, 'rb') as f:
    # Read global header (24 bytes)
    global_hdr = f.read(24)
    magic = struct.unpack('<I', global_hdr[0:4])[0]
    print(f"Magic: 0x{magic:08X} ({'BigEndian' if magic==0xA1B2C3D4 else 'LittleEndian'})")

    pkt_count = 0
    bulk_count = 0
    while True:
        # Read packet header (16 bytes)
        pkt_hdr = f.read(16)
        if len(pkt_hdr) < 16:
            break
        pkt_count += 1
        ts_sec, ts_usec, cap_len, orig_len = struct.unpack('<IIII', pkt_hdr)

        # Read packet data
        pkt_data = f.read(cap_len)
        if len(pkt_data) < 27:
            continue

        # Parse USBPcap header (27 bytes)
        # offset 0: header_len (1 byte)
        hdr_len = pkt_data[0]
        usb_data = pkt_data[hdr_len:]

        # Check for BULK transfer with data
        # USBPcap header at offset 2-3: transfer_type (2 bytes)
        if hdr_len >= 27:
            ttype = struct.unpack_from('<H', pkt_data, 2)[0]
            ep = struct.unpack_from('<B', pkt_data, 10)[0]
            data_len = struct.unpack_from('<I', pkt_data, 19)[0]
            dev_addr = struct.unpack_from('<B', pkt_data, 17)[0]

            if dev_addr == 9 and ttype == 3 and data_len > 0 and len(usb_data) > 0:
                print(f"PKT#{pkt_count}: ep=0x{ep:02X} type={ttype} data_len={data_len} cap={len(usb_data)} first16={usb_data[:16].hex()}")
                bulk_count += 1
                if bulk_count >= 10:
                    print("(stopping at 10 packets)")
                    break

print(f"Total: {pkt_count} packets parsed, {bulk_count} BULK with data")
