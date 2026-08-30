import pyshark

cap = pyshark.FileCapture(r'C:\Workbench\scanner\scan_capture.pcap',
                           display_filter='usb.device_address==9 && usb.transfer_type==0x03 && usb.data_len>0')

count = 0
for pkt in cap:
    try:
        fn = int(pkt.frame_info.number)
        ep = pkt.usb.endpoint_address
        dl = pkt.usb.usb_data_len
        data = pkt.usb.usb_capdata
        if data and len(data) > 0:
            hex_data = data.replace(':', '')
            raw = bytes.fromhex(hex_data)
            print(f"F{fn}: ep={ep} len={dl} first16={raw[:16].hex()}")
            count += 1
            if count >= 10:
                break
    except Exception as e:
        print(f"Err F{fn}: {e}")
        count += 1

cap.close()
