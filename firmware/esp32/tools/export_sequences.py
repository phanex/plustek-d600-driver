#!/usr/bin/env python3
"""
Export verified GL843 binary payloads and pre-stream sequences from driver/
into deduplicated C tables for ESP32-S3 firmware (firmware/esp32/main/).
"""

import hashlib
import json
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
DRIVER_DIR = os.path.join(ROOT, "driver")
OUT_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "main"))

MODES = [
    {
        "enum": "GL843_MODE_SIMPLEX_300_COLOR",
        "name": "Simplex 300 DPI Color",
        "seq_file": "exact_pre_stream_sequence.json",
        "max_frame": 1888,
        "cmd_hex": "0000820040740000",
        "pix_len": 29696,
        "st_len": 64,
        "trailing_blocks": 26,
        "is_duplex": False,
        "is_600dpi": False,
        "eject_reg01": 0xA2,
    },
    {
        "enum": "GL843_MODE_DUPLEX_300_COLOR",
        "name": "Duplex 300 DPI Color",
        "seq_file": "exact_duplex_300_color_sequence.json",
        "max_frame": None,
        "cmd_hex": "0000820080e80000",
        "pix_len": 59392,
        "st_len": 128,
        "trailing_blocks": 40,
        "is_duplex": True,
        "is_600dpi": False,
        "eject_reg01": 0xB2,
    },
    {
        "enum": "GL843_MODE_SIMPLEX_600_COLOR",
        "name": "Simplex 600 DPI Color",
        "seq_file": "exact_600_color_sequence.json",
        "max_frame": None,
        "cmd_hex": "0000820080e80000",
        "pix_len": 59392,
        "st_len": 128,
        "trailing_blocks": 52,
        "is_duplex": False,
        "is_600dpi": True,
        "eject_reg01": 0xA2,
    },
    {
        "enum": "GL843_MODE_SIMPLEX_300_GRAY",
        "name": "Simplex 300 DPI Grayscale",
        "seq_file": "exact_300_gray_sequence.json",
        "max_frame": None,
        "cmd_hex": "00008200c0260000",
        "pix_len": 9728,
        "st_len": 192,
        "trailing_blocks": 26,
        "is_duplex": False,
        "is_600dpi": False,
        "eject_reg01": 0xA2,
    },
    {
        "enum": "GL843_MODE_DUPLEX_300_GRAY",
        "name": "Duplex 300 DPI Grayscale",
        "seq_file": "exact_duplex_300_gray_sequence.json",
        "max_frame": None,
        "cmd_hex": "00008200804d0000",
        "pix_len": 19456,
        "st_len": 384,
        "trailing_blocks": 40,
        "is_duplex": True,
        "is_600dpi": False,
        "eject_reg01": 0xB2,
    },
    {
        "enum": "GL843_MODE_DUPLEX_600_COLOR",
        "name": "Duplex 600 DPI Color",
        "seq_file": "exact_600_duplex_color_sequence.json",
        "max_frame": None,
        "cmd_hex": "0000820000d10100",
        "pix_len": 118784,
        "st_len": 256,
        "trailing_blocks": 80,
        "is_duplex": True,
        "is_600dpi": True,
        "eject_reg01": 0xB2,
    },
    {
        "enum": "GL843_MODE_DUPLEX_600_GRAY",
        "name": "Duplex 600 DPI Grayscale",
        "seq_file": "exact_600_duplex_gray_sequence.json",
        "max_frame": None,
        "cmd_hex": "00008200009b0000",
        "pix_len": 39424,
        "st_len": 256,
        "trailing_blocks": 80,
        "is_duplex": True,
        "is_600dpi": True,
        "eject_reg01": 0xB2,
    },
]


