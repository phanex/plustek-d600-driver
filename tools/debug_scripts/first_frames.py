import json
data = json.load(open(r'C:\Workbench\scanner\capture.json'))
for pkt in data:
    layers = pkt['_source']['layers']
    usb = layers.get('usb', {})
    fn = int(layers['frame']['frame.number'])
    if fn > 50:
        break
    ttype = usb.get('usb.transfer_type', '?')
    ep = usb.get('usb.endpoint_address', '?')
    dl = int(usb.get('usb.data_len', '0'))
    setup = layers.get('Setup Data', {})
    ctrl = usb.get('usb.control_stage', '')
    if setup and ctrl == '0':
        bmrt = setup.get('usb.bmRequestType', '')
        breq = setup.get('usb.setup.bRequest', '')
        wval = setup.get('usb.setup.wValue', '0')
        widx = setup.get('usb.setup.wIndex', '0')
        wlen = setup.get('usb.setup.wLength', '0')
        df = setup.get('usb.data_fragment', '')
        if df:
            df_str = df[:40]
        else:
            df_str = ""
        print(f"F{fn:>4} CTRL bmRT={bmrt} bReq={breq} wVal={wval} wIdx={widx} wLen={wlen} data={df_str}")
    elif ttype == '0x03':
        print(f"F{fn:>4} BULK ep={ep} len={dl}")
    elif ttype == '0x01':
        print(f"F{fn:>4} ISOCH ep={ep} len={dl}")
    else:
        print(f"F{fn:>4} type={ttype} ep={ep}")
