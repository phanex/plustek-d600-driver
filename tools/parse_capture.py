#!/usr/bin/env python3
"""
Plustek MobileOffice D600 (GL843) USB Protocol Analyzer - Complete Edition
Generates: scanner_commands.csv, scanner_protocol.md, gl843_regmap.h
"""

import json, csv, os, re
from collections import defaultdict, OrderedDict
from datetime import datetime

# =============================================================================
# GL843 Register Map
# =============================================================================
GL843_REG_MAP = {
    0x01: "SCAN", 0x02: "STRPIXEL", 0x03: "ENDPIXEL", 0x04: "DPIHW",
    0x05: "STRPIXEL_H", 0x06: "LPERIOD", 0x08: "DUMMY", 0x09: "DUMMY_H",
    0x0A: "MAXWD", 0x0B: "MAXWD_H", 0x0C: "CCDLMT", 0x0D: "CCDLMT_H",
    0x10: "DPISET", 0x11: "DPISET_H", 0x12: "LINCNT", 0x13: "LINCNT_H",
    0x14: "LINCNT_HH", 0x15: "LINCNT_HHH", 0x16: "STEPNO", 0x17: "STEPSEL",
    0x18: "FWDSTEP", 0x19: "BWDSTEP", 0x1A: "FASTNO", 0x1B: "FSTPSEL",
    0x1C: "SCANMOD", 0x1D: "SCANMOD_H", 0x1E: "MTRPWM", 0x1F: "FASTPWM",
    0x20: "CHSET", 0x21: "DPISET2", 0x22: "GAINR", 0x23: "GAING",
    0x24: "GAINB", 0x25: "OFFSETR", 0x26: "OFFSETG", 0x27: "OFFSETB",
    0x28: "GMMZR", 0x29: "GMMZG", 0x2A: "GMMZB", 0x2C: "DATAENB",
    0x2D: "DATAENB_H", 0x2E: "EXPR", 0x2F: "EXPG", 0x30: "EXPB",
    0x31: "EXPR_H", 0x32: "EXPG_H", 0x33: "EXPB_H", 0x34: "EXPDMY",
    0x35: "EXPDMY_H", 0x36: "TGW", 0x37: "TGW_H", 0x38: "TGMODE",
    0x39: "TGTIME", 0x3D: "MULDMYLN", 0x3E: "MULDMYLN_H", 0x3F: "STAGGER",
    0x52: "GMMFFR", 0x53: "GMMFFG", 0x54: "GMMFFB", 0x55: "GMMNRR",
    0x56: "GMMNGG", 0x57: "GMMNBB", 0x58: "RGMM_Z", 0x59: "RGMM_N",
    0x5A: "RGMM_F", 0x5E: "SHDOWN0", 0x5F: "SHDOWN1",
    0x67: "GAIN4", 0x68: "GAIN4_H", 0x69: "BITSET",
    0x6A: "MOTORCTL", 0x6B: "MOTORCTL_H", 0x6C: "MTRCUR", 0x6D: "MTRCUR_H",
    0x6E: "FASTCUR", 0x6F: "FASTCUR_H", 0x70: "HISPD", 0x71: "HISPD2",
    0x72: "HISPD3", 0x73: "HISPD4", 0x74: "DOCJAM", 0x75: "DOCJAM_H",
    0x76: "MOTMFLG", 0x77: "MOTMFLG_H", 0x78: "HISPDFLG", 0x79: "HISPDFLG_H",
    0x7A: "Z1MOD", 0x7B: "Z1MOD_H", 0x7C: "Z2MOD", 0x7D: "Z2MOD_H",
    0x7E: "RFHSET", 0x7F: "RFHSET_H", 0x80: "SCANRESET", 0x81: "MOTORENB",
    0x82: "SCANFED", 0x83: "DATAENB2", 0x84: "LAMPSTS",
    0x85: "CHKVER", 0x86: "HOMESNR", 0x87: "ADFSNR", 0x8A: "DOCSNR",
    0x8C: "ENBDRAM", 0x8D: "DRAMSEL", 0x8E: "M16DRAM",
    0x9D: "GPO0_7", 0x9E: "GPO8_15", 0x9F: "GPO16_23",
    0xA0: "GPOE0_7", 0xA1: "GPOE8_15", 0xA2: "GPOE16_23",
    0xA3: "GPI0_7", 0xA4: "GPI8_15", 0xA5: "GPI16_23",
    0xA6: "SCANCNT", 0xA7: "SCANCNT_H", 0xA8: "SCANCNT_HH",
    0xA9: "SCANFSH", 0xAA: "SHDAREA", 0xAB: "CLKSET",
    0xAC: "COMPENB", 0xAD: "TRUEGRAY", 0xAE: "CISSET", 0xAF: "DVDSET",
    0xB0: "MTRTBL", 0xB1: "MTRTBL_H",
}

# Indirect addressing registers (accessed via REG 0)
INDIRECT_REGS = {
    0x06: "CHIP_VERSION",
    0x41: "DEVICE_STATUS",   # 0xC8=ready, varies during scan
    0x42: "MOTOR_STATUS",
    0x43: "SENSOR_STATUS",   # Button + paper sensors
    0x44: "ERROR_FLAGS",
}

def reg_name(addr):
    if addr in GL843_REG_MAP:
        return GL843_REG_MAP[addr]
    if addr in INDIRECT_REGS:
        return INDIRECT_REGS[addr]
    return f"REG_0x{addr:02X}"

