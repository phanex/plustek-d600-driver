import json
data = json.load(open(r'C:\Workbench\scanner\capture.json'))
# Try to find isochronous data in raw capture
for pkt in data:
    layers = pkt['_source']['layers']
    usb = layers.get('usb', {})
    if usb.get('usb.device_address') != '9':
        continue
    if usb.get('usb.transfer_type') != '0x01':
        continue
    fn = int(layers['frame']['frame.number'])
    ep = usb.get('usb.endpoint_address', '?')
    dl = int(usb.get('usb.data_len', '0'))
    if dl > 0:
        # Check raw data
        usb_raw = layers.get('usb_raw', [''])[0]
        if usb_raw and len(usb_raw) > 28:
            raw = bytes.fromhex(usb_raw)
            # USBPcap header is 27 or 28 bytes, payload starts after that
            hdr_len = int(usb.get('usb.usbpcap_header_len', '28'))
            payload = raw[hdr_len:] if len(raw) > hdr_len else raw
            print(f"F{fn} EP={ep} hdr_len={hdr_len} payload={payload.hex()[:20]} raw_len={len(raw)}")
        else:
            print(f"F{fn} EP={ep} dl={dl} - no raw data found")
            # Check other fields
            for key in sorted(usb.keys()):
                val = usb.get(key, '')
                if isinstance(val, str) and len(val) > 2:
                    print(f"  {key} = {val[:40]}")
