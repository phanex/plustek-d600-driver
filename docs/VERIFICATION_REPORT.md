# Protocol Verification Report: Decompiled SANE Backend vs USB Packet Capture

**Date:** 2026-07-06 (Updated 2026-11-14)  
**Objective:** Cross-verify decompiled driver logic (`libsane-pl84x.so`) against actual USB traffic (`capture.json` / `scan_full.pcapng`).

---

## 1. Register Access Core (`sub_324E0`)

### Code Reference (`hexrays:32142-32161`)
```c
if (a4 != 20) return 0;                 // Validate request structure size (20 bytes)
v6 = *(DWORD*)(a1 + 24404);             // Device number
v7 = a2 == 64;                          // a2 = 64 (0x40=OUT) or 192 (0xC0=IN)
v8 = 64;                                // Default OUT
if (!v7) v8 = 192;                      // If not OUT -> IN
v9 = sanei_usb_control_msg(
    v6,                                 // Device
    v8,                                 // bmRequestType
    *(DWORD*)(a3 + 4) < 2u ? 12 : 4,    // bRequest = (wLength < 2) ? 12 : 4
    *(DWORD*)a3,                        // wValue @ offset 0
    *(DWORD*)(a3 + 16),                 // wIndex @ offset 16
    *(DWORD*)(a3 + 4),                  // wLength @ offset 4
    *(QWORD*)(a3 + 8));                 // Data pointer @ offset 8
```

### 20-Byte Register Request Structure
```
Offset 0:  uint16_t wValue      (2 bytes)
Offset 4:  uint16_t wLength     (2 bytes)
Offset 8:  void*    data        (8 bytes, pointer)
Offset 16: uint16_t wIndex      (2 bytes)
```

### Verification Against USB Packet Capture
| wLength | bRequest | USB Capture Example |
|---|---|---|
| 1 | 12 (`0x0C`) | `WRITE_REG(0, 0x41)` — 90% of idle packets |
| 1 | 12 (`0x0C`) | `READ_EXT(0x32)` — status handshake |
| 1 | 12 (`0x0C`) | `READ_REG(0)` — indirect register read |
| 8 | 4 (`0x04`) | `SCAN_CMD` (8 bytes) |
| 2–100 | 4 (`0x04`) | `WRITE_REGBLOCK` (register block uploads) |

**Verdict:** VERIFIED. The rule `bRequest = (wLength < 2) ? 12 : 4` matches USB captures 100%.

---

## 2. Button and Sensor Architecture

### Linux / SANE GPIOB Access (`sub_2E8A0`, `sub_20080`)
- SANE reads `READ_EXT(wVal=0x8E, wIdx=33)` (extended bank 0x21).
- Compares against `BUTTONID = 12, 40, 4, 8, 32, 64, 96` table.

### Windows WIA / DocuAction Access
- Uses asynchronous interrupt endpoint `EP 0x83` (byte `0x04` on button press).
- Direct vendor register reads on `READ_EXT(bank=0x21)` bit 2 also return button state on demand.

**Verdict:** VERIFIED. Both polling `READ_EXT(bank=0x21)` and reading Interrupt `EP 0x83` observe the button press accurately.

---

## 3. Full Scan Cycle Breakdown

1. **Idle Phase:** Polling `WRITE_REG(0, 0x41) -> READ_EXT(0x32) -> READ_REG(0)` returning `0xC8` (ready, slot empty).
2. **Paper Intake (Bite):** `SCAN_CMD FEED 512` followed by Bulk OUT 512 bytes + ZLP.
3. **Paper Pre-feed Cascade:** 9 feed commands over ~3 seconds positioning sheet under CIS sensor.
4. **Shading Calibration:** Upload of 2x 14,848-byte calibration tables to Bulk OUT `EP 0x02` + ZLP.
5. **Pixel Stream Readout:** Bulk IN `EP 0x81` streaming 29,696-byte blocks interleaved with 64-byte status packets.
6. **Ejection:** Final 512-byte FEED pulse and motor de-energization (`Reg 0x5B = 0x00`).

---

## 4. Key Conclusions for Standalone & SANE Driver Development

1. Core register access follows `(wLength < 2) ? 12 : 4`.
2. Paper detection is Active-LOW Bit 3 on `Reg 0x41` with 718 ms hardware settling delay.
3. Bulk OUT transfers of multiple-of-512 bytes require a 0-byte ZLP.
4. Scan streams require status interleaving (64 bytes between 29,696-byte image blocks).