def format_byte_array(name, data):
    lines = [f"static const uint8_t {name}[{len(data)}] = {{"]
    for i in range(0, len(data), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    return "\n".join(lines)


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    blob_pool = {}
    blob_order = []

    def intern_blob(rel_path, raw_bytes, exported_sym=None):
        digest = hashlib.sha256(raw_bytes).hexdigest()
        if digest not in blob_pool:
            sym = exported_sym if exported_sym else f"s_blob_{len(blob_order):02d}"
            blob_pool[digest] = (sym, raw_bytes, rel_path, exported_sym is not None)
            blob_order.append(digest)
        return blob_pool[digest][0]

    # Intern bite and eject payloads directly as exported symbols
    with open(os.path.join(DRIVER_DIR, "motor_bite_real.bin"), "rb") as f:
        intern_blob("driver/motor_bite_real.bin", f.read(), exported_sym="g_gl843_motor_bite_512")
    with open(os.path.join(DRIVER_DIR, "payloads/frame_4969_512.bin"), "rb") as f:
        intern_blob("driver/payloads/frame_4969_512.bin", f.read(), exported_sym="g_gl843_motor_eject_512")

    ctrl_data_chunks = []
    mode_steps = []

    for idx, mode in enumerate(MODES):
        seq_path = os.path.join(DRIVER_DIR, mode["seq_file"])
        with open(seq_path, "r") as f:
            seq = json.load(f)

        steps = []
        pending_bulk_target = None
        pending_bulk_sent = 0
        for action in seq:
            if mode["max_frame"] is not None and action["frame"] > mode["max_frame"]:
                break
            atype = action["type"]
            if atype == "ctrl_out":
                raw = bytes.fromhex(action["data"])
                # ESP32-S3 Full-Speed (12 Mbps) fix for Simplex 300 DPI Color (mode 0):
                # Vendor HS BUFSEL=0x63 builds deep backtracking debt and triggers ~9-10s
                # post-scan dirty retracts + lamp strobe. Match Duplex 600 Color (0x0F).
                if idx == 0 and action["bReq"] == 4 and action["wVal"] == 0x0083 and len(raw) >= 2:
                    patched = bytearray(raw)
                    for p in range(0, len(patched) - 1, 2):
                        if patched[p] == 0x20 and patched[p + 1] == 0x63:
                            patched[p + 1] = 0x0F
                    raw = bytes(patched)
                if action["wVal"] == 0x0082 and len(raw) == 8:
                    pending_bulk_target = int.from_bytes(raw[4:8], "little")
                    pending_bulk_sent = 0
                offset = len(ctrl_data_chunks)
                ctrl_data_chunks.extend(raw)
                delay_ms = 0
                if idx == 0:
                    if 977 <= action["frame"] <= 1043:
                        delay_ms += 1
                    if action["frame"] == 1005:
                        delay_ms += 55
                    elif action["frame"] == 1015:
                        delay_ms += 2
                steps.append({
                    "op": "GL843_SEQ_CTRL_OUT",
                    "bReq": action["bReq"],
                    "wVal": action["wVal"],
                    "wIdx": action["wIdx"],
                    "arg1": offset,
                    "arg2": len(raw),
                    "delay_ms": delay_ms,
                    "blob": "NULL",
                })
            elif atype == "ctrl_in":
                delay_ms = 18 if (idx == 0 and action["frame"] == 1013) else 0
                steps.append({
                    "op": "GL843_SEQ_CTRL_IN",
                    "bReq": action["bReq"],
                    "wVal": action["wVal"],
                    "wIdx": action["wIdx"],
                    "arg1": 0,
                    "arg2": action["len"],
                    "delay_ms": delay_ms,
                    "blob": "NULL",
                })
            elif atype == "bulk_out":
                pfile = action["payload_file"]
                full_p = os.path.join(ROOT, pfile)
                with open(full_p, "rb") as pf:
                    raw = pf.read()
                # Trim USB 2.0 512-byte High-Speed zero padding to match exact SCAN_CMD byte count
                # for USB 1.1 Full-Speed (64-byte MPS) where GL843 NAKs packets past target len.
                if pending_bulk_target is not None and pending_bulk_sent + len(raw) > pending_bulk_target:
                    keep = pending_bulk_target - pending_bulk_sent
                    if keep <= 0 or any(b != 0 for b in raw[keep:]):
                        raise ValueError(f"Non-zero tail or invalid trim in {pfile}: keep={keep}")
                    raw = raw[:keep]
                pending_bulk_sent += len(raw)
                sym = intern_blob(pfile, raw)
                steps.append({
                    "op": "GL843_SEQ_BULK_OUT",
                    "bReq": 0,
                    "wVal": 0,
                    "wIdx": 0,
                    "arg1": 0,
                    "arg2": len(raw),
                    "delay_ms": 0,
                    "blob": sym,
                })
            elif atype == "wait_reg41":
                steps.append({
                    "op": "GL843_SEQ_WAIT_REG41",
                    "bReq": 0,
                    "wVal": 0,
                    "wIdx": 0,
                    "arg1": action["mask"],
                    "arg2": action["expected"],
                    "delay_ms": 0,
                    "blob": "NULL",
                })
            else:
                raise ValueError(f"Unknown action type: {atype}")

        mode_steps.append(steps)

    h_path = os.path.join(OUT_DIR, "gl843_sequences.h")
    c_path = os.path.join(OUT_DIR, "gl843_sequences.c")

    h_lines = [
        "/* Auto-generated by firmware/esp32/tools/export_sequences.py — DO NOT EDIT */",
        "#ifndef GL843_SEQUENCES_H",
        "#define GL843_SEQUENCES_H",
        "",
        "#include <stdbool.h>",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        "typedef enum {",
    ]
    for mode in MODES:
        h_lines.append(f"    {mode['enum']},")
    h_lines += [
        "    GL843_MODE_COUNT",
        "} gl843_scan_mode_t;",
        "",
        "typedef enum {",
        "    GL843_SEQ_CTRL_OUT = 0,",
        "    GL843_SEQ_CTRL_IN,",
        "    GL843_SEQ_BULK_OUT,",
        "    GL843_SEQ_WAIT_REG41,",
        "} gl843_seq_op_t;",
        "",
        "typedef struct {",
        "    uint8_t        op;",
        "    uint8_t        bReq;",
        "    uint16_t       wVal;",
        "    uint16_t       wIdx;",
        "    uint16_t       delay_ms;",
        "    uint32_t       arg1;  /* ctrl_out: offset in ctrl pool | wait_reg41: mask */",
        "    uint32_t       arg2;  /* ctrl_out/in/bulk: length      | wait_reg41: expected */",
        "    const uint8_t *blob;  /* bulk_out payload pointer */",
        "} gl843_seq_step_t;",
        "",
        "typedef struct {",
        "    const char             *name;",
        "    const gl843_seq_step_t *steps;",
        "    size_t                  step_count;",
        "    uint8_t                 scan_cmd[8];",
        "    uint32_t                pix_len;",
        "    uint16_t                st_len;",
        "    uint16_t                trailing_blocks;",
        "    bool                    is_duplex;",
        "    bool                    is_600dpi;",
        "    uint8_t                 eject_reg01;",
        "} gl843_mode_profile_t;",
        "",
        "extern const uint8_t g_gl843_motor_bite_512[512];",
        "extern const uint8_t g_gl843_motor_eject_512[512];",
        "extern const uint8_t g_gl843_ctrl_pool[];",
        "",
        "const gl843_mode_profile_t *gl843_get_mode_profile(gl843_scan_mode_t mode);",
        "",
        "#endif /* GL843_SEQUENCES_H */",
        "",
    ]
    with open(h_path, "w") as f:
        f.write("\n".join(h_lines))

    c_lines = [
        "/* Auto-generated by firmware/esp32/tools/export_sequences.py — DO NOT EDIT */",
        '#include "gl843_sequences.h"',
        "#include <string.h>",
        "",
    ]

    for digest in blob_order:
        sym, raw, rel_path, is_exported = blob_pool[digest]
        c_lines.append(f"/* {rel_path} ({len(raw)} bytes) */")
        arr = format_byte_array(sym, raw)
        if is_exported:
            arr = arr.replace("static ", "", 1)
        c_lines.append(arr)
        c_lines.append("")

    c_lines.append("const uint8_t g_gl843_ctrl_pool[] = {")
    for i in range(0, len(ctrl_data_chunks), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in ctrl_data_chunks[i : i + 16])
        c_lines.append(f"    {chunk},")
    c_lines.append("};")
    c_lines.append("")

    for idx, (mode, steps) in enumerate(zip(MODES, mode_steps)):
        c_lines.append(f"static const gl843_seq_step_t s_steps_mode_{idx}[] = {{")
        for s in steps:
            c_lines.append(
                f"    {{ {s['op']}, {s['bReq']}, 0x{s['wVal']:04X}, 0x{s['wIdx']:04X}, "
                f"{s['delay_ms']}, {s['arg1']}, {s['arg2']}, {s['blob']} }},"
            )
        c_lines.append("};")
        c_lines.append("")

    c_lines.append("static const gl843_mode_profile_t s_profiles[GL843_MODE_COUNT] = {")
    for idx, mode in enumerate(MODES):
        cmd_bytes = bytes.fromhex(mode["cmd_hex"])
        cmd_str = ", ".join(f"0x{b:02X}" for b in cmd_bytes)
        c_lines.append("    {")
        c_lines.append(f'        .name = "{mode["name"]}",')
        c_lines.append(f"        .steps = s_steps_mode_{idx},")
        c_lines.append(f"        .step_count = sizeof(s_steps_mode_{idx}) / sizeof(s_steps_mode_{idx}[0]),")
        c_lines.append(f"        .scan_cmd = {{ {cmd_str} }},")
        c_lines.append(f"        .pix_len = {mode['pix_len']},")
        c_lines.append(f"        .st_len = {mode['st_len']},")
        c_lines.append(f"        .trailing_blocks = {mode['trailing_blocks']},")
        c_lines.append(f"        .is_duplex = {'true' if mode['is_duplex'] else 'false'},")
        c_lines.append(f"        .is_600dpi = {'true' if mode['is_600dpi'] else 'false'},")
        c_lines.append(f"        .eject_reg01 = 0x{mode['eject_reg01']:02X},")
        c_lines.append("    },")
    c_lines.append("};")
    c_lines.append("")
    c_lines.append("const gl843_mode_profile_t *gl843_get_mode_profile(gl843_scan_mode_t mode) {")
    c_lines.append("    if (mode >= GL843_MODE_COUNT) return NULL;")
    c_lines.append("    return &s_profiles[mode];")
    c_lines.append("}")
    c_lines.append("")

    with open(c_path, "w") as f:
        f.write("\n".join(c_lines))

    total_blob_bytes = sum(len(blob_pool[d][1]) for d in blob_order)
    print(f"Generated {h_path} and {c_path}: {len(blob_order)} unique blobs ({total_blob_bytes:,} B), {len(ctrl_data_chunks):,} B ctrl pool")


if __name__ == "__main__":
    main()
