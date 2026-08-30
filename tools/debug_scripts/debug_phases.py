import json
from parse_capture import parse_capture, detect_phases

packets = parse_capture(r'C:\Workbench\scanner\capture.json')

# Find first bulk index
first_bulk = None
for i, p in enumerate(packets):
    if p["type"] == "BULK":
        first_bulk = i
        break

print(f"First bulk at index {first_bulk}, frame {packets[first_bulk]['frame']}")

# Look for bReq=4 packets before first bulk
print("\nbReq=4 packets before first bulk:")
for i in range(max(0, first_bulk - 50), first_bulk):
    p = packets[i]
    if p["bRequest"] in (4,):
        print(f"  idx={i} frame={p['frame']} wVal=0x{p['wValue']:04X} wLen={p['wLength']} data={p['data_hex'][:40]}")

# Show packets around first bulk
print(f"\nPackets {first_bulk-5} to {first_bulk+5}:")
for i in range(first_bulk - 5, min(first_bulk + 6, len(packets))):
    p = packets[i]
    print(f"  idx={i} frame={p['frame']} type={p['type']} dir={p['direction']} ep={p['endpoint']} dl={p['data_len']} ann={p['annotation'][:60]}")

# Now find prescan_start
prescan_start = first_bulk
for i in range(first_bulk - 1, -1, -1):
    if packets[i]["bRequest"] == 4:
        prescan_start = i
    else:
        break

print(f"\nprescan_start = {prescan_start} (frame {packets[prescan_start]['frame'] if prescan_start < len(packets) else 'N/A'})")
print(f"Packets at prescan_start: {packets[prescan_start]['annotation']}")

# Check for time gap
for i in range(prescan_start, 0, -1):
    p = packets[i]
    if p["bRequest"] not in (4, 12):
        print(f"  First non-4/12 at i={i} frame={p['frame']} breq={p['bRequest']}")
        break