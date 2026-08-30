import json
from collections import defaultdict, Counter

data = json.load(open(r'C:\Workbench\scanner\capture.json'))

# Build request->response mapping
# Request frames have control_stage=0 (Setup) or =0
# Response frames have control_stage=3 (Complete) and usb.request_in pointing to request frame
requests = {}
responses = {}

for pkt in data:
    layers = pkt['_source']['layers']
    usb = layers.get('usb', {})
    fn = int(layers['frame']['frame.number'])
    ttype = usb.get('usb.transfer_type', '')
    if ttype != '0x02':
        continue
    setup = layers.get('Setup Data', {})
    ctrl_stage = usb.get('usb.control_stage', '')

    if setup and ctrl_stage == '0':
        bmrt = int(setup.get('usb.bmRequestType', '0'), 16)
        breq = int(setup.get('usb.setup.bRequest', '0'))
        wval = int(setup.get('usb.setup.wValue', '0'), 16)
        widx = int(setup.get('usb.setup.wIndex', '0'), 16)
        wlen = int(setup.get('usb.setup.wLength', '0'), 16)
        data_out = setup.get('usb.data_fragment', '')
        requests[fn] = {'bmrt': bmrt, 'breq': breq, 'wval': wval, 'widx': widx, 'wlen': wlen, 'data_out': data_out}

    if ctrl_stage == '3':
        # Read response data
        resp_data = ''
        for key in layers:
            if key == 'usb.control.Response':
                resp_data = layers[key]
            elif key.startswith('usb.control.Response'):
                pass
        # Also check for descriptor layers
        if not resp_data:
            for key in layers:
                if 'raw' not in key and key not in ('frame', 'usb', 'Setup Data'):
                    val = layers.get(key, '')
                    if isinstance(val, dict) and 'usb.bLength' in val:
                        resp_data = '[DESCRIPTOR]'

        resp_layer = layers.get('usb.control.Response', '')
        request_in = usb.get('usb.request_in', '')
        responses[fn] = {'request_in': int(request_in) if request_in.isdigit() else None, 'data_len': int(usb.get('usb.data_len', '0')), 'resp': resp_layer}

# Now trace the polling protocol during init phase (frames 1-1607)
print("=" * 80)
print("INIT PHASE POLLING PATTERN (frames 9-100)")
print("=" * 80)
print(f"{'ReqF':>5} {'RespF':>5} {'Dir':>4} {'wVal':>6} {'wIdx':>6} {'DataOut':>8} {'RespVal':>8} {'Interpretation'}")
print("-" * 100)

phase = 'init'
for req_fn in sorted(requests.keys()):
    if req_fn > 100: break
    if req_fn < 8: continue
    req = requests[req_fn]
    if req['breq'] in (6, 9): continue
    dir_str = 'OUT' if req['bmrt'] == 0x40 else 'IN'
    wval = req['wval']
    widx = req['widx']
    
    # Find the response frame
    resp_fn = None
    resp_val = ''
    for resp_f, resp in responses.items():
        if resp['request_in'] == req_fn:
            resp_fn = resp_f
            resp_val = resp['resp']
            break
    
    # Interpret the command
    cmd = ''
    if req['bmrt'] == 0x40 and req['breq'] == 12 and wval == 0x83:
        cmd = f'WRITE(indirect_addr={req["data_out"]})'
    elif req['bmrt'] == 0xC0 and req['breq'] == 12 and wval == 0x84:
        cmd = f'READ_INDIRECT {resp_val}'
    elif req['bmrt'] == 0xC0 and req['breq'] == 12 and wval == 0x8E:
        cmd = f'READ_EXT(bank=0x{widx:02X}) {resp_val}'
    else:
        cmd = f'mrt=0x{req["bmrt"]:02x} wv=0x{wval:04x} {resp_val}'
    
    print(f'{req_fn:>5} {resp_fn if resp_fn else "":>5} {dir_str:>4} 0x{wval:04X} 0x{widx:04X} {req["data_out"]:>8} {resp_val:>8} {cmd}')

print()
print("=" * 80)
print("UNIQUE POLL RESPONSE VALUES")
print("=" * 80)

# Collect all response values for READ_EXT(bank=0x32) during init
ext32_init = []
for req_fn in sorted(requests.keys()):
    if req_fn > 1607: break
    req = requests[req_fn]
    if req['bmrt'] == 0xC0 and req['breq'] == 12 and req['wval'] == 0x8E and req['widx'] == 0x32:
        for resp_f, resp in responses.items():
            if resp['request_in'] == req_fn:
                ext32_init.append((req_fn, resp['resp']))
                break

# Same for scan phase
ext20_scan = []
for req_fn in sorted(requests.keys()):
    if req_fn < 1608 or req_fn > 6094: continue
    req = requests[req_fn]
    if req['bmrt'] == 0xC0 and req['breq'] == 12 and req['wval'] == 0x8E and req['widx'] == 0x20:
        for resp_f, resp in responses.items():
            if resp['request_in'] == req_fn:
                ext20_scan.append((req_fn, resp['resp']))
                break

print(f'READ_EXT(bank=0x32) during init: {len(ext32_init)} responses')
if ext32_init:
    unique = sorted(set(v for _, v in ext32_init))
    print(f'  Unique values: {unique[:15]}')
    # Show first and last 10
    print(f'  First 10: {[(fn, v) for fn, v in ext32_init[:10]]}')
    print(f'  Last 10: {[(fn, v) for fn, v in ext32_init[-10:]]}')

print(f'\nREAD_EXT(bank=0x20) during scan: {len(ext20_scan)} responses')
if ext20_scan:
    unique = sorted(set(v for _, v in ext20_scan))
    print(f'  Unique values: {unique[:15]}')
    # Show changes in value
    prev = None
    changes = []
    for fn, v in ext20_scan:
        if v != prev:
            changes.append((fn, v))
            if len(changes) <= 30:
                print(f'  Frame {fn}: {v}')
        prev = v

# Also check READ_REG(0) responses
reg0_init = []
for req_fn in sorted(requests.keys()):
    if req_fn > 1607: break
    req = requests[req_fn]
    if req['bmrt'] == 0xC0 and req['breq'] == 12 and req['wval'] == 0x84 and req['widx'] == 0:
        for resp_f, resp in responses.items():
            if resp['request_in'] == req_fn:
                reg0_init.append((req_fn, resp['resp']))
                break

print(f'\nREAD_REG(0) during init: {len(reg0_init)} responses')
if reg0_init:
    unique = sorted(set(v for _, v in reg0_init))
    print(f'  Unique values: {unique[:15]}')

reg0_scan = []
for req_fn in sorted(requests.keys()):
    if req_fn < 1608 or req_fn > 6094: continue
    req = requests[req_fn]
    if req['bmrt'] == 0xC0 and req['breq'] == 12 and req['wval'] == 0x84 and req['widx'] == 0:
        for resp_f, resp in responses.items():
            if resp['request_in'] == req_fn:
                reg0_scan.append((req_fn, resp['resp']))
                break

print(f'\nREAD_REG(0) during scan: {len(reg0_scan)} responses')
if reg0_scan:
    unique = sorted(set(v for _, v in reg0_scan))
    print(f'  Unique values: {unique[:15]}')