# =============================================================================
# Parse capture.json with response correlation
# =============================================================================
def parse_capture(json_path):
    print(f"Loading {json_path}...")
    with open(json_path, "r", encoding="utf-8") as f:
        data = json.load(f)

    # Build request frame index -> request data
    requests = {}
    # Build response frame -> (request_fn, response_value)
    responses = {}

    for pkt in data:
        layers = pkt["_source"]["layers"]
        usb = layers.get("usb", {})
        fn = int(layers["frame"]["frame.number"])
        ttype = usb.get("usb.transfer_type", "")
        if ttype != "0x02":
            continue
        addr = usb.get("usb.device_address", "")
        if str(addr) != "9":
            continue

        setup = layers.get("Setup Data", {})
        ctrl_stage = usb.get("usb.control_stage", "")

        if setup and ctrl_stage in ("0", 0):
            bmrt = int(setup.get("usb.bmRequestType", "0"), 16)
            breq = int(setup.get("usb.setup.bRequest", "0"))
            wval = int(setup.get("usb.setup.wValue", "0"), 16)
            widx = int(setup.get("usb.setup.wIndex", "0"), 16)
            wlen = int(setup.get("usb.setup.wLength", "0"), 16)
            data_out = setup.get("usb.data_fragment", "")
            requests[fn] = {
                "bmrt": bmrt, "breq": breq, "wval": wval, "widx": widx,
                "wlen": wlen, "data_out": data_out,
                "ep": usb.get("usb.endpoint_address", ""),
            }

        if ctrl_stage in ("3", 3):
            resp_layer = layers.get("usb.control.Response", "")
            request_in = usb.get("usb.request_in", "")
            req_fn = int(request_in) if request_in and request_in.isdigit() else None
            responses[fn] = {"request_in": req_fn, "resp": resp_layer}

    # Build merged packet list
    packets = []
    for fn in sorted(requests.keys()):
        req = requests[fn]
        # Find response
        resp_val = ""
        for resp_fn, resp_info in responses.items():
            if resp_info["request_in"] == fn:
                resp_val = resp_info["resp"]
                break

        direction = "OUT" if req["bmrt"] == 0x40 else "IN"
        annotation = ""
        reg_nm = ""

        # Vendor commands (bReq=12): wVal 0x83=WRITE, 0x84=READREG, 0x8C=WRITE_EXT, 0x8E=READ_EXT
        if req["breq"] == 12:
            if req["bmrt"] == 0x40 and req["wval"] == 0x83:
                ia = int(req["data_out"], 16) if req["data_out"] else 0
                annotation = f"WRITE_INDIRECT(addr=0x{ia:02X} ({reg_name(ia)}))"
            elif req["bmrt"] == 0xC0 and req["wval"] == 0x84:
                annotation = f"READ_INDIRECT â†’ 0x{resp_val}" if resp_val else "READ_INDIRECT"
                reg_nm = f"INDIR"
            elif req["bmrt"] == 0xC0 and req["wval"] == 0x8E:
                annotation = f"READ_EXT(bank=0x{req['widx']:02X}) â†’ 0x{resp_val}" if resp_val else f"READ_EXT(bank=0x{req['widx']:02X})"
                reg_nm = f"EXT_BANK_{req['widx']}"
            elif req["bmrt"] == 0x40 and req["wval"] == 0x8C:
                annotation = f"WRITE_EXT(bank=0x{req['widx']:02X})"
                reg_nm = f"EXT_BANK_{req['widx']}"
            elif req["bmrt"] == 0x40:
                annotation = f"VENDOR_WRITE(wIdx=0x{req['widx']:02X})"
                reg_nm = reg_name(req["widx"])
            elif req["bmrt"] == 0xC0:
                annotation = f"VENDOR_READ(wIdx=0x{req['widx']:02X})"
                reg_nm = reg_name(req["widx"])

        # Vendor commands (bReq=4)
        elif req["breq"] == 4:
            if req["wval"] == 0x0083:
                regs = parse_reg_block(req["data_out"])
                reg_summary = ", ".join(f"{reg_name(a)}=0x{v:02X}" for a, v in regs[:8])
                if len(regs) > 8:
                    reg_summary += f"...+{len(regs)-8}more"
                annotation = f"WRITE_REGBLOCK({reg_summary})"
            elif req["wval"] == 0x0082:
                interp = interpret_scan_cmd(req["data_out"])
                annotation = f"SCAN_CMD: {interp}"

        # Standard USB
        elif req["breq"] == 6:
            dt = {0x0100: "DEVICE", 0x0200: "CONFIGURATION", 0x0300: "STRING"}.get(req["wval"], f"0x{req['wval']:04X}")
            annotation = f"GET_DESCRIPTOR({dt})"
        elif req["breq"] == 9:
            annotation = f"SET_CONFIGURATION({req['wval']})"

        # Determine data for this packet (request or response)
        data_hex = req["data_out"]
        bulk_first = ""
        ctrl_stage_out = "0"

        p = {
            "frame": fn,
            "type": "CONTROL",
            "direction": direction,
            "endpoint": req["ep"],
            "data_len": req["wlen"],
            "bmRequestType": req["bmrt"],
            "bRequest": req["breq"],
            "wValue": req["wval"],
            "wIndex": req["widx"],
            "wLength": req["wlen"],
            "reg_name": reg_nm,
            "data_hex": data_hex,
            "resp_val": resp_val,
            "annotation": annotation,
            "ctrl_stage": ctrl_stage_out,
            "bulk_first_bytes": "",
        }
        packets.append(p)

    # Add bulk packets
    for pkt in data:
        layers = pkt["_source"]["layers"]
        usb = layers.get("usb", {})
        fn = int(layers["frame"]["frame.number"])
        ttype = usb.get("usb.transfer_type", "")
        if ttype != "0x03":
            continue
        if usb.get("usb.device_address", "") != "9":
            continue

        ep = usb.get("usb.endpoint_address", "?")
        dl = int(usb.get("usb.data_len", "0"))
        direction = "IN" if ep.startswith("0x8") else "OUT"

        # Get first bytes of bulk data
        usb_raw_str = layers.get("usb_raw", [""])[0]
        bulk_first = ""
        if usb_raw_str and len(usb_raw_str) > 56:
            raw = bytes.fromhex(usb_raw_str)
            if len(raw) > 28:
                bulk_first = raw[28:44].hex()

        p = {
            "frame": fn,
            "type": "BULK",
            "direction": direction,
            "endpoint": ep,
            "data_len": dl,
            "bmRequestType": None, "bRequest": None, "wValue": None,
            "wIndex": None, "wLength": None, "reg_name": "",
            "data_hex": "", "resp_val": "", "annotation": "",
            "ctrl_stage": "", "bulk_first_bytes": bulk_first,
        }
        packets.append(p)

    packets.sort(key=lambda x: x["frame"])
    print(f"Parsed {len(packets)} packets")
    return packets


def parse_reg_block(data_hex_str):
    parts = data_hex_str.split(":")
    regs = []
    for i in range(0, len(parts) - 1, 2):
        try:
            addr = int(parts[i], 16)
            val = int(parts[i + 1], 16)
            regs.append((addr, val))
        except (ValueError, IndexError):
            break
    return regs


def interpret_scan_cmd(data_hex):
    if not data_hex:
        return "N/A"
    parts = data_hex.split(":")
    if len(parts) < 6:
        return data_hex
    try:
        b = [int(x, 16) for x in parts[:8]]
    except ValueError:
        return data_hex
    d = "FEED" if b[0] == 0x01 else "SCAN_READ"
    size = b[4] | (b[5] << 8)
    mode = b[2]
    extra = ""
    if b[0] == 0x01 and b[2] == 0x00 and size == 0x0240:
        extra = "[START_FEED 576]"
    elif b[0] == 0x01 and b[2] == 0x00 and size == 0x3B08:
        extra = "[START_SCAN 15112]"
    elif b[0] == 0x00 and b[2] == 0x82 and size == 0x7440:
        extra = "[READ_DATA 29760]"
    elif b[0] == 0x00 and b[1] == 0x11 and b[2] == 0x82:
        extra = f"[ADF/DUPLEX_MODE]"
    return f"dir={d} mode=0x{mode:02X} size={size} {extra}"


def detect_phases(packets):
    bulk_frames = [i for i, p in enumerate(packets) if p["type"] == "BULK"]
    if not bulk_frames:
        return {"init": packets, "prescan": [], "scan": [], "postscan": []}
    first_bulk = bulk_frames[0]
    last_bulk = bulk_frames[-1]
    # Find first bReq=4 packet going backward from first bulk
    prescan_start = first_bulk
    for i in range(first_bulk - 1, -1, -1):
        if packets[i]["bRequest"] == 4:
            prescan_start = i
    # Find time gap to separate init from prescan
    for i in range(prescan_start, 0, -1):
        try:
            t1 = datetime.fromisoformat(packets[i-1].get("time_epoch", "2000-01-01T00:00:00Z").replace("Z", "+00:00"))
            t2 = datetime.fromisoformat(packets[i].get("time_epoch", "2000-01-01T00:00:00Z").replace("Z", "+00:00"))
            if (t2 - t1).total_seconds() > 0.5:
                prescan_start = i
                break
        except:
            pass
    return {
        "init": packets[:prescan_start],
        "prescan": packets[prescan_start:first_bulk],
        "scan": packets[first_bulk:last_bulk + 1],
        "postscan": packets[last_bulk + 1:],
    }


# =============================================================================
# CSV Export
# =============================================================================
def export_csv(packets, csv_path):
    fieldnames = ["frame", "phase", "type", "direction", "endpoint",
                  "data_len", "bmRequestType", "bRequest", "wValue", "wIndex",
                  "wLength", "reg_name", "data_hex", "resp_val", "annotation"]
    phases = detect_phases(packets)
    phase_map = {}
    for ph_name, ph_pkts in phases.items():
        for p in ph_pkts:
            phase_map[p["frame"]] = ph_name
    with open(csv_path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fieldnames)
        w.writeheader()
        for p in packets:
            row = {k: p.get(k, "") for k in fieldnames}
            row["phase"] = phase_map.get(p["frame"], "unknown")
            row["bmRequestType"] = f"0x{p['bmRequestType']:02X}" if p["bmRequestType"] is not None else ""
            row["wValue"] = f"0x{p['wValue']:04X}" if p["wValue"] is not None else ""
            row["wIndex"] = f"0x{p['wIndex']:04X}" if p["wIndex"] is not None else ""
            w.writerow(row)
    print(f"CSV -> {csv_path}")


