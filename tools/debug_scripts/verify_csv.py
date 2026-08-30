import csv
f = open(r'C:\Workbench\scanner\scanner_commands.csv', 'r', encoding='utf-8')
r = csv.DictReader(f)
rows = list(r)
f.close()
print(f'CSV rows: {len(rows)}')
print('Columns:', [c for c in rows[0].keys()])
print()

# Check prescan rows
print('=== PRESCAN PHASE (should be bReq=4 block writes) ===')
prescan = [row for row in rows if row['phase'] == 'prescan']
for row in prescan[:15]:
    print(f"F{row['frame']:>5} {row['type']:<8} {row['direction']:<4} {row['annotation'][:90]}")

print()
print('=== SCAN phase - first 15 BULK packets ===')
scan = [row for row in rows if row['phase'] == 'scan']
bulk_in_scan = [row for row in scan if row['type'] == 'BULK' and row['direction'] == 'IN']
print(f'Total scan BULK IN: {len(bulk_in_scan)}')
for row in bulk_in_scan[:10]:
    print(f"F{row['frame']:>5} ep={row['endpoint']} len={row['data_len']} data={row['bulk_first_bytes'][:40]}")

print()
# Check how frame 1888 is annotated
for row in rows:
    if row['frame'] == '1888':
        print(f"Frame 1888 annotation: {row['type']} {row['direction']} ep={row['endpoint']} len={row['data_len']} {row['annotation'][:80]}")
    if row['frame'] == '2780':
        print(f"Frame 2780 annotation: {row['type']} {row['direction']} ep={row['endpoint']} len={row['data_len']} {row['annotation'][:80]}")

# Check how READ_EXT wIdx=33 is annotated
for row in rows:
    if row['frame'] == '17':
        print(f"\nFrame 17 annotation: {row['annotation'][:80]}")
        print(f"  bmRT={row['bmRequestType']} bReq={row['bRequest']} wVal={row['wValue']} wIdx={row['wIndex']} reg={row['reg_name']}")
