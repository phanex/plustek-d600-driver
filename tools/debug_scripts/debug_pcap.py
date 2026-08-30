"""Debug: check a few BULK packets with actual data"""
import struct

pcap_file = r'C:\Workbench\scanner\scanner.pcap'

with open(pcap_file, 'rb') as f:
    global_hdr = f.read(24)
    magic = struct.unpack('<I', global_hdr[0:4])[0]
    is_be = (magic == 0xA1B2C3D4)
    endian = '>' if is_be else '<'

    pkt_count = 0
    while True:
        pkt_hdr = f.read(16)
        if len(pkt_hdr) < 16:
            break
        pkt_count += 1
        ts_sec, ts_usec, cap_len, orig_len = struct.unpack(endian + 'IIII', pkt_hdr)
        pkt_data = f.read(cap_len)

        if len(pkt_data) < 27:
            continue

        hdr_len = pkt_data[0]
        if hdr_len < 27:
            continue

        ttype = struct.unpack_from(endian + 'H', pkt_data, 2)[0]
        ep = struct.unpack_from(endian + 'B', pkt_data, 10)[0]
        data_len = struct.unpack_from(endian + 'I', pkt_data, 19)[0]
        dev_addr = struct.unpack_from(endian + 'B', pkt_data, 17)[0]

        # Show first 10 BULK packets of ANY data length
        if dev_addr == 9 and ttype == 3 and pkt_count < 2000:
            usb_payload = pkt_data[hdr_len:]
            fn_offset = struct.unpack_from(endian + 'I', pkt_data, 7)[0]
            print(f"PKT#{pkt_count}: ep=0x{ep:02X} type={ttype} data_len={data_len} cap_len={cap_len} hdr={hdr_len} payload={len(usb_payload)} fn_off={fn_offset}")
