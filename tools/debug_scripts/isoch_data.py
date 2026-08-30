import json
data = json.load(open(r'C:\Workbench\scanner\capture.json'))
# Find all ISOCH packets and check ALL fields for data
for pkt in data:
    layers = pkt['_source']['layers']
    usb = layers.get('usb', {})
    if usb.get('usb.device_address') != '9':
        continue
    if usb.get('usb.transfer_type') != '0x01':  # ISOCH
        continue
    fn = int(layers['frame']['frame.number'])
    ep = usb.get('usb.endpoint_address', '?')
    dl = int(usb.get('usb.data_len', '0'))
    if dl > 0:
        # Check ALL fields for data
        for key in usb.keys():
            val = usb.get(key)
            if isinstance(val, str) and len(val) > 0:
                # Skip common non-data fields
                if key in ('usb.src', 'usb.dst', 'usb.device_address',
                           'usb.transfer_type', 'usb.endpoint_address',
                           'usb.usbpcap_header_len', 'usb.bus_id',
                           'usb.request_in', 'usb.response_in',
                           'usb.irp_id', 'usb.irp_info',
                           'usb.bInterfaceClass', 'usb.function',
                           'usb.usbd_status', 'usb.time', 'usb.bRequestType',
                           'usb.bRequest', 'usb.wValue', 'usb.wIndex',
                           'usb.wLength', 'usb.bmRequestType',
                           'usb.setup.bRequest', 'usb.setup.wValue',
                           'usb.setup.wIndex', 'usb.setup.wLength',
                           'usb.setup.bmRequestType', 'usb.frame_info'):
                    continue
                if 'time' in key.lower() or 'offset' in key.lower() or 'header' in key.lower():
                    continue
                print(f"F{fn} EP={ep} {key} = {val[:80]}")
