import json
data = json.load(open(r'C:\Workbench\scanner\capture.json'))
isoch_fn = {1598, 1730, 5811}
for pkt in data:
    layers = pkt['_source']['layers']
    usb = layers.get('usb', {})
    if usb.get('usb.device_address') != '9':
        continue
    fn = int(layers['frame']['frame.number'])
    if fn in isoch_fn or (fn - 5) in isoch_fn or (fn + 5) in isoch_fn:
        print(f"=== Frame {fn} ===")
        ttype = usb.get('usb.transfer_type', '?')
        ep = usb.get('usb.endpoint_address', '?')
        dl = int(usb.get('usb.data_len', '0'))
        print(f"  type={ttype} ep={ep} len={dl}")
        # Check all fields for data
        for key in usb.keys():
            val = usb.get(key)
            if key.endswith('_raw') or key.endswith('_tree'):
                continue
            if isinstance(val, str) and len(val) > 0 and val != '0' and val != '0x0':
                print(f"  {key} = {val[:60]}")