# =============================================================================
# Markdown Report
# =============================================================================
def export_markdown(packets, phases, md_path):
    L = []
    def a(s=""): L.append(s)

    a("# Plustek MobileOffice D600 (GL843) USB Protocol â€” ÐŸÐ¾Ð»Ð½Ñ‹Ð¹ Ð°Ð½Ð°Ð»Ð¸Ð·")
    a()
    a("## 1. Ð˜Ð½Ñ„Ð¾Ñ€Ð¼Ð°Ñ†Ð¸Ñ Ð¾Ð± ÑƒÑÑ‚Ñ€Ð¾Ð¹ÑÑ‚Ð²Ðµ")
    a()
    a("| ÐŸÐ°Ñ€Ð°Ð¼ÐµÑ‚Ñ€ | Ð—Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ |")
    a("|----------|----------|")
    a("| ÐœÐ¾Ð´ÐµÐ»ÑŒ | Plustek MobileOffice D600 |")
    a("| USB VID/PID | 0x07B3 / 0x0C27 |")
    a("| Ð§Ð¸Ð¿ÑÐµÑ‚ | Genesys Logic GL843 |")
    a("| ÐšÐ»Ð°ÑÑ ÑƒÑÑ‚Ñ€Ð¾Ð¹ÑÑ‚Ð²Ð° | 0xFF (Vendor Specific) |")
    a("| Ð¢Ð¸Ð¿ | ADF-ÑÐºÐ°Ð½ÐµÑ€ (sheet-fed), simplex+duplex |")
    a("| ÐœÐ°ÐºÑ. DPI | 600 (Ð°Ð¿Ð¿Ð°Ñ€Ð°Ñ‚Ð½Ð¾ 1600) |")
    a("| Ð ÐµÐ¶Ð¸Ð¼Ñ‹ Ñ†Ð²ÐµÑ‚Ð° | BW, Gray, Color (colorMode=7) |")
    a("| ÐšÐ½Ð¾Ð¿ÐºÐ¸ | 1 Ñ„Ð¸Ð·Ð¸Ñ‡ÐµÑÐºÐ°Ñ (7 Ð»Ð¾Ð³Ð¸Ñ‡ÐµÑÐºÐ¸Ñ… Ñ‡ÐµÑ€ÐµÐ· GPIO) |")
    a("| Linux backend | libsane-pl84x.so |")
    a("| Windows driver | WIA (WIA7C105.dll) |")
    a()

    a("## 2. Ð¤Ð°Ð·Ñ‹ Ð¿Ñ€Ð¾Ñ‚Ð¾ÐºÐ¾Ð»Ð°")
    a()
    ph_stats = []
    for pn in ["init", "prescan", "scan", "postscan"]:
        pkts = phases.get(pn, [])
        c = sum(1 for p in pkts if p["type"] == "CONTROL")
        b = sum(1 for p in pkts if p["type"] == "BULK")
        fr = f"{pkts[0]['frame']}-{pkts[-1]['frame']}" if pkts else "N/A"
        ph_stats.append((pn, fr, len(pkts), c, b))
    a("| Ð¤Ð°Ð·Ð° | Ð¤Ñ€ÐµÐ¹Ð¼Ñ‹ | ÐŸÐ°ÐºÐµÑ‚Ð¾Ð² | Control | Bulk | ÐžÐ¿Ð¸ÑÐ°Ð½Ð¸Ðµ |")
    a("|------|--------|---------|---------|------|----------|")
    descs = {"init": "USB enumeration + polling indirect-address regs", "prescan": "Ð ÐµÐ³Ð¸ÑÑ‚Ñ€Ð¾Ð²Ñ‹Ðµ Ð±Ð»Ð¾ÐºÐ¸ + scan config", "scan": "Bulk transfer Ð¸Ð·Ð¾Ð±Ñ€Ð°Ð¶ÐµÐ½Ð¸Ñ + Ð¿Ð¾Ð»Ð»Ð¸Ð½Ð³ ÑÑ‚Ð°Ñ‚ÑƒÑÐ°", "postscan": "Ð’Ð¾Ð·Ð²Ñ€Ð°Ñ‚ Ðº idle Ð¿Ð¾Ð»Ð»Ð¸Ð½Ð³Ñƒ"}
    for pn, fr, tot, c, b in ph_stats:
        a(f"| {pn} | {fr} | {tot} | {c} | {b} | {descs[pn]} |")
    a()

    a("## 3. USB Vendor Commands")
    a()
    a("### 3.1 Control Transfer (bReq=12) â€” Ð´Ð¾ÑÑ‚ÑƒÐ¿ Ðº Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€Ð°Ð¼ GL843")
    a()
    a("| bmReqType | bReq | wValue | ÐÐ°Ð·Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ |")
    a("|-----------|------|--------|------------|")
    a("| 0x40 | 12 | 0x0083 | WRITE_REG â€” Ð·Ð°Ð¿Ð¸ÑÑŒ Ð² Ñ€ÐµÐ³.0 (ÑƒÑÑ‚Ð°Ð½Ð¾Ð²ÐºÐ° ÐºÐ¾ÑÐ²ÐµÐ½Ð½Ð¾Ð³Ð¾ Ð°Ð´Ñ€ÐµÑÐ° Ð² data[0]) |")
    a("| 0xC0 | 12 | 0x0084 | READ_REG â€” Ñ‡Ñ‚ÐµÐ½Ð¸Ðµ Ð¸Ð· Ñ€ÐµÐ³.0 (Ð²Ð¾Ð·Ð²Ñ€Ð°Ñ‰Ð°ÐµÑ‚ Ð·Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ Ð¿Ð¾ ÐºÐ¾ÑÐ²ÐµÐ½Ð½Ð¾Ð¼Ñƒ Ð°Ð´Ñ€ÐµÑÑƒ) |")
    a("| 0xC0 | 12 | 0x008E | READ_EXT â€” Ñ‡Ñ‚ÐµÐ½Ð¸Ðµ Ñ€Ð°ÑÑˆÐ¸Ñ€ÐµÐ½Ð½Ð¾Ð³Ð¾ Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€Ð° (Ð±Ð°Ð½Ðº Ð² wIndex) |")
    a("| 0x40 | 12 | 0x008C | WRITE_EXT â€” Ð·Ð°Ð¿Ð¸ÑÑŒ Ð² Ñ€Ð°ÑÑˆÐ¸Ñ€ÐµÐ½Ð½Ñ‹Ð¹ Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€ |")
    a()
    a("**ÐšÐ¾ÑÐ²ÐµÐ½Ð½Ð°Ñ Ð°Ð´Ñ€ÐµÑÐ°Ñ†Ð¸Ñ Ñ‡ÐµÑ€ÐµÐ· Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€ 0** â€” ÐºÐ»ÑŽÑ‡ÐµÐ²Ð¾Ð¹ Ð¼ÐµÑ…Ð°Ð½Ð¸Ð·Ð¼ GL843:")
    a()
    a("```")
    a("1. WRITE_REG(0, ADDR)  â€” ÑƒÑÑ‚Ð°Ð½Ð¾Ð²Ð¸Ñ‚ÑŒ ÑƒÐºÐ°Ð·Ð°Ñ‚ÐµÐ»ÑŒ Ð½Ð° Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€ ADDR")
    a("2. READ_EXT(bank=0x32) â€” Ð¿Ñ€Ð¾Ñ‡Ð¸Ñ‚Ð°Ñ‚ÑŒ ÑÑ‚Ð°Ñ‚ÑƒÑÐ½ÑƒÑŽ Ð¸Ð½Ñ„Ð¾Ñ€Ð¼Ð°Ñ†Ð¸ÑŽ (Ð²ÑÐµÐ³Ð´Ð° 0x55 Ð¿Ñ€Ð¸ online)")
    a("3. READ_REG(0)        â€” Ð¿Ñ€Ð¾Ñ‡Ð¸Ñ‚Ð°Ñ‚ÑŒ Ð·Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ Ð¿Ð¾ ÐºÐ¾ÑÐ²ÐµÐ½Ð½Ð¾Ð¼Ñƒ Ð°Ð´Ñ€ÐµÑÑƒ ADDR")
    a("```")
    a()

    a("### 3.2 Control Transfer (bReq=4) â€” ÐºÐ¾Ð¼Ð°Ð½Ð´Ñ‹ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ")
    a()
    a("| bmReqType | bReq | wValue | ÐÐ°Ð·Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ |")
    a("|-----------|------|--------|------------|")
    a("| 0x40 | 4 | 0x0083 | WRITE_REGBLOCK â€” Ð·Ð°Ð¿Ð¸ÑÑŒ Ð±Ð»Ð¾ÐºÐ° Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€Ð¾Ð² (Ð¿Ð°Ñ€Ñ‹ addr,val Ð² data) |")
    a("| 0x40 | 4 | 0x0082 | SCAN_CMD â€” 8-Ð±Ð°Ð¹Ñ‚Ð¾Ð²Ð°Ñ ÐºÐ¾Ð¼Ð°Ð½Ð´Ð° ÑƒÐ¿Ñ€Ð°Ð²Ð»ÐµÐ½Ð¸Ñ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸ÐµÐ¼ |")
    a()

    a("### 3.3 Bulk Endpoints")
    a()
    a("| Endpoint | Dir | MaxPkt | ÐÐ°Ð·Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ |")
    a("|----------|-----|--------|------------|")
    a("| 0x81 | IN | 512 | Ð”Ð°Ð½Ð½Ñ‹Ðµ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ Ð¾Ñ‚ ÑÐºÐ°Ð½ÐµÑ€Ð° |")
    a("| 0x02 | OUT | 512 | ÐšÐ¾Ð¼Ð°Ð½Ð´Ñ‹ ÑÐºÐ°Ð½ÐµÑ€Ñƒ |")
    a()

    a("## 4. ÐŸÑ€Ð¾Ñ‚Ð¾ÐºÐ¾Ð» ÐºÐ½Ð¾Ð¿ÐºÐ¸ Ð¸ Ð´Ð°Ñ‚Ñ‡Ð¸ÐºÐ¾Ð²")
    a()
    a("### 4.1 ÐŸÐ¾Ð»Ð»Ð¸Ð½Ð³-Ñ†Ð¸ÐºÐ» Ð² Ñ„Ð°Ð·Ðµ idle")
    a()
    a("Ð’ Ñ„Ð°Ð·Ðµ idle (Ð¿Ð¾ÑÐ»Ðµ Ð¸Ð½Ð¸Ñ†Ð¸Ð°Ð»Ð¸Ð·Ð°Ñ†Ð¸Ð¸) Ð´Ñ€Ð°Ð¹Ð²ÐµÑ€ Ð½ÐµÐ¿Ñ€ÐµÑ€Ñ‹Ð²Ð½Ð¾ Ð¾Ð¿Ñ€Ð°ÑˆÐ¸Ð²Ð°ÐµÑ‚ ÑÐ¾ÑÑ‚Ð¾ÑÐ½Ð¸Ðµ ÑÐºÐ°Ð½ÐµÑ€Ð°:")
    a()
    a("```")
    a("while (true) {")
    a("    gl843_write_reg(0, 0x41);       // ÑƒÑÑ‚Ð°Ð½Ð¾Ð²Ð¸Ñ‚ÑŒ ÐºÐ¾ÑÐ²ÐµÐ½Ð½Ñ‹Ð¹ Ð°Ð´Ñ€ÐµÑ = DEVICE_STATUS")
    a("    status1 = gl843_read_ext(0x32); // Ð²ÑÐµÐ³Ð´Ð° 0x55 (ÑÐºÐ°Ð½ÐµÑ€ Ð¾Ñ‚Ð²ÐµÑ‡Ð°ÐµÑ‚)")
    a("    status2 = gl843_read_reg(0);    // 0xC8 = Ð³Ð¾Ñ‚Ð¾Ð², Ð±ÐµÐ· Ð±ÑƒÐ¼Ð°Ð³Ð¸, ÐºÐ½Ð¾Ð¿ÐºÐ° Ð½Ðµ Ð½Ð°Ð¶Ð°Ñ‚Ð°")
    a("    // status2 Ð±Ð¸Ñ‚Ñ‹:")
    a("    //   0xC8 = IDLE (Ð½ÐµÑ‚ Ð´Ð¾ÐºÑƒÐ¼ÐµÐ½Ñ‚Ð°, ÐºÐ½Ð¾Ð¿ÐºÐ° Ð½Ðµ Ð½Ð°Ð¶Ð°Ñ‚Ð°)")
    a("    //   0xC0 = Ð´Ð¾ÐºÑƒÐ¼ÐµÐ½Ñ‚ Ð¾Ð±Ð½Ð°Ñ€ÑƒÐ¶ÐµÐ½?")
    a("    //   0x00 = Ð°ÐºÑ‚Ð¸Ð²Ð½Ð¾Ðµ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ðµ")
    a("    //   0xA2 = Ð·Ð°Ð²ÐµÑ€ÑˆÐµÐ½Ð¸Ðµ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ")
    a("    sleep(100ms);")
    a("}")
    a("```")
    a()
    a("### 4.2 ÐšÐ¾ÑÐ²ÐµÐ½Ð½Ñ‹Ðµ Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€Ñ‹ (Ð´Ð¾ÑÑ‚ÑƒÐ¿ Ñ‡ÐµÑ€ÐµÐ· REG 0)")
    a()
    a("| ÐÐ´Ñ€ÐµÑ | ÐÐ°Ð·Ð²Ð°Ð½Ð¸Ðµ | Ð—Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ idle | ÐžÐ¿Ð¸ÑÐ°Ð½Ð¸Ðµ |")
    a("|-------|----------|---------------|----------|")
    a("| 0x06 | CHIP_VERSION | 0x18 | Ð’ÐµÑ€ÑÐ¸Ñ Ñ‡Ð¸Ð¿Ð°/ÑÑ‚Ð°Ñ‚ÑƒÑ Ð¸Ð½Ð¸Ñ†Ð¸Ð°Ð»Ð¸Ð·Ð°Ñ†Ð¸Ð¸ |")
    a("| 0x41 | DEVICE_STATUS | 0xC8 | ÐžÑÐ½Ð¾Ð²Ð½Ð¾Ð¹ ÑÑ‚Ð°Ñ‚ÑƒÑ: Ð±Ð¸Ñ‚ 7=1 ready, Ð±Ð¸Ñ‚ 3=1 no paper? |")
    a("| 0x42 | MOTOR_STATUS | â€” | Ð¡Ñ‚Ð°Ñ‚ÑƒÑ Ð¼Ð¾Ñ‚Ð¾Ñ€Ð° |")
    a("| 0x43 | SENSOR_STATUS | â€” | Ð”Ð°Ñ‚Ñ‡Ð¸ÐºÐ¸ Ð±ÑƒÐ¼Ð°Ð³Ð¸ + ÐºÐ½Ð¾Ð¿ÐºÐ° |")
    a()
    a("### 4.3 Ð”Ð°Ñ‚Ñ‡Ð¸ÐºÐ¸ Ð¸ GPIO")
    a()
    a("ÐšÐ½Ð¾Ð¿ÐºÐ° ÑÐºÐ°Ð½ÐµÑ€Ð° Ð¿Ð¾Ð´ÐºÐ»ÑŽÑ‡ÐµÐ½Ð° Ðº GPIO Ð¿Ð¸Ð½Ð°Ð¼ GL843. Ð¡Ð¾Ð³Ð»Ð°ÑÐ½Ð¾ `.reg` Ñ„Ð°Ð¹Ð»Ñƒ:")
    a("- `BUTTONS = 7` (7 Ð»Ð¾Ð³Ð¸Ñ‡ÐµÑÐºÐ¸Ñ… ÐºÐ½Ð¾Ð¿Ð¾Ðº)")
    a("- `BUTTONID = 12,40,4,8,32,64,96` (Ð±Ð¸Ñ‚Ð¾Ð²Ñ‹Ðµ Ð¼Ð°ÑÐºÐ¸ ÐºÐ½Ð¾Ð¿Ð¾Ðº)")
    a()
    a("Ð ÐµÐ³Ð¸ÑÑ‚Ñ€Ñ‹ GPIO (Ð¿Ñ€ÑÐ¼Ð¾Ð¹ Ð´Ð¾ÑÑ‚ÑƒÐ¿, Ð½Ðµ ÐºÐ¾ÑÐ²ÐµÐ½Ð½Ñ‹Ð¹):")
    a("| Ð ÐµÐ³Ð¸ÑÑ‚Ñ€ | ÐÐ´Ñ€ÐµÑ | ÐÐ°Ð·Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ |")
    a("|---------|-------|------------|")
    a("| GPI0_7 | 0xA3 | Ð’Ñ…Ð¾Ð´Ð½Ñ‹Ðµ Ð¿Ð¸Ð½Ñ‹ 0-7 (ÐºÐ½Ð¾Ð¿ÐºÐ° + Ð´Ð°Ñ‚Ñ‡Ð¸ÐºÐ¸?) |")
    a("| GPI8_15 | 0xA4 | Ð’Ñ…Ð¾Ð´Ð½Ñ‹Ðµ Ð¿Ð¸Ð½Ñ‹ 8-15 |")
    a("| GPO0_7 | 0x9D | Ð’Ñ‹Ñ…Ð¾Ð´Ð½Ñ‹Ðµ Ð¿Ð¸Ð½Ñ‹ 0-7 (LED, motor enable) |")
    a("| GPOE0_7 | 0xA0 | Output enable Ð´Ð»Ñ Ð¿Ð¸Ð½Ð¾Ð² 0-7 |")
    a()
    a("**Ð’Ð°Ð¶Ð½Ð¾:** Ð² Ð´Ð°Ð½Ð½Ð¾Ð¼ Ð·Ð°Ñ…Ð²Ð°Ñ‚Ðµ Ð½ÐµÑ‚ Ð¿Ñ€ÑÐ¼Ñ‹Ñ… Ñ‡Ñ‚ÐµÐ½Ð¸Ð¹ GPIO â€” Ð´Ð°Ñ‚Ñ‡Ð¸ÐºÐ¸ Ñ‡Ð¸Ñ‚Ð°ÑŽÑ‚ÑÑ Ñ‡ÐµÑ€ÐµÐ· ÐºÐ¾ÑÐ²ÐµÐ½Ð½ÑƒÑŽ Ð°Ð´Ñ€ÐµÑÐ°Ñ†Ð¸ÑŽ (READ_INDIRECT).")
    a()

    a("## 5. ÐŸÑ€Ð¾Ñ‚Ð¾ÐºÐ¾Ð» Ð¿Ð¾Ð´Ð°Ñ‡Ð¸ Ð±ÑƒÐ¼Ð°Ð³Ð¸ (paper feeding)")
    a()
    a("### 5.1 ÐŸÐ¾ÑÐ»ÐµÐ´Ð¾Ð²Ð°Ñ‚ÐµÐ»ÑŒÐ½Ð¾ÑÑ‚ÑŒ Â«Ð¿Ñ€Ð¸ÐºÑƒÑÑ‹Ð²Ð°Ð½Ð¸ÑÂ» (paper bite)")
    a()
    a("ÐšÐ¾Ð³Ð´Ð° Ð¿Ð¾Ð»ÑŒÐ·Ð¾Ð²Ð°Ñ‚ÐµÐ»ÑŒ Ð²ÑÑ‚Ð°Ð²Ð»ÑÐµÑ‚ Ð´Ð¾ÐºÑƒÐ¼ÐµÐ½Ñ‚, ÑÐºÐ°Ð½ÐµÑ€ Ð´ÐµÑ‚ÐµÐºÑ‚Ð¸Ñ€ÑƒÐµÑ‚ ÐµÐ³Ð¾ Ð¸ Ð´ÐµÐ»Ð°ÐµÑ‚ ÐºÐ¾Ñ€Ð¾Ñ‚ÐºÑƒÑŽ Ð¿Ñ€Ð¾Ñ‚ÑÐ¶ÐºÑƒ:")
    a()
    a("```")
    a("// 1. Ð¡ÐµÐ½ÑÐ¾Ñ€ Ð´Ð¾ÐºÑƒÐ¼ÐµÐ½Ñ‚Ð° (ÐºÐ¾ÑÐ²ÐµÐ½Ð½Ñ‹Ð¹ Ð°Ð´Ñ€ÐµÑ 0x43) Ð¼ÐµÐ½ÑÐµÑ‚ ÑÐ¾ÑÑ‚Ð¾ÑÐ½Ð¸Ðµ")
    a("// 2. Ð”Ñ€Ð°Ð¹Ð²ÐµÑ€ Ð¾Ñ‚Ð¿Ñ€Ð°Ð²Ð»ÑÐµÑ‚ ÐºÐ¾Ð¼Ð°Ð½Ð´Ñƒ FEED:")
    a("gl843_scan_cmd({0x01, 0x00, 0x00, 0x00, 0x40, 0x02, 0x00, 0x00});")
    a("//    direction=0x01 (FEED), size=0x0240=576 ÑˆÐ°Ð³Ð¾Ð² Ð¼Ð¾Ñ‚Ð¾Ñ€Ð°")
    a("// 3. ÐœÐ¾Ñ‚Ð¾Ñ€ Ð¿Ñ€Ð¾Ñ‚ÑÐ³Ð¸Ð²Ð°ÐµÑ‚ Ð±ÑƒÐ¼Ð°Ð³Ñƒ Ð½Ð° Ð½ÐµÑÐºÐ¾Ð»ÑŒÐºÐ¾ Ð¼Ð¼")
    a("// 4. Ð¡ÐºÐ°Ð½ÐµÑ€ Ð¶Ð´ÐµÑ‚ Ð½Ð°Ð¶Ð°Ñ‚Ð¸Ñ ÐºÐ½Ð¾Ð¿ÐºÐ¸")
    a("```")
    a()

    a("## 6. ÐŸÑ€Ð¾Ñ‚Ð¾ÐºÐ¾Ð» ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ (simplex)")
    a()
    a("### 6.1 Pre-scan ÐºÐ¾Ð½Ñ„Ð¸Ð³ÑƒÑ€Ð°Ñ†Ð¸Ñ (Ñ„Ð°Ð·Ð° prescan)")
    a()
    a("16 ÐºÐ¾Ð¼Ð°Ð½Ð´ bReq=4 (WRITE_REGBLOCK + SCAN_CMD), Ð½Ð°ÑÑ‚Ñ€Ð°Ð¸Ð²Ð°ÑŽÑ‰Ð¸Ñ… Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€Ñ‹ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ:")
    a()
    prescan = phases.get("prescan", [])
    a("| Ð¤Ñ€ÐµÐ¹Ð¼ | ÐšÐ¾Ð¼Ð°Ð½Ð´Ð° | Ð”ÐµÑ‚Ð°Ð»Ð¸ |")
    a("|-------|---------|--------|")
    for p in prescan:
        if p["bRequest"] == 4 and p["annotation"]:
            a(f"| {p['frame']} | {p['annotation'][:100]} | |")
    a()

    a("### 6.2 ÐžÑÐ½Ð¾Ð²Ð½Ñ‹Ðµ SCAN_CMD Ð² Ñ„Ð°Ð·Ðµ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ")
    a()
    a("| Ð¤Ñ€ÐµÐ¹Ð¼ | ÐšÐ¾Ð¼Ð°Ð½Ð´Ð° | Ð˜Ð½Ñ‚ÐµÑ€Ð¿Ñ€ÐµÑ‚Ð°Ñ†Ð¸Ñ |")
    a("|-------|---------|---------------|")
    scan = phases.get("scan", [])
    scan_cmds_shown = set()
    for p in scan:
        if p["bRequest"] == 4 and p["wValue"] == 0x0082:
            key = p["data_hex"]
            if key not in scan_cmds_shown:
                scan_cmds_shown.add(key)
                a(f"| {p['frame']} | SCAN_CMD | {interpret_scan_cmd(key)} |")
    a()

    a("### 6.3 Bulk-Ð´Ð°Ð½Ð½Ñ‹Ðµ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ")
    a()
    bulk_in = [p for p in scan if p["type"] == "BULK" and p["direction"] == "IN" and p["data_len"] > 0]
    total = sum(p["data_len"] for p in bulk_in)
    a(f"**Ð’ÑÐµÐ³Ð¾:** {len(bulk_in)} Ð¿Ð°ÐºÐµÑ‚Ð¾Ð², {total} Ð±Ð°Ð¹Ñ‚ ({total/1024:.0f} KB)")
    a()
    sizes = defaultdict(int)
    for p in bulk_in:
        sizes[p["data_len"]] += 1
    a("| Ð Ð°Ð·Ð¼ÐµÑ€ | ÐšÐ¾Ð»-Ð²Ð¾ | Ð¡Ð¾Ð´ÐµÑ€Ð¶Ð¸Ð¼Ð¾Ðµ |")
    a("|--------|--------|------------|")
    for sz, cnt in sorted(sizes.items()):
        desc = {29696: "Ð‘Ð»Ð¾Ðº Ð´Ð°Ð½Ð½Ñ‹Ñ… ÑÑ‚Ñ€Ð¾ÐºÐ¸ (Ð¿Ð¾Ð»Ð½Ð°Ñ ÑÑ‚Ñ€Ð¾ÐºÐ° ~5104 Ð¿Ð¸ÐºÑ Ã— RGB Ã— 2 Ð±Ð°Ð¹Ñ‚?)",
                 18432: "Ð‘Ð»Ð¾Ðº Ð´Ð°Ð½Ð½Ñ‹Ñ… (Ñ‡Ð°ÑÑ‚Ð¸Ñ‡Ð½Ð°Ñ ÑÑ‚Ñ€Ð¾ÐºÐ°)",
                 64: "Ð¡Ñ‚Ð°Ñ‚ÑƒÑÐ½Ñ‹Ð¹ Ð±Ð»Ð¾Ðº",
                 168: "Ð¡Ñ‚Ð°Ñ‚ÑƒÑÐ½Ñ‹Ð¹ Ð±Ð»Ð¾Ðº"}.get(sz, "ÐÐµÐ¸Ð·Ð²ÐµÑÑ‚Ð½Ð¾")
        a(f"| {sz} | {cnt} | {desc} |")
    a()

    a("### 6.4 ÐŸÐ¾Ð»Ð»Ð¸Ð½Ð³ ÑÑ‚Ð°Ñ‚ÑƒÑÐ° Ð²Ð¾ Ð²Ñ€ÐµÐ¼Ñ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ")
    a()
    a("Ð’Ð¾ Ð²Ñ€ÐµÐ¼Ñ Ñ„Ð°Ð·Ñ‹ scan Ð´Ñ€Ð°Ð¹Ð²ÐµÑ€ Ð¼ÐµÐ½ÑÐµÑ‚ ÐºÐ¾ÑÐ²ÐµÐ½Ð½Ñ‹Ð¹ Ð°Ð´Ñ€ÐµÑ Ð½Ð° 0x20 Ð¸ Ð¿Ð¾Ð»Ð»Ð¸Ñ‚ READ_REG(0):")
    a()
    # Collect READ_INDIRECT values during scan
    scan_indirect = defaultdict(list)
    for p in scan:
        if p["annotation"] and "READ_INDIRECT" in p["annotation"] and p["resp_val"]:
            scan_indirect[p["resp_val"]].append(p["frame"])
    a("| Ð—Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ | ÐšÐ¾Ð»-Ð²Ð¾ | Ð’ÐµÑ€Ð¾ÑÑ‚Ð½Ð°Ñ Ð¸Ð½Ñ‚ÐµÑ€Ð¿Ñ€ÐµÑ‚Ð°Ñ†Ð¸Ñ |")
    a("|----------|--------|--------------------------|")
    interpretations = {
        "00": "Ð¡ÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ðµ Ð½Ðµ Ð½Ð°Ñ‡Ð°Ñ‚Ð¾ / ÑÐ±Ñ€Ð¾Ñ",
        "17": "ÐžÐ¶Ð¸Ð´Ð°Ð½Ð¸Ðµ / Ð¼Ð¾Ñ‚Ð¾Ñ€ Ð·Ð°Ð¿ÑƒÑ‰ÐµÐ½?",
        "22": "ÐŸÐµÑ€ÐµÐ´Ð°Ñ‡Ð° Ð´Ð°Ð½Ð½Ñ‹Ñ…",
        "30": "Ð¡ÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ðµ ÑÑ‚Ñ€Ð¾ÐºÐ¸",
        "a2": "Ð—Ð°Ð²ÐµÑ€ÑˆÐµÐ½Ð¸Ðµ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ",
        "c0": "Ð“Ð¾Ñ‚Ð¾Ð² Ðº ÑÐ»ÐµÐ´ÑƒÑŽÑ‰ÐµÐ¹ ÑÑ‚Ñ€Ð¾ÐºÐµ",
        "c4": "Ð”Ð¾ÐºÑƒÐ¼ÐµÐ½Ñ‚ Ð¿Ñ€Ð¸ÑÑƒÑ‚ÑÑ‚Ð²ÑƒÐµÑ‚",
        "e0": "ÐžÑˆÐ¸Ð±ÐºÐ° / ÐºÐ¾Ð½ÐµÑ† Ð´Ð¾ÐºÑƒÐ¼ÐµÐ½Ñ‚Ð°",
    }
    for val in sorted(scan_indirect.keys(), key=lambda x: len(scan_indirect[x]), reverse=True):
        cnt = len(scan_indirect[val])
        interp = interpretations.get(val, "ÐÐµÐ¸Ð·Ð²ÐµÑÑ‚Ð½Ð¾")
        a(f"| 0x{val} | {cnt} | {interp} |")
    a()

    a("## 7. GL843 Register Map")
    a()
    a("| ÐÐ´Ñ€ÐµÑ | Ð˜Ð¼Ñ | ÐžÐ¿Ð¸ÑÐ°Ð½Ð¸Ðµ |")
    a("|-------|-----|----------|")
    for addr in sorted(GL843_REG_MAP.keys()):
        name = GL843_REG_MAP[addr]
        desc = {
            0x01: "Ð£Ð¿Ñ€Ð°Ð²Ð»ÐµÐ½Ð¸Ðµ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸ÐµÐ¼ (bit0=start, bit1=reset)",
            0x02: "ÐÐ°Ñ‡Ð°Ð»ÑŒÐ½Ñ‹Ð¹ Ð¿Ð¸ÐºÑÐµÐ»ÑŒ",
            0x04: "ÐÐ¿Ð¿Ð°Ñ€Ð°Ñ‚Ð½Ð¾Ðµ DPI (base=1600)",
            0x06: "ÐŸÐµÑ€Ð¸Ð¾Ð´ ÑÑ‚Ñ€Ð¾ÐºÐ¸ (LPERIOD)",
            0x10: "DPI Ð½Ð°ÑÑ‚Ñ€Ð¾Ð¹ÐºÐ° (Ð´ÐµÐ»Ð¸Ñ‚ÐµÐ»ÑŒ Ð¾Ñ‚ base)",
            0x12: "Ð¡Ñ‡Ñ‘Ñ‚Ñ‡Ð¸Ðº ÑÑ‚Ñ€Ð¾Ðº (4 Ð±Ð°Ð¹Ñ‚Ð°: 0x12-0x15)",
            0x16: "Ð¨Ð°Ð³Ð¾Ð² Ð¼Ð¾Ñ‚Ð¾Ñ€Ð° Ð½Ð° ÑÑ‚Ñ€Ð¾ÐºÑƒ",
            0x17: "Ð’Ñ‹Ð±Ð¾Ñ€ ÑˆÐ°Ð³Ð°/Ñ€ÐµÐ¶Ð¸Ð¼ Ð¼Ð¾Ñ‚Ð¾Ñ€Ð°",
            0x18: "Ð¨Ð°Ð³Ð¾Ð² Ð²Ð¿ÐµÑ€Ñ‘Ð´ (low byte)",
            0x19: "Ð¨Ð°Ð³Ð¾Ð² Ð½Ð°Ð·Ð°Ð´",
            0x1A: "Ð¨Ð°Ð³Ð¾Ð² Ð±Ñ‹ÑÑ‚Ñ€Ð¾Ð¹ Ð¿Ð¾Ð´Ð°Ñ‡Ð¸",
            0x1C: "Ð ÐµÐ¶Ð¸Ð¼ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ (Ð¼Ð¾Ð½Ð¾/Ñ†Ð²ÐµÑ‚/lineart)",
            0x1E: "Motor PWM",
            0x20: "ÐÐ°ÑÑ‚Ñ€Ð¾Ð¹ÐºÐ° ÐºÐ°Ð½Ð°Ð»Ð¾Ð² (1=Ð¼Ð¾Ð½Ð¾, 3=RGB)",
            0x22: "Red ÑƒÑÐ¸Ð»ÐµÐ½Ð¸Ðµ",
            0x2E: "Red ÑÐºÑÐ¿Ð¾Ð·Ð¸Ñ†Ð¸Ñ",
            0x38: "TG mode (AFE timing)",
            0x3F: "Stagger Ð»Ð¸Ð½Ð¸Ð¹",
            0x67: "Ð£ÑÐ¸Ð»ÐµÐ½Ð¸Ðµ ÑÐµÐ½ÑÐ¾Ñ€Ð°",
            0x6C: "Ð¢Ð¾Ðº Ð¼Ð¾Ñ‚Ð¾Ñ€Ð°",
            0x70: "High-speed Ð½Ð°ÑÑ‚Ñ€Ð¾Ð¹ÐºÐ°",
            0x74: "Ð”ÐµÑ‚ÐµÐºÑ‚Ð¾Ñ€ Ð·Ð°Ð¼ÑÑ‚Ð¸Ñ",
            0x76: "Ð¤Ð»Ð°Ð³ Ð¼Ð¾Ñ‚Ð¾Ñ€Ð°",
            0x7A: "Z1 modifier",
            0x80: "Ð¡Ð±Ñ€Ð¾Ñ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ / Ð»Ð°Ð¼Ð¿Ð°",
            0x81: "Ð’ÐºÐ»ÑŽÑ‡ÐµÐ½Ð¸Ðµ Ð¼Ð¾Ñ‚Ð¾Ñ€Ð°",
            0x82: "Ð£Ð¿Ñ€Ð°Ð²Ð»ÐµÐ½Ð¸Ðµ Ð¿Ð¾Ð´Ð°Ñ‡ÐµÐ¹",
            0x84: "Ð¡Ñ‚Ð°Ñ‚ÑƒÑ Ð»Ð°Ð¼Ð¿Ñ‹",
            0x86: "Ð”Ð°Ñ‚Ñ‡Ð¸Ðº home",
            0x87: "Ð”Ð°Ñ‚Ñ‡Ð¸Ðº ADF",
            0x8A: "Ð”Ð°Ñ‚Ñ‡Ð¸Ðº Ð´Ð¾ÐºÑƒÐ¼ÐµÐ½Ñ‚Ð°",
            0x8C: "Ð’ÐºÐ»ÑŽÑ‡ÐµÐ½Ð¸Ðµ DRAM",
            0xA6: "Ð¡Ñ‡Ñ‘Ñ‚Ñ‡Ð¸Ðº ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ð¹",
            0xA9: "Ð¡Ñ‚Ð°Ñ‚ÑƒÑ Ð·Ð°Ð²ÐµÑ€ÑˆÐµÐ½Ð¸Ñ ÑÐºÐ°Ð½Ð°",
            0xAB: "Ð¡Ð¸ÑÑ‚ÐµÐ¼Ð½Ñ‹Ð¹ ÐºÐ»Ð¾Ðº",
            0x9D: "GPIO Ð²Ñ‹Ñ…Ð¾Ð´Ñ‹ 0-7",
            0x9E: "GPIO Ð²Ñ‹Ñ…Ð¾Ð´Ñ‹ 8-15",
            0xA0: "GPIO output enable 0-7",
            0xA3: "GPIO Ð²Ñ…Ð¾Ð´Ñ‹ 0-7 (ÐºÐ½Ð¾Ð¿ÐºÐ° + Ð´Ð°Ñ‚Ñ‡Ð¸ÐºÐ¸)",
        }.get(addr, "")
        a(f"| 0x{addr:02X} | {name} | {desc} |")
    a()

    a("## 8. ÐŸÐ¾Ð»Ð½Ð°Ñ Ð¿Ð¾ÑÐ»ÐµÐ´Ð¾Ð²Ð°Ñ‚ÐµÐ»ÑŒÐ½Ð¾ÑÑ‚ÑŒ ÑÐ¸Ð¼Ð¿Ð»ÐµÐºÑ-ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ")
    a()
    a("### Ð¨Ð°Ð³ 1: Ð˜Ð½Ð¸Ñ†Ð¸Ð°Ð»Ð¸Ð·Ð°Ñ†Ð¸Ñ (USB enumeration)")
    a("```c")
    a("// Ð¡Ñ‚Ð°Ð½Ð´Ð°Ñ€Ñ‚Ð½Ð°Ñ USB ÑÐ½ÑƒÐ¼ÐµÑ€Ð°Ñ†Ð¸Ñ (GET_DESCRIPTOR, SET_CONFIGURATION)")
    a("// Ð—Ð°Ñ‚ÐµÐ¼ Ð¿Ð¾Ð»Ð»Ð¸Ð½Ð³: WRITE_REG(0, 0x41) â†’ READ_EXT(0x32) â†’ READ_REG(0)")
    a("// ÐžÐ¶Ð¸Ð´Ð°ÐµÐ¼ 0xC8 (scanner ready)")
    a("```")
    a()
    a("### Ð¨Ð°Ð³ 2: ÐžÐ±Ð½Ð°Ñ€ÑƒÐ¶ÐµÐ½Ð¸Ðµ Ð±ÑƒÐ¼Ð°Ð³Ð¸")
    a("```c")
    a("// ÐŸÑ€Ð¸ Ð²ÑÑ‚Ð°Ð²ÐºÐµ Ð´Ð¾ÐºÑƒÐ¼ÐµÐ½Ñ‚Ð° READ_REG(0) Ð¼ÐµÐ½ÑÐµÑ‚ÑÑ Ñ 0xC8 Ð½Ð° Ð´Ñ€ÑƒÐ³Ð¾Ðµ Ð·Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ")
    a("// Ð”Ñ€Ð°Ð¹Ð²ÐµÑ€ Ð¾Ñ‚Ð¿Ñ€Ð°Ð²Ð»ÑÐµÑ‚ SCAN_CMD FEED Ð´Ð»Ñ Â«Ð¿Ñ€Ð¸ÐºÑƒÑÑ‹Ð²Ð°Ð½Ð¸ÑÂ»")
    a("gl843_scan_cmd((uint8_t[]){0x01,0x00,0x00,0x00,0x40,0x02,0x00,0x00});")
    a("```")
    a()
    a("### Ð¨Ð°Ð³ 3: ÐšÐ¾Ð½Ñ„Ð¸Ð³ÑƒÑ€Ð°Ñ†Ð¸Ñ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ (pre-scan)")
    a("```c")
    a("// Ð—Ð°Ð¿Ð¸ÑÑŒ Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€Ð¾Ð²Ñ‹Ñ… Ð±Ð»Ð¾ÐºÐ¾Ð² Ñ‡ÐµÑ€ÐµÐ· WRITE_REGBLOCK (bReq=4, wVal=0x0083)")
    a("// ÐžÑÐ½Ð¾Ð²Ð½Ñ‹Ðµ Ð¿Ð°Ñ€Ð°Ð¼ÐµÑ‚Ñ€Ñ‹: DPI, ÑˆÐ¸Ñ€Ð¸Ð½Ð°, Ð¼Ð¾Ñ‚Ð¾Ñ€, ÑÐºÑÐ¿Ð¾Ð·Ð¸Ñ†Ð¸Ñ, ÑƒÑÐ¸Ð»ÐµÐ½Ð¸Ðµ")
    a("// Ð—Ð°Ñ‚ÐµÐ¼ SCAN_CMD START_SCAN:")
    a("gl843_scan_cmd((uint8_t[]){0x01,0x00,0x00,0x00,0x08,0x3B,0x00,0x00});")
    a("```")
    a()
    a("### Ð¨Ð°Ð³ 4: Ð§Ñ‚ÐµÐ½Ð¸Ðµ Ð´Ð°Ð½Ð½Ñ‹Ñ… (Ñ†Ð¸ÐºÐ»Ð¸Ñ‡ÐµÑÐºÐ¸)")
    a("```c")
    a("while (scanning) {")
    a("    // 1. Ð—Ð°Ð¿Ñ€Ð¾ÑÐ¸Ñ‚ÑŒ Ð´Ð°Ð½Ð½Ñ‹Ðµ Ñ‡ÐµÑ€ÐµÐ· SCAN_CMD READ:")
    a("    gl843_scan_cmd((uint8_t[]){0x00,0x00,0x82,0x00,0x40,0x74,0x00,0x00});")
    a("    // 2. ÐŸÑ€Ð¾Ñ‡Ð¸Ñ‚Ð°Ñ‚ÑŒ bulk Ð´Ð°Ð½Ð½Ñ‹Ðµ Ñ EP 0x81 (29696 Ð±Ð°Ð¹Ñ‚ Ð½Ð° ÑÑ‚Ñ€Ð¾ÐºÑƒ)")
    a("    gl843_read_bulk(buf, 29696, &bytes);")
    a("    // 3. ÐŸÐ¾Ð»Ð»Ð¸Ð½Ð³ ÑÑ‚Ð°Ñ‚ÑƒÑÐ°:")
    a("    gl843_write_reg(0, 0x41);")
    a("    gl843_read_ext(0x20);  // Ð±Ð°Ð½Ðº Ð¼ÐµÐ½ÑÐµÑ‚ÑÑ Ð½Ð° 0x20 Ð¿Ñ€Ð¸ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ð¸")
    a("    status = gl843_read_reg(0);")
    a("    if (status == 0xA2) break; // ÐºÐ¾Ð½ÐµÑ† ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ")
    a("}")
    a("```")
    a()
    a("### Ð¨Ð°Ð³ 5: Ð—Ð°Ð²ÐµÑ€ÑˆÐµÐ½Ð¸Ðµ")
    a("```c")
    a("gl843_scan_cmd((uint8_t[]){0x00,0x00,0x82,0x00,0xA8,0x48,0x00,0x00});")
    a("// Ð’Ð¾Ð·Ð²Ñ€Ð°Ñ‚ Ðº idle Ð¿Ð¾Ð»Ð»Ð¸Ð½Ð³Ñƒ")
    a("```")
    a()

    a("## 9. ESP32-S3 Implementation Notes")
    a()
    a("ÐŸÑ€Ð¸Ð¼ÐµÑ€ Ñ€ÐµÐ°Ð»Ð¸Ð·Ð°Ñ†Ð¸Ð¸ Ð´Ð»Ñ ESP-IDF USB Host API:")
    a()
    a("```c")
    a("// gl843_write_reg â€” Ð·Ð°Ð¿Ð¸ÑÑŒ Ð² Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€ 0 (ÑƒÑÑ‚Ð°Ð½Ð¾Ð²ÐºÐ° ÐºÐ¾ÑÐ²ÐµÐ½Ð½Ð¾Ð³Ð¾ Ð°Ð´Ñ€ÐµÑÐ°)")
    a("esp_err_t gl843_write_reg(uint8_t value) {")
    a("    usb_ctrl_req_t req = {")
    a("        .bmRequestType = 0x40,")
    a("        .bRequest = 0x0C,")
    a("        .wValue = 0x0083,")
    a("        .wIndex = 0x0000,")
    a("        .wLength = 1,")
    a("    };")
    a("    return usb_host_control_transfer(dev_hdl, &req, &value, NULL);")
    a("}")
    a("")
    a("// gl843_read_reg â€” Ñ‡Ñ‚ÐµÐ½Ð¸Ðµ Ð¸Ð· Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€Ð° 0 (Ð²Ð¾Ð·Ð²Ñ€Ð°Ñ‰Ð°ÐµÑ‚ Ð·Ð½Ð°Ñ‡ÐµÐ½Ð¸Ðµ Ð¿Ð¾ ÐºÐ¾ÑÐ². Ð°Ð´Ñ€ÐµÑÑƒ)")
    a("esp_err_t gl843_read_reg(uint8_t *value) {")
    a("    usb_ctrl_req_t req = {")
    a("        .bmRequestType = 0xC0,")
    a("        .bRequest = 0x0C,")
    a("        .wValue = 0x0084,")
    a("        .wIndex = 0x0000,")
    a("        .wLength = 1,")
    a("    };")
    a("    return usb_host_control_transfer(dev_hdl, &req, NULL, value);")
    a("}")
    a("")
    a("// gl843_read_ext â€” Ñ‡Ñ‚ÐµÐ½Ð¸Ðµ Ñ€Ð°ÑÑˆÐ¸Ñ€ÐµÐ½Ð½Ð¾Ð³Ð¾ Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€Ð° (Ð±Ð°Ð½Ðº Ð² bank_addr)")
    a("esp_err_t gl843_read_ext(uint16_t bank_addr, uint8_t *value) {")
    a("    usb_ctrl_req_t req = {")
    a("        .bmRequestType = 0xC0,")
    a("        .bRequest = 0x0C,")
    a("        .wValue = 0x008E,")
    a("        .wIndex = bank_addr,")
    a("        .wLength = 1,")
    a("    };")
    a("    return usb_host_control_transfer(dev_hdl, &req, NULL, value);")
    a("}")
    a("")
    a("// gl843_write_regblock â€” Ð·Ð°Ð¿Ð¸ÑÑŒ Ð±Ð»Ð¾ÐºÐ° Ñ€ÐµÐ³Ð¸ÑÑ‚Ñ€Ð¾Ð² (Ð¿Ð°Ñ€Ñ‹ addr,val)")
    a("esp_err_t gl843_write_regblock(const uint8_t *data, size_t len) {")
    a("    usb_ctrl_req_t req = {")
    a("        .bmRequestType = 0x40,")
    a("        .bRequest = 0x04,")
    a("        .wValue = 0x0083,")
    a("        .wIndex = 0x0000,")
    a("        .wLength = len,")
    a("    };")
    a("    return usb_host_control_transfer(dev_hdl, &req, (uint8_t*)data, NULL);")
    a("}")
    a("")
    a("// gl843_scan_cmd â€” Ð¾Ñ‚Ð¿Ñ€Ð°Ð²ÐºÐ° ÐºÐ¾Ð¼Ð°Ð½Ð´Ñ‹ ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ")
    a("esp_err_t gl843_scan_cmd(const uint8_t cmd[8]) {")
    a("    usb_ctrl_req_t req = {")
    a("        .bmRequestType = 0x40,")
    a("        .bRequest = 0x04,")
    a("        .wValue = 0x0082,")
    a("        .wIndex = 0x0000,")
    a("        .wLength = 8,")
    a("    };")
    a("    return usb_host_control_transfer(dev_hdl, &req, (uint8_t*)cmd, NULL);")
    a("}")
    a("")
    a("// gl843_read_bulk â€” Ñ‡Ñ‚ÐµÐ½Ð¸Ðµ Ð´Ð°Ð½Ð½Ñ‹Ñ… ÑÐºÐ°Ð½Ð¸Ñ€Ð¾Ð²Ð°Ð½Ð¸Ñ (ISP data)")
    a("esp_err_t gl843_read_bulk(uint8_t *buf, size_t len, size_t *transferred) {")
    a("    return usb_host_bulk_transfer(dev_hdl, 0x81, buf, len, transferred, 1000);")
    a("}")
    a("")
    a("// gl843_poll_status â€” Ð¿Ð¾Ð»Ð½Ñ‹Ð¹ Ñ†Ð¸ÐºÐ» Ð¿Ð¾Ð»Ð»Ð¸Ð½Ð³Ð°")
    a("esp_err_t gl843_poll_status(uint8_t indirect_addr, uint8_t *status) {")
    a("    ESP_RETURN_ON_ERROR(gl843_write_reg(indirect_addr), __func__, \"write_reg\");")
    a("    uint8_t dummy;")
    a("    ESP_RETURN_ON_ERROR(gl843_read_ext(0x32, &dummy), __func__, \"read_ext\");")
    a("    ESP_RETURN_ON_ERROR(gl843_read_reg(status), __func__, \"read_reg\");")
    a("    return ESP_OK;")
    a("}")
    a("```")
    a()

    with open(md_path, "w", encoding="utf-8") as f:
        f.write("\n".join(L))
    print(f"Markdown â†’ {md_path}")


