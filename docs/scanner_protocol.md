# Plustek MobileOffice D600 (GL843) USB Protocol Analysis

## 1. Device Information

| Parameter | Value |
|---|---|
| Model | Plustek MobileOffice D600 |
| USB VID/PID | 0x07B3 / 0x0C27 |
| Chipset | Genesys Logic GL843 |
| Device Class | 0xFF (Vendor Specific) |
| Device Type | Sheet-fed ADF scanner (simplex + duplex) |
| Max Resolution | 600 DPI (optical native up to 1600 DPI) |
| Color Modes | Grayscale (1 byte/pixel), Color RGB (3 bytes/pixel) |
| Buttons | 1 physical chassis button (mapped to GPIO / extended bank) |
| Linux backend | libsane-pl84x.so |
| Windows driver | WIA (WIA7C105.dll) / ScanAPI_x64.dll |

---

## 2. Protocol Phases

| Phase | Frames | Packet Count | Control | Bulk | Description |
|---|---|---|---|---|---|
| init | 1–1626 | 812 | 812 | 0 | USB enumeration and indirect register initialization |
| prescan | — | — | — | — | Shading calibration table upload and pre-feed cascade |
| scan | 1628–6093 | 3053 | 1409 | 1644 | Bulk transfer of pixel blocks + interleaved status polling |
| postscan | 6094–36872| 15390 | 15390 | 0 | Sheet ejection, motor de-energization, return to idle |

---

## 3. USB Vendor Commands

### 3.1 Control Transfer (`bRequest = 12`, `0x0C`) — GL843 Register Access

| bmRequestType | bRequest | wValue | Function |
|---|---|---|---|
| 0x40 | 12 | 0x0083 | WRITE_REG — Write to register 0 (set indirect target register address in data[0]) |
| 0xC0 | 12 | 0x0084 | READ_REG — Read from register 0 (returns value of indirect register) |
| 0xC0 | 12 | 0x008E | READ_EXT — Read extended register bank (bank address passed in wIndex) |
| 0x40 | 12 | 0x008C | WRITE_EXT — Write extended register bank |

**Indirect addressing via Register 0 mechanism:**
```
1. WRITE_REG(0, ADDR)   — Set pointer to register ADDR
2. READ_EXT(bank=0x32)  — Check status line (returns 0x55 when device online)
3. READ_REG(0)         — Read value at indirect address ADDR
```

### 3.2 Control Transfer (`bRequest = 4`, `0x04`) — Block Operations & Scan Commands

| bmRequestType | bRequest | wValue | Function |
|---|---|---|---|
| 0x40 | 4 | 0x0083 | WRITE_REGBLOCK — Write register block (pairs of addr, val in payload) |
| 0x40 | 4 | 0x0082 | SCAN_CMD — 8-byte command packet controlling scan and motor actions |

### 3.3 Bulk Endpoints

| Endpoint | Direction | MaxPacketSize | Purpose |
|---|---|---|---|
| 0x81 | Bulk IN | 512 bytes | Pixel stream from scanner |
| 0x02 | Bulk OUT | 512 bytes | Stepper motor curves and shading calibration matrices |

---

## 4. Button and Sensor Protocol

### 4.1 Idle Polling Cycle
During idle state, driver continuously monitors scanner readiness and intake slot:
```c
while (true) {
    gl843_write_reg(0, 0x41);       // indirect address = DEVICE_STATUS
    status1 = gl843_read_ext(0x32); // returns 0x55 when healthy
    status2 = gl843_read_reg(0);    // Bit 3: 0 = paper present, 1 = empty slot
    sleep(100ms);
}
```

### 4.2 Key Indirect Registers (Accessed via REG 0)
- `0x06`: `CHIP_VERSION` (0x18)
- `0x41`: `DEVICE_STATUS` (Bit 7: ready, Bit 3: 0 = paper present)
- `0x42`: `MOTOR_STATUS`
- `0x43`: `SENSOR_STATUS`

### 4.3 Direct Extended Bank 0x21 (`READ_EXT(bank=0x21)`)
- Bit 2 (`0x04`): Physical chassis scan button (1 = pressed, 0 = released).
- Bit 5 (`0x20`): ADF paper transport sensor (1 = document in paper path, 0 = cleared).

---

## 5. Simplex Scan Sequence

1. **Initialization:** Device enumeration and base register upload from `docs/Scanapi.ini`.
2. **Paper Detection & Bite:** Detect `Reg 0x41` bit 3 transition to 0, wait 718 ms settling delay, send 512-byte `motor_bite_real.bin` to Bulk OUT `EP 0x02` + ZLP.
3. **Button Trigger:** Poll `READ_EXT(bank=0x21)` bit 2 or wait on Interrupt `EP 0x83` for byte `0x04`.
4. **Shading Calibration:** Upload 2x 14,848-byte calibration tables to `EP 0x02` + ZLP.
5. **Pre-feed Cascade:** Position paper leading edge with 4x 512-byte + 1x 1536-byte FEED commands.
6. **Scan Stream Readout:** Issue `SCAN_CMD (0x82)` and read 29,696-byte blocks from `EP 0x81`, interleaved with 64-byte status reads.
7. **Paper Eject & Motor Off:** Send 512-byte eject impulse, power down motor (`Reg 0x5B = 0x00`).
