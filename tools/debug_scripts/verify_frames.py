import json
data = json.load(open(r'C:\Workbench\scanner\capture.json'))
for pkt in data:
    usb = pkt['_source']['layers'].get('usb', {})
    layers = pkt['_source']['layers']
    if usb.get('usb.device_address') != '9':
        continue
    fn = int(layers['frame']['frame.number'])
    if fn in (1624, 1628, 1629, 1888, 1889, 1890, 1891, 1892, 1893):
        setup = layers.get('Setup Data', {})
        ctrl = usb.get('usb.control_stage', '')
        ttype = usb.get('usb.transfer_type', '')
        ep = usb.get('usb.endpoint_address', '')
        dl = usb.get('usb.data_len', '0')
        print(f'Frame {fn}: type={ttype} ep={ep} len={dl} stage={ctrl}')
        if setup:
            bmrt = setup.get('usb.bmRequestType', '')
            breq = setup.get('usb.setup.bRequest', '')
            wval = setup.get('usb.setup.wValue', '')
            widx = setup.get('usb.setup.wIndex', '')
            wlen = setup.get('usb.setup.wLength', '')
            df = setup.get('usb.data_fragment', '')
            print(f'  bmReqType={bmrt} bReq={breq} wVal={wval} wIdx={widx} wLen={wlen}')
            print(f'  data_fragment={df[:80]}')