def export_c_header(header_path):
    L = []
    def a(s=""): L.append(s)
    a("/* GL843 Register Map for Plustek MobileOffice D600 (ESP32-S3) */")
    a("#ifndef GL843_REGMAP_H")
    a("#define GL843_REGMAP_H")
    a("#include <stdint.h>")
    a()
    a("/* USB Vendor IDs */")
    a("#define GL843_VID  0x07B3")
    a("#define GL843_PID  0x0C27")
    a()
    a("/* Control Transfer */")
    a("#define GL843_CTRL_OUT  0x40")
    a("#define GL843_CTRL_IN   0xC0")
    a("#define GL843_REQ_WRITE 0x0C")
    a("#define GL843_REQ_READ  0x0C")
    a("#define GL843_REQ_BLOCK 0x04")
    a()
    a("/* wValue constants */")
    a("#define GL843_WVAL_WRITE_INDIRECT  0x0083")
    a("#define GL843_WVAL_READ_INDIRECT   0x0084")
    a("#define GL843_WVAL_READ_EXT        0x008E")
    a("#define GL843_WVAL_WRITE_EXT       0x008C")
    a("#define GL843_WVAL_WRITE_REGBLOCK  0x0083")
    a("#define GL843_WVAL_SCAN_CMD        0x0082")
    a()
    a("/* Indirect register addresses (write to REG 0, then read REG 0) */")
    a("#define GL843_INDIREG_CHIP_VERSION   0x06")
    a("#define GL843_INDIREG_DEVICE_STATUS  0x41")
    a("#define GL843_INDIREG_MOTOR_STATUS   0x42")
    a("#define GL843_INDIREG_SENSOR_STATUS  0x43")
    a()
    a("/* Device status values */")
    a("#define GL843_STATUS_READY           0xC0")
    a("#define GL843_STATUS_IDLE            0xC8")
    a("#define GL843_STATUS_SCANNING        0x00")
    a("#define GL843_STATUS_SCAN_DONE       0xA2")
    a()
    a("/* Extended register banks */")
    a("#define GL843_EXTBANK_IDLE_POLL      0x32")
    a("#define GL843_EXTBANK_SCAN_POLL      0x20")
    a()
    a("/* Endpoints */")
    a("#define GL843_EP_BULK_IN   0x81")
    a("#define GL843_EP_BULK_OUT  0x02")
    a()
    a("/* GL843 Registers */")
    for addr in sorted(GL843_REG_MAP.keys()):
        name = GL843_REG_MAP[addr]
        a(f"#define GL843_REG_{name:<20s} 0x{addr:02X}")
    a()
    a("/* SCAN_CMD (bReq=4, wVal=0x0082) */")
    a("typedef struct __attribute__((packed)) {")
    a("    uint8_t  direction;   /* 0x01=feed, 0x00=read */")
    a("    uint8_t  mode_flags;  /* 0x00=normal, 0x11=duplex? */")
    a("    uint8_t  opcode;      /* 0x00=feed cmd, 0x82=data read */")
    a("    uint8_t  reserved;")
    a("    uint16_t size;        /* LE: transfer size (motor steps or bytes) */")
    a("    uint16_t reserved2;")
    a("} gl843_scan_cmd_t;")
    a()
    a("#endif")
    with open(header_path, "w", encoding="utf-8") as f:
        f.write("\n".join(L))
    print(f"Header â†’ {header_path}")


# =============================================================================
# Main
# =============================================================================
if __name__ == "__main__":
    base_dir = os.path.dirname(os.path.abspath(__file__))
    json_path = os.path.join(base_dir, "capture.json")

    packets = parse_capture(json_path)
    phases = detect_phases(packets)

    for pn, pkts in phases.items():
        c = sum(1 for p in pkts if p["type"] == "CONTROL")
        b = sum(1 for p in pkts if p["type"] == "BULK")
        print(f"  {pn}: {len(pkts)} pkts (ctrl={c}, bulk={b})")

    export_csv(packets, os.path.join(base_dir, "scanner_commands.csv"))
    export_markdown(packets, phases, os.path.join(base_dir, "scanner_protocol.md"))
    export_c_header(os.path.join(base_dir, "gl843_regmap.h"))

    print("\nDone.")
