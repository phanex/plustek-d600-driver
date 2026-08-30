"""Correct big-endian pcap parser for USBPcap"""
import struct

pcap_file = r'C:\Workbench\scanner\scanner.pcap'

with open(pcap_file, 'rb') as f:
    magic = struct.unpack('>I', f.read(4))[0]
    print(f"Magic: 0x{magic:08X} ({['Little','Big'][magic==0xA1B2C3D4]} Endian)")
    f.read(12)  # skip rest of global header (ver_major, ver_minor, timezone, sigfigs, snaplen, linktype)

    for pkt_idx in range(20):
        pkt_hdr = f.read(16)
        if len(pkt_hdr) < 16:
            break
        ts_sec, ts_usec, cap_len, orig_len = struct.unpack('>IIII', pkt_hdr)
        data = f.read(cap_len)

        if len(data) < 27:
            print(f"PKT#{pkt_idx+1}: SHORT cap={cap_len}")
            continue

        hdr_len = data[0]  # byte 0: USBPcap header length
        if hdr_len < 27:
            continue

        # USBPcap header (big endian):
        # 0: header_len (1)
        # 1: reserved (1)
        # 2-3: transfer_type (2)
        # 4-6: reserved (3)
        # 7-10: frame_number (4)
        # 11-14: iso_error_count? (4)
        # 15-16: reserved (2)
        # 17: device_address (1)
        # 18: reserved (1)
        # 19-22: data_length (4)
        # 23-26: reserved (4)
        # 27+: payload (if any)

        ttype = struct.unpack_from('>H', data, 2)[0]
        fn = struct.unpack_from('>I', data, 7)[0]
        dev = struct.unpack_from('>B', data, 17)[0]
        dl = struct.unpack_from('>I', data, 19)[0]

        ep_offset = 10  # let me find it...
        # Based on Wireshark docs: endpoint is at byte 10 in USBPcap v1
        ep = data[10]

        payload = data[hdr_len:]

        ttype_name = {0:'URB_SUBMIT',1:'ISOCH',2:'CONTROL',3:'BULK',4:'INTERRUPT'}.get(ttype, f'0x{ttype:04X}')
        print(f"PKT#{pkt_idx+1}: FN={fn} TYPE={ttype_name} DEV={dev} EP=0x{ep:02X} DL={dl} PAYLOAD={len(payload)}")
        if payload:
            print(f"   DATA: {payload[:32].hex()}")
