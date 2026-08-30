import json
data = json.load(open(r'C:\Workbench\scanner\capture.json'))

for pkt in data:
    fn = int(pkt['_source']['layers']['frame']['frame.number'])
    if fn in (2, 10, 12, 14, 16):
        layers = pkt['_source']['layers']
        usb = layers.get('usb', {})
        print(f'=== Frame {fn} ===')
        print(f'  transfer_type = {usb.get("usb.transfer_type")}')
        print(f'  control_stage = {usb.get("usb.control_stage")}')
        print(f'  data_len = {usb.get("usb.data_len")}')
        print(f'  endpoint = {usb.get("usb.endpoint_address")}')
        print(f'  function = {usb.get("usb.function")}')
        print(f'  irp_info = {usb.get("usb.irp_info")}')
        uk = [k for k in usb.keys() if not k.endswith('_raw') and not k.endswith('_tree')]
        print(f'  usb keys: {uk}')
        setup = layers.get('Setup Data', {})
        if setup:
            print(f'  Setup Data keys: {list(setup.keys())[:10]}')
            print(f'  bmRT = {setup.get("usb.bmRequestType")}')
            print(f'  bReq = {setup.get("usb.setup.bRequest")}')
            print(f'  wVal = {setup.get("usb.setup.wValue")}')
            print(f'  wIdx = {setup.get("usb.setup.wIndex")}')
            print(f'  wLen = {setup.get("usb.setup.wLength")}')
            df = setup.get('usb.data_fragment', '')
            if df:
                print(f'  data_fragment = {df[:80]}')
        else:
            print('  No Setup Data')
        other = [k for k in layers.keys() if k not in ('frame', 'frame_raw', 'usb', 'usb_raw', 'Setup Data')]
        if other:
            print(f'  Other layers: {other}')
            for o in other:
                val = layers.get(o, '')
                if isinstance(val, dict):
                    print(f'  {o} keys: {list(val.keys())[:8]}')
                elif isinstance(val, str):
                    print(f'  {o} = {val[:100]}')
        print()