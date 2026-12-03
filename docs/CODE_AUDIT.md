# Code Audit: Plustek D600 Project

**Date:** 2026-07-06  
**Conclusion:** Earlier C driver development derailed due to 6+ critical bugs and incorrect protocol assumptions.

---

## Critical Bugs in `gl843_driver.c`

### BUG #1 — `ctrl_transfer()` drops IN data
```c
// Line 58-61: copies OUT data — OK
if (bmRequestType == 0x40 && wLength > 0 && data) { ... }
// Line 63: submit control transfer
// Line 70: free transfer — BUG: fails to copy IN data back!
```
**Impact:** `gl843_reg_read()` and `gl843_reg_read_ext()` always return garbage.  
**Fix:** After transfer completion, for IN transfers:
```c
if (bmRequestType & 0x80 && data) {
    memcpy(data, transfer->buffer, wLength);
}
```

### BUG #2 — Incorrect byte count in `gl843_read_bulk()`
Reads up to 512 bytes, but real GL843 scan stream blocks are 29,696 bytes (58 packets).

### BUG #3 — `paper_in_slot()` inverted logic
Assumed active-high, whereas `Reg 0x41` bit 3 is active-low (0 = paper present).

### BUG #4 — Missing settling delay before motor start
`LoadDelay` of 680–718 ms was omitted, causing immediate motor trigger and paper stall/slippage.

### BUG #5 — Missing ZLP on Bulk OUT
Bulk OUT FIFO requires a 0-byte packet to close transactions when payload length is a multiple of 512 bytes.

### BUG #6 — Missing interleaved status read
GL843 outputs 64-byte status packets between 29,696-byte image blocks. Omitting them stalls Bulk IN.

---

## Action Plan
1. Ground all work in `docs/HARDWARE_SSOT.md`.
2. Follow step-by-step TDD with physical hardware verification.
3. Validate each step in Python (`host_test/`) before writing any C code.
