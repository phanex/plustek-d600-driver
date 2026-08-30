import json
data = json.load(open(r'C:\Workbench\scanner\capture.json'))
# Find ISOCH packets with data and show their content
for pkt in data:
    usb = pkt['_source']['layers'].get('usb', {})
    if usb.get('usb.device_address') != '9':
        continue
    if usb.get('usb.transfer_type') != '0x01':
        continue
    dl = int(usb.get('usb.data_len', '0'))
    if dl > 0:
        fn = int(pkt['_source']['layers']['frame']['frame.number'])
        ep = usb.get('usb.endpoint_address', '?')
        t = pkt['_source']['layers']['frame'].get('frame.time_epoch', '')
        # Try to get isochronous data
        usb_raw = pkt['_source']['layers'].get('usb_raw', [''])[0]
        iso_data = pkt['_source']['layers'].get('usb.isochronous', {})
        if iso_data:
            print(f"Frame {fn}: ep={ep} len={dl} iso_data keys={list(iso_data.keys())[:5]}")
        elif usb_raw and len(usb_raw) > 56:
            raw = bytes.fromhex(usb_raw)
            payload = raw[28:] if len(raw) > 28 else raw
            print(f"Frame {fn}: ep={ep} len={dl} data={payload.hex()[:20]}")
        else:
            print(f"Frame {fn}: ep={ep} len={dl} (no raw data)")
        print(f"  All USB layer keys: {[k for k in usb.keys() if not k.endswith('_raw') and not k.endswith('_tree')][:10]}")
