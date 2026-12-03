#!/usr/bin/env python3
"""
Plustek MobileOffice D600 — Step 2.5 Block Stream & Lamp Verification
Fail-Safe Asynchronous (Overlapped) USB Driver with Hard 1000ms Timeout & Hardware Watchdog.

Key Architecture:
1. Verified Paper Bite: Uses driver/motor_bite_real.bin (Task 1.1 verified).
2. Safe Watchdog: Restores 0x7E=0x00, 0x5B=0x00, 0x02=0x18, 0x6C=0x12, 0xA6=0x08 (No 0x0F reset).
   Guarded by a run-once boolean flag.
3. Pre-stream Sequence: Exact 1:1 replay from scan_full.pcapng (Frames 947-1888)
   using exact bRequest, wValue, wIndex, payloads, and order (Zero synthetic calls).
4. Block Read: Requests full 29,760-byte blocks required by Windows usbscan.sys,
   slicing into 29,696 bytes pixel data + 64 bytes status data.
   Frame 1891 calls read_ext(0x20) (1 byte).
"""

import sys
import os
import time
import json
import ctypes
import ctypes.util
import atexit
import signal
import argparse

sys.stdout.reconfigure(line_buffering=True)

IS_WINDOWS = sys.platform == "win32"

if IS_WINDOWS:
    from ctypes import wintypes

    kernel32 = ctypes.windll.kernel32
    base_path = r'\\?\USB#VID_07B3&PID_0C27#20130624#{a5dcbf10-6530-11d2-901f-00c04fb951ed}'

    # --- Win32 Definitions ---
    GENERIC_READ = 0x80000000
    GENERIC_WRITE = 0x40000000
    OPEN_EXISTING = 3
    FILE_FLAG_OVERLAPPED = 0x40000000
    ERROR_IO_PENDING = 997
    WAIT_OBJECT_0 = 0
    WAIT_TIMEOUT = 258
    IOCTL_WAIT_ON_DEVICE_EVENT = 0x80002008

    class OVERLAPPED(ctypes.Structure):
        _fields_ = [
            ('Internal', ctypes.c_ulonglong),
            ('InternalHigh', ctypes.c_ulonglong),
            ('Offset', wintypes.DWORD),
            ('OffsetHigh', wintypes.DWORD),
            ('hEvent', wintypes.HANDLE)
        ]

    class IO_BLOCK_EX(ctypes.Structure):
        _pack_ = 1
        _fields_ = [
            ('uOffset', wintypes.DWORD),
            ('uLength', wintypes.DWORD),
            ('pbyData', ctypes.c_uint64),
            ('uIndex', wintypes.DWORD),
            ('bRequest', ctypes.c_ubyte),
            ('bmRequestType', ctypes.c_ubyte),
            ('fTransferDirectionIn', ctypes.c_ubyte),
            ('reserved', ctypes.c_ubyte),
        ]

    # Handles
    h_ctrl = -1
    h_pipe1 = -1
    h_pipe2 = -1
    h_event_dev = -1

    def is_device_open():
        return h_ctrl != -1

    def open_usb_handles():
        global h_ctrl, h_pipe1, h_pipe2, h_event_dev
        h_ctrl = kernel32.CreateFileW(base_path, GENERIC_READ | GENERIC_WRITE, 3, None, OPEN_EXISTING, 0, None)
        h_pipe1 = kernel32.CreateFileW(base_path + r'\0', GENERIC_READ, 3, None, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, None)
        h_pipe2 = kernel32.CreateFileW(base_path + r'\1', GENERIC_WRITE, 3, None, OPEN_EXISTING, 0, None)
        h_event_dev = kernel32.CreateFileW(base_path, GENERIC_READ | GENERIC_WRITE, 3, None, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, None)

        if h_ctrl == -1 or h_pipe1 == -1 or h_pipe2 == -1:
            print(f"[!] Error: Failed to open handles! ctrl={h_ctrl}, p1={h_pipe1}, p2={h_pipe2}")
            sys.exit(1)

    def close_usb_handles():
        global h_ctrl, h_pipe1, h_pipe2, h_event_dev
        if h_event_dev != -1:
            kernel32.CloseHandle(h_event_dev)
            h_event_dev = -1
        if h_pipe1 != -1:
            kernel32.CloseHandle(h_pipe1)
            h_pipe1 = -1
        if h_pipe2 != -1:
            kernel32.CloseHandle(h_pipe2)
            h_pipe2 = -1
        if h_ctrl != -1:
            kernel32.CloseHandle(h_ctrl)
            h_ctrl = -1

    # Low-level primitives
    def ctrl_out(bReq, wVal, wIdx, data_bytes):
        buf = ctypes.create_string_buffer(data_bytes)
        req = IO_BLOCK_EX(wVal, len(data_bytes), ctypes.addressof(buf), wIdx, bReq, 0x40, 0, 0)
        b_ret = wintypes.DWORD(0)
        return kernel32.DeviceIoControl(h_ctrl, 0x80002024, ctypes.byref(req), 24, None, 0, ctypes.byref(b_ret), None)

    def ctrl_in(bReq, wVal, wIdx, length):
        out_buf = ctypes.create_string_buffer(length)
        req = IO_BLOCK_EX(wVal, length, ctypes.addressof(out_buf), wIdx, bReq, 0xC0, 1, 0)
        b_ret = wintypes.DWORD(0)
        res = kernel32.DeviceIoControl(h_ctrl, 0x80002024, ctypes.byref(req), 24, out_buf, length, ctypes.byref(b_ret), None)
        return out_buf.raw[:b_ret.value] if res else None

    def bulk_out(payload_bytes):
        written = wintypes.DWORD(0)
        buf = ctypes.create_string_buffer(payload_bytes)
        res = kernel32.WriteFile(h_pipe2, buf, len(payload_bytes), ctypes.byref(written), None)
        if not res or written.value != len(payload_bytes):
            print(f"[!] bulk_out warning: res={res}, wrote {written.value}/{len(payload_bytes)} bytes")
        return res

    # Overlapped Read with Hard Timeout (WaitForSingleObject + CancelIo)
    def read_overlapped(h_pipe, length, timeout_ms=1000):
        h_event = kernel32.CreateEventW(None, True, False, None)
        if not h_event:
            raise RuntimeError("CreateEvent failed")

        ov = OVERLAPPED()
        ov.hEvent = h_event

        buf = ctypes.create_string_buffer(length)
        read_len = wintypes.DWORD(0)

        res = kernel32.ReadFile(h_pipe, buf, length, ctypes.byref(read_len), ctypes.byref(ov))
        if not res:
            err = kernel32.GetLastError()
            if err != ERROR_IO_PENDING:
                kernel32.CloseHandle(h_event)
                raise RuntimeError(f"ReadFile failed immediately with error {err}")

            # Wait with timeout
            wait_res = kernel32.WaitForSingleObject(h_event, timeout_ms)
            if wait_res == WAIT_TIMEOUT:
                kernel32.CancelIo(h_pipe)
                kernel32.CloseHandle(h_event)
                return None  # TIMED OUT
            elif wait_res != WAIT_OBJECT_0:
                kernel32.CancelIo(h_pipe)
                kernel32.CloseHandle(h_event)
                raise RuntimeError(f"WaitForSingleObject failed with code {wait_res}")

            # Get actual transferred bytes
            if not kernel32.GetOverlappedResult(h_pipe, ctypes.byref(ov), ctypes.byref(read_len), False):
                kernel32.CloseHandle(h_event)
                raise RuntimeError("GetOverlappedResult failed")

        kernel32.CloseHandle(h_event)
        return buf.raw[:read_len.value]

    def bulk_in_exact(expected_len, timeout_ms=1000):
        """Read exactly expected_len bytes using overlapped I/O within a total timeout_ms budget."""
        data = bytearray()
        deadline = time.time() + (timeout_ms / 1000.0)
        while len(data) < expected_len:
            rem_ms = int((deadline - time.time()) * 1000)
            if rem_ms <= 0:
                return bytes(data) if data else None
            chunk = read_overlapped(h_pipe1, expected_len - len(data), timeout_ms=rem_ms)
            if chunk is None or len(chunk) == 0:
                return bytes(data) if data else None
            data.extend(chunk)
        return bytes(data)

    def start_interrupt_watch():
        """Post a non-blocking IOCTL_WAIT_ON_DEVICE_EVENT on h_event_dev for EP 0x83."""
        if h_event_dev == -1:
            return None
        h_ev = kernel32.CreateEventW(None, True, False, None)
        if not h_ev:
            return None
        ov = OVERLAPPED()
        ov.hEvent = h_ev
        buf = ctypes.create_string_buffer(8)
        rl = wintypes.DWORD(0)
        res = kernel32.DeviceIoControl(
            h_event_dev, IOCTL_WAIT_ON_DEVICE_EVENT,
            None, 0, buf, 8, ctypes.byref(rl), ctypes.byref(ov)
        )
        if not res:
            err = kernel32.GetLastError()
            if err != ERROR_IO_PENDING:
                kernel32.CloseHandle(h_ev)
                return None
        return (h_ev, ov, buf, rl)

    def poll_interrupt_watch(watch):
        """Non-blocking 0ms check of EP 0x83 interrupt; returns byte value or None."""
        if watch is None:
            return None
        h_ev, ov, buf, rl = watch
        wr = kernel32.WaitForSingleObject(h_ev, 0)
        if wr == WAIT_OBJECT_0:
            if kernel32.GetOverlappedResult(h_event_dev, ctypes.byref(ov), ctypes.byref(rl), False) and rl.value > 0:
                return buf.raw[0]
        return None

    def stop_interrupt_watch(watch):
        if watch is None:
            return
        h_ev, ov, buf, rl = watch
        if h_event_dev != -1:
            kernel32.CancelIo(h_event_dev)
        kernel32.CloseHandle(h_ev)

else:
    # --- Linux / POSIX libusb-1.0 Backend (zero external pip dependencies) ---
    VID = 0x07B3
    PID = 0x0C27
    EP_BULK_IN = 0x81
    EP_BULK_OUT = 0x02
    EP_INT_IN = 0x83
    LIBUSB_TRANSFER_TYPE_INTERRUPT = 3
    LIBUSB_ERROR_TIMEOUT = -7

    _libusb_path = ctypes.util.find_library("usb-1.0") or "libusb-1.0.so.0"
    _libusb = ctypes.CDLL(_libusb_path)

    class Timeval(ctypes.Structure):
        _fields_ = [("tv_sec", ctypes.c_long), ("tv_usec", ctypes.c_long)]

    class LibusbDeviceDescriptor(ctypes.Structure):
        _fields_ = [
            ("bLength", ctypes.c_uint8),
            ("bDescriptorType", ctypes.c_uint8),
            ("bcdUSB", ctypes.c_uint16),
            ("bDeviceClass", ctypes.c_uint8),
            ("bDeviceSubClass", ctypes.c_uint8),
            ("bDeviceProtocol", ctypes.c_uint8),
            ("bMaxPacketSize0", ctypes.c_uint8),
            ("idVendor", ctypes.c_uint16),
            ("idProduct", ctypes.c_uint16),
            ("bcdDevice", ctypes.c_uint16),
            ("iManufacturer", ctypes.c_uint8),
            ("iProduct", ctypes.c_uint8),
            ("iSerialNumber", ctypes.c_uint8),
            ("bNumConfigurations", ctypes.c_uint8),
        ]

    LIBUSB_TRANSFER_CB = ctypes.CFUNCTYPE(None, ctypes.c_void_p)

    class LibusbTransfer(ctypes.Structure):
        _fields_ = [
            ("dev_handle", ctypes.c_void_p),
            ("flags", ctypes.c_uint8),
            ("endpoint", ctypes.c_ubyte),
            ("type", ctypes.c_ubyte),
            ("timeout", ctypes.c_uint),
            ("status", ctypes.c_int),
            ("length", ctypes.c_int),
            ("actual_length", ctypes.c_int),
            ("callback", LIBUSB_TRANSFER_CB),
            ("user_data", ctypes.c_void_p),
            ("buffer", ctypes.c_void_p),
            ("num_iso_packets", ctypes.c_int),
        ]

    _libusb.libusb_init.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
    _libusb.libusb_init.restype = ctypes.c_int
    _libusb.libusb_exit.argtypes = [ctypes.c_void_p]
    _libusb.libusb_exit.restype = None
    _libusb.libusb_strerror.argtypes = [ctypes.c_int]
    _libusb.libusb_strerror.restype = ctypes.c_char_p
    _libusb.libusb_get_device_list.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))]
    _libusb.libusb_get_device_list.restype = ctypes.c_ssize_t
    _libusb.libusb_free_device_list.argtypes = [ctypes.POINTER(ctypes.c_void_p), ctypes.c_int]
    _libusb.libusb_free_device_list.restype = None
    _libusb.libusb_get_device_descriptor.argtypes = [ctypes.c_void_p, ctypes.POINTER(LibusbDeviceDescriptor)]
    _libusb.libusb_get_device_descriptor.restype = ctypes.c_int
    _libusb.libusb_open.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
    _libusb.libusb_open.restype = ctypes.c_int
    _libusb.libusb_close.argtypes = [ctypes.c_void_p]
    _libusb.libusb_close.restype = None
    _libusb.libusb_set_auto_detach_kernel_driver.argtypes = [ctypes.c_void_p, ctypes.c_int]
    _libusb.libusb_set_auto_detach_kernel_driver.restype = ctypes.c_int
    _libusb.libusb_get_configuration.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
    _libusb.libusb_get_configuration.restype = ctypes.c_int
    _libusb.libusb_set_configuration.argtypes = [ctypes.c_void_p, ctypes.c_int]
    _libusb.libusb_set_configuration.restype = ctypes.c_int
    _libusb.libusb_claim_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
    _libusb.libusb_claim_interface.restype = ctypes.c_int
    _libusb.libusb_release_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
    _libusb.libusb_release_interface.restype = ctypes.c_int
    _libusb.libusb_control_transfer.argtypes = [
        ctypes.c_void_p, ctypes.c_uint8, ctypes.c_uint8,
        ctypes.c_uint16, ctypes.c_uint16, ctypes.c_void_p,
        ctypes.c_uint16, ctypes.c_uint
    ]
    _libusb.libusb_control_transfer.restype = ctypes.c_int
    _libusb.libusb_bulk_transfer.argtypes = [
        ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_void_p,
        ctypes.c_int, ctypes.POINTER(ctypes.c_int), ctypes.c_uint
    ]
    _libusb.libusb_bulk_transfer.restype = ctypes.c_int
    _libusb.libusb_alloc_transfer.argtypes = [ctypes.c_int]
    _libusb.libusb_alloc_transfer.restype = ctypes.c_void_p
    _libusb.libusb_free_transfer.argtypes = [ctypes.c_void_p]
    _libusb.libusb_free_transfer.restype = None
    _libusb.libusb_submit_transfer.argtypes = [ctypes.c_void_p]
    _libusb.libusb_submit_transfer.restype = ctypes.c_int
    _libusb.libusb_cancel_transfer.argtypes = [ctypes.c_void_p]
    _libusb.libusb_cancel_transfer.restype = ctypes.c_int
    _libusb.libusb_handle_events_timeout_completed.argtypes = [
        ctypes.c_void_p, ctypes.POINTER(Timeval), ctypes.POINTER(ctypes.c_int)
    ]
    _libusb.libusb_handle_events_timeout_completed.restype = ctypes.c_int

    _usb_ctx = None
    _usb_handle = None
    _usb_claimed = False

    def _usb_err(rc):
        msg = _libusb.libusb_strerror(rc)
        return msg.decode("utf-8", errors="replace") if msg else f"code {rc}"

    def is_device_open():
        return _usb_handle is not None

    def open_usb_handles():
        global _usb_ctx, _usb_handle, _usb_claimed
        ctx = ctypes.c_void_p()
        rc = _libusb.libusb_init(ctypes.byref(ctx))
        if rc != 0:
            print(f"[!] Error: libusb_init failed: {_usb_err(rc)}")
            sys.exit(1)
        _usb_ctx = ctx

        dev_list = ctypes.POINTER(ctypes.c_void_p)()
        cnt = _libusb.libusb_get_device_list(_usb_ctx, ctypes.byref(dev_list))
        if cnt < 0:
            print(f"[!] Error: libusb_get_device_list failed: {_usb_err(cnt)}")
            sys.exit(1)

        found_dev = None
        open_rc = None
        handle = ctypes.c_void_p()
        try:
            desc = LibusbDeviceDescriptor()
            for i in range(cnt):
                dev = dev_list[i]
                if not dev:
                    continue
                if _libusb.libusb_get_device_descriptor(dev, ctypes.byref(desc)) == 0:
                    if desc.idVendor == VID and desc.idProduct == PID:
                        found_dev = dev
                        open_rc = _libusb.libusb_open(dev, ctypes.byref(handle))
                        break
        finally:
            _libusb.libusb_free_device_list(dev_list, 1)

        if found_dev is None:
            print(f"[!] Error: Plustek D600 (VID=0x{VID:04X}, PID=0x{PID:04X}) not found on USB!")
            close_usb_handles()
            sys.exit(1)

        if open_rc != 0 or not handle:
            print(f"[!] Error: Failed to open Plustek D600: {_usb_err(open_rc)}")
            print("[!] Check /dev/bus/usb permissions (run with sudo or add a udev rule for 07b3:0c27).")
            close_usb_handles()
            sys.exit(1)

        _usb_handle = handle
        _libusb.libusb_set_auto_detach_kernel_driver(_usb_handle, 1)

        cfg = ctypes.c_int(0)
        if _libusb.libusb_get_configuration(_usb_handle, ctypes.byref(cfg)) == 0 and cfg.value != 1:
            rc = _libusb.libusb_set_configuration(_usb_handle, 1)
            if rc != 0:
                print(f"[!] Error: libusb_set_configuration(1) failed: {_usb_err(rc)}")
                close_usb_handles()
                sys.exit(1)

        rc = _libusb.libusb_claim_interface(_usb_handle, 0)
        if rc != 0:
            print(f"[!] Error: libusb_claim_interface(0) failed: {_usb_err(rc)}")
            close_usb_handles()
            sys.exit(1)
        _usb_claimed = True

    def close_usb_handles():
        global _usb_ctx, _usb_handle, _usb_claimed
        if _usb_handle is not None:
            if _usb_claimed:
                _libusb.libusb_release_interface(_usb_handle, 0)
                _usb_claimed = False
            _libusb.libusb_close(_usb_handle)
            _usb_handle = None
        if _usb_ctx is not None:
            _libusb.libusb_exit(_usb_ctx)
            _usb_ctx = None

    def ctrl_out(bReq, wVal, wIdx, data_bytes):
        n = len(data_bytes)
        buf = ctypes.create_string_buffer(data_bytes, n) if n > 0 else None
        rc = _libusb.libusb_control_transfer(_usb_handle, 0x40, bReq, wVal, wIdx, buf, n, 2000)
        if rc < 0:
            print(f"[!] ctrl_out warning (bReq=0x{bReq:02X}, wVal=0x{wVal:04X}): {_usb_err(rc)}")
            return 0
        return 1

    def ctrl_in(bReq, wVal, wIdx, length):
        out_buf = ctypes.create_string_buffer(length)
        rc = _libusb.libusb_control_transfer(_usb_handle, 0xC0, bReq, wVal, wIdx, out_buf, length, 2000)
        if rc < 0:
            print(f"[!] ctrl_in warning (bReq=0x{bReq:02X}, wVal=0x{wVal:04X}): {_usb_err(rc)}")
            return None
        return out_buf.raw[:rc]

    def bulk_out(payload_bytes):
        total = len(payload_bytes)
        buf = ctypes.create_string_buffer(payload_bytes, total)
        base_addr = ctypes.addressof(buf)
        offset = 0
        while offset < total:
            transferred = ctypes.c_int(0)
            rc = _libusb.libusb_bulk_transfer(
                _usb_handle, EP_BULK_OUT,
                ctypes.c_void_p(base_addr + offset),
                total - offset, ctypes.byref(transferred), 5000
            )
            offset += transferred.value
            if rc != 0:
                print(f"[!] bulk_out warning: {_usb_err(rc)}, wrote {offset}/{total} bytes")
                return 0
            if transferred.value == 0:
                print(f"[!] bulk_out warning: zero-byte transfer at {offset}/{total} bytes")
                return 0
        return 1

    def bulk_in_exact(expected_len, timeout_ms=1000):
        """Read exactly expected_len bytes from EP 0x81 within a total timeout_ms budget."""
        buf = (ctypes.c_ubyte * expected_len)()
        base_addr = ctypes.addressof(buf)
        offset = 0
        deadline = time.time() + (timeout_ms / 1000.0)
        while offset < expected_len:
            rem_ms = int((deadline - time.time()) * 1000)
            if rem_ms <= 0:
                return bytes(buf[:offset]) if offset > 0 else None
            transferred = ctypes.c_int(0)
            rc = _libusb.libusb_bulk_transfer(
                _usb_handle, EP_BULK_IN,
                ctypes.c_void_p(base_addr + offset),
                expected_len - offset, ctypes.byref(transferred), rem_ms
            )
            offset += transferred.value
            if rc == LIBUSB_ERROR_TIMEOUT:
                return bytes(buf[:offset]) if offset > 0 else None
            if rc != 0:
                raise RuntimeError(f"libusb_bulk_transfer IN failed: {_usb_err(rc)}")
            if transferred.value == 0:
                return bytes(buf[:offset]) if offset > 0 else None
        return bytes(buf[:offset])

    def start_interrupt_watch():
        """Submit an async libusb interrupt transfer on EP 0x83."""
        if _usb_handle is None:
            return None
        xfer_ptr = _libusb.libusb_alloc_transfer(0)
        if not xfer_ptr:
            return None

        buf = (ctypes.c_ubyte * 1)()
        state = {"done": False, "byte": None, "completed": ctypes.c_int(0)}

        def _on_xfer(ptr):
            xfer = ctypes.cast(ptr, ctypes.POINTER(LibusbTransfer)).contents
            if xfer.status == 0 and xfer.actual_length > 0:
                state["byte"] = buf[0]
            state["done"] = True
            state["completed"].value = 1

        cb = LIBUSB_TRANSFER_CB(_on_xfer)
        xfer = ctypes.cast(xfer_ptr, ctypes.POINTER(LibusbTransfer)).contents
        xfer.dev_handle = _usb_handle
        xfer.flags = 0
        xfer.endpoint = EP_INT_IN
        xfer.type = LIBUSB_TRANSFER_TYPE_INTERRUPT
        xfer.timeout = 0
        xfer.status = 0
        xfer.length = 1
        xfer.actual_length = 0
        xfer.callback = cb
        xfer.user_data = None
        xfer.buffer = ctypes.addressof(buf)
        xfer.num_iso_packets = 0

        rc = _libusb.libusb_submit_transfer(xfer_ptr)
        if rc != 0:
            _libusb.libusb_free_transfer(xfer_ptr)
            return None

        return (xfer_ptr, buf, cb, state)

    def poll_interrupt_watch(watch):
        """Non-blocking 0ms check of EP 0x83 async interrupt; returns byte value or None."""
        if watch is None:
            return None
        xfer_ptr, buf, cb, state = watch
        tv = Timeval(0, 0)
        _libusb.libusb_handle_events_timeout_completed(_usb_ctx, ctypes.byref(tv), ctypes.byref(state["completed"]))
        if state["done"]:
            return state["byte"]
        return None

    def stop_interrupt_watch(watch):
        if watch is None:
            return
        xfer_ptr, buf, cb, state = watch
        if not state["done"] and _usb_ctx is not None:
            _libusb.libusb_cancel_transfer(xfer_ptr)
            deadline = time.time() + 0.25
            while not state["done"] and time.time() < deadline:
                tv = Timeval(0, 20000)
                _libusb.libusb_handle_events_timeout_completed(_usb_ctx, ctypes.byref(tv), ctypes.byref(state["completed"]))
        _libusb.libusb_free_transfer(xfer_ptr)

def read_ext(bank):
    res = ctrl_in(12, 0x008E, bank, 1)
    return res[0] if res else None

def write_indirect(addr):
    return ctrl_out(12, 0x0083, 0, bytes([addr]))

def read_indirect():
    res = ctrl_in(12, 0x0084, 0, 1)
    return res[0] if res else None

def poll_status_reg():
    write_indirect(0x41)
    read_ext(0x32)
    return read_indirect()

# HARD WATCHDOG / PANIC STOP
# Restores 0x7E=0x00, 0x5B=0x00, 0x02=0x18, 0x6C=0x12, 0xA6=0x08 ONCE without 0x0F reset
_panic_stopped = False

def panic_stop():
    global _panic_stopped
    if _panic_stopped:
        return
    _panic_stopped = True
    print("\n[WATCHDOG] Executing Hardware Safe Stop...")
    try:
        if is_device_open():
            # Cut PWM (0x7E=0), coils (0x5B=0), MTRPWR (0x02=0), SCAN_EN (0x01=0xA2), LEDs off (0x6C=0x12, 0xA6=0x08)
            ctrl_out(4, 0x0083, 0, bytes.fromhex("7e005b00020001a26c12a608"))
            print("[WATCHDOG] Safe state restored: 0x7E=0x00, 0x5B=0x00, 0x02=0x00, 0x01=0xA2, 0x6C=0x12, 0xA6=0x08.")
    except Exception as e:
        print(f"[WATCHDOG] Exception during panic stop: {e}")

atexit.register(panic_stop)

def sigint_handler(sig, frame):
    print("\n[!] Signal received (Ctrl+C / SIGTERM). Aborting...")
    panic_stop()
    close_usb_handles()
    sys.exit(1)

signal.signal(signal.SIGINT, sigint_handler)
signal.signal(signal.SIGTERM, sigint_handler)

def execute_paper_bite():
    print("[*] Executing verified 1:1 paper bite...")
    # Exact sequence from test_stream_block1.py / Task 1.1:
    ctrl_out(4, 0x0083, 0, bytes.fromhex("02186a323d003e003f00"))
    read_ext(0x32)
    ctrl_out(4, 0x0083, 0, bytes.fromhex("5b585c00"))
    read_ext(0x32)
    write_indirect(0x28)
    read_ext(0x32)
    ctrl_out(4, 0x0082, 0, bytes.fromhex("0100000000020000")) # FEED 512
    read_ext(0x32)
    with open('driver/motor_bite_real.bin', 'rb') as f:
        bite_payload = f.read()
    bulk_out(bite_payload)
    read_ext(0x24)
    ctrl_out(4, 0x0083, 0, bytes.fromhex("5b18")) # Hold current
    read_ext(0x32)
    ctrl_out(4, 0x0083, 0, bytes.fromhex("0f01"))
    read_ext(0x32)
    print("[+] Paper bite complete. Paper clamped in rollers.")

def arm_and_execute_bite():
    # Power optical paper sensor GPIOs so Reg 0x41 bit 3 works even on cold boot
    ctrl_out(4, 0x0083, 0, bytes.fromhex("6b326c126d406eff6fc0a608"))
    time.sleep(0.02)
    st41 = poll_status_reg()
    st21 = read_ext(0x21)
    print(f"[*] Sensor status: Reg 0x41 = 0x{st41:02X}, Bank 0x21 = 0x{st21:02X}")

    # Only trust Reg 0x41 bit 3 (active-low entry sensor, same as tools/native_bite.py)
    if st41 is not None and (st41 & 0x08) == 0:
        print(f"[*] Paper currently blocking slot (Reg 0x41=0x{st41:02X}).")
        print("[*] Please gently pull it out to arm the optical sensor...")
        while True:
            st41 = poll_status_reg()
            if st41 is not None and (st41 & 0x08) != 0:
                print(f"[+] Slot clear (Reg 0x41=0x{st41:02X}). Sensor ARMED!")
                break
            time.sleep(0.2)

    # Wait for fresh paper insertion (Reg 0x41 bit 3 transitions from 1 to 0)
    print("\n>>> INSERT PAPER INTO THE FRONT SCANNER SLOT <<<")
    while True:
        st41 = poll_status_reg()
        if st41 is not None and (st41 & 0x08) == 0:
            print(f"\n[+] Paper detected (Reg 0x41 = 0x{st41:02X})! Waiting 718ms settling delay...")
            time.sleep(0.718)
            execute_paper_bite()
            break
        time.sleep(0.01)

def wait_for_button_press():
    print("\n>>> PRESS THE SCAN BUTTON ON THE SCANNER TO PROCEED <<<")
    print("[*] Monitoring Extended Bank 0x21 for Button Press (bit 0x04)...")
    while True:
        val = read_ext(0x21)
        if val is not None and (val & 0x04) != 0:
            print(f"\n[!] BUTTON PRESSED! (Bank 0x21 = 0x{val:02X}, bit 0x04 active)")
            while True:
                val2 = read_ext(0x21)
                if val2 is not None and (val2 & 0x04) == 0:
                    print("[*] Button released. Proceeding to sequence...")
                    break
                time.sleep(0.01)
            break
        time.sleep(0.02)

SCAN_MODES = {
    "simplex_300_color": {
        "label": "SIMPLEX 300 DPI COLOR",
        "seq_path": "driver/exact_pre_stream_sequence.json",
        "seq_label": "Simplex 300 DPI Color (scan_full.pcapng)",
        "max_frame": 1888,
        "cmd_hex": "0000820040740000",
        "pix_len": 29696,
        "st_len": 64,
        "trailing_blocks": 26,
        "is_duplex": False,
        "eject_reg01": "01a2",
        "eject_regs": "021c6a7f3d003e3c3ffe",
        "default_output": "driver/standalone_raw.bin",
    },
    "duplex_300_color": {
        "label": "DUPLEX 300 DPI COLOR",
        "seq_path": "driver/exact_duplex_300_color_sequence.json",
        "seq_label": "Duplex 300 DPI Color (docuaction_duplex_300_color.pcapng)",
        "max_frame": None,
        "cmd_hex": "0000820080e80000",
        "pix_len": 59392,
        "st_len": 128,
        "trailing_blocks": 40,
        "is_duplex": True,
        "eject_reg01": "01b2",
        "eject_regs": "021c6a7f3d003e133fdc",
        "default_output": "driver/standalone_duplex_raw.bin",
    },
    "simplex_600_color": {
        "label": "SIMPLEX 600 DPI COLOR",
        "seq_path": "driver/exact_600_color_sequence.json",
        "seq_label": "Simplex 600 DPI Color (docuaction_600_color.pcapng)",
        "max_frame": None,
        "cmd_hex": "0000820080e80000",
        "pix_len": 59392,
        "st_len": 128,
        "trailing_blocks": 52,
        "is_duplex": False,
        "eject_reg01": "01a2",
        "eject_regs": "021c6a7f3d003e113fec",
        "default_output": "driver/standalone_600_raw.bin",
    },
    "simplex_300_gray": {
        "label": "SIMPLEX 300 DPI GRAYSCALE",
        "seq_path": "driver/exact_300_gray_sequence.json",
        "seq_label": "Simplex 300 DPI Grayscale (docuaction_300_bw.pcapng)",
        "max_frame": None,
        "cmd_hex": "00008200c0260000",
        "pix_len": 9728,
        "st_len": 192,
        "trailing_blocks": 26,
        "is_duplex": False,
        "eject_reg01": "01a2",
        "eject_regs": "021c6a7f3d003e153f4c",
        "default_output": "driver/standalone_gray_raw.bin",
    },
    "duplex_300_gray": {
        "label": "DUPLEX 300 DPI GRAYSCALE",
        "seq_path": "driver/exact_duplex_300_gray_sequence.json",
        "seq_label": "Duplex 300 DPI Grayscale (docuaction_duplex_300_gray.pcapng)",
        "max_frame": None,
        "cmd_hex": "00008200804d0000",
        "pix_len": 19456,
        "st_len": 384,
        "trailing_blocks": 40,
        "is_duplex": True,
        "eject_reg01": "01b2",
        "eject_regs": "021c6a7f3d003e143f4a",
        "default_output": "driver/standalone_duplex_gray_raw.bin",
    },
    "duplex_600_color": {
        "label": "DUPLEX 600 DPI COLOR",
        "seq_path": "driver/exact_600_duplex_color_sequence.json",
        "seq_label": "Duplex 600 DPI Color (docuaction_600_duplex_color.pcapng)",
        "max_frame": None,
        "cmd_hex": "0000820000d10100",
        "pix_len": 118784,
        "st_len": 256,
        "trailing_blocks": 80,
        "is_duplex": True,
        "eject_reg01": "01b2",
        "eject_regs": "021c6a7f3d003e123f4a",
        "default_output": "driver/standalone_600_duplex_raw.bin",
    },
    "duplex_600_gray": {
        "label": "DUPLEX 600 DPI GRAYSCALE",
        "seq_path": "driver/exact_600_duplex_gray_sequence.json",
        "seq_label": "Duplex 600 DPI Grayscale (docuaction_600_duplex_gray.pcapng)",
        "max_frame": None,
        "cmd_hex": "00008200009b0000",
        "pix_len": 39424,
        "st_len": 256,
        "trailing_blocks": 80,
        "is_duplex": True,
        "eject_reg01": "01b2",
        "eject_regs": "021c6a7f3d003e123f5a",
        "default_output": "driver/standalone_600_duplex_gray_raw.bin",
    },
}

def execute_exact_pre_stream_sequence(mode_cfg, no_shading=False):
    seq_path = mode_cfg["seq_path"]
    mode_label = mode_cfg["seq_label"]
    max_frame = mode_cfg["max_frame"]
    is_simplex_300_color = (mode_cfg is SCAN_MODES["simplex_300_color"])
    print(f"[*] Replaying exact pre-stream sequence for {mode_label}...")
    with open(seq_path, 'r') as f:
        seq = json.load(f)

    # Replay all setup frames prior to scan block streaming
    count = 0
    for action in seq:
        if max_frame is not None and action['frame'] > max_frame:
            break
        if action['type'] == 'ctrl_out':
            data_bytes = bytes.fromhex(action['data'])
            if no_shading and is_simplex_300_color and action['frame'] == 1231:
                data_bytes = bytes.fromhex("0183") # Clear bit 5 (DVDSET shading)
                print("[*] --no-shading: Overriding Frame 1231 Reg 0x01 = 0x83 (shading OFF)")
            ctrl_out(action['bReq'], action['wVal'], action['wIdx'], data_bytes)
            if is_simplex_300_color:
                if 977 <= action['frame'] <= 1043:
                    time.sleep(0.001)
                if action['frame'] == 1005:
                    time.sleep(0.055)
                elif action['frame'] == 1015:
                    time.sleep(0.002)
            count += 1
        elif action['type'] == 'ctrl_in':
            ctrl_in(action['bReq'], action['wVal'], action['wIdx'], action['len'])
            if is_simplex_300_color and action['frame'] == 1013:
                time.sleep(0.018)
            count += 1
        elif action['type'] == 'bulk_out':
            with open(action['payload_file'], 'rb') as pf:
                payload = pf.read()
            bulk_out(payload)
            count += 1
        elif action['type'] == 'wait_reg41':
            mask = action['mask']
            expected = action['expected']
            t_wait = time.time()
            polls = 0
            while True:
                val = poll_status_reg()
                polls += 1
                if val is not None and (val & mask) == expected:
                    dt_ms = (time.time() - t_wait) * 1000
                    print(f"[+] wait_reg41 (mask=0x{mask:02X}, exp=0x{expected:02X}) -> 0x{val:02X} in {polls} polls ({dt_ms:.1f}ms)")
                    break
                if (time.time() - t_wait) > 3.0:
                    last_str = f"0x{val:02X}" if val is not None else "None"
                    raise TimeoutError(f"wait_reg41 timeout at frame {action['frame']} (last={last_str}, mask=0x{mask:02X})")
                time.sleep(0.002)
            count += 1

    print(f"[+] Replayed {count} exact configuration actions (matrices, lamps, pre-feed).")

def execute_eject_sequence(mode_cfg, blocks_read=None):
    print(f"[*] Executing full reverse eject sequence ({mode_cfg['label']})...")
    try:
        ctrl_out(4, 0x0083, 0, bytes.fromhex(mode_cfg["eject_reg01"]))
        read_ext(0x20)
        if mode_cfg["is_duplex"] or mode_cfg is not SCAN_MODES["simplex_300_color"]:
            ctrl_out(4, 0x0083, 0, bytes.fromhex("7e00"))
            read_ext(0x20)
            ctrl_out(4, 0x0083, 0, bytes.fromhex("0340"))
            read_ext(0x20)
        ctrl_out(4, 0x0083, 0, bytes.fromhex("6c80"))
        read_ext(0x20)
        if blocks_read is not None and blocks_read > 0:
            per_blk = 19 if "600" in mode_cfg["label"] else 38
            steps = min(0xFFFFFF, max(3000, blocks_read * per_blk + 1300))
            eject_regs_hex = f"021c6a7f3d{(steps >> 16) & 0xFF:02x}3e{(steps >> 8) & 0xFF:02x}3f{steps & 0xFF:02x}"
        else:
            eject_regs_hex = mode_cfg["eject_regs"]
        ctrl_out(4, 0x0083, 0, bytes.fromhex(eject_regs_hex))
        read_ext(0x20)
        eject_file = 'driver/payloads/frame_4969_512.bin'
        ctrl_out(4, 0x0083, 0, bytes.fromhex("5b585c00"))
        read_ext(0x20)
        write_indirect(0x28)
        read_ext(0x20)
        ctrl_out(4, 0x0082, 0, bytes.fromhex("0100000000020000"))
        read_ext(0x20)
        with open(eject_file, 'rb') as f:
            eject_payload = f.read()
        bulk_out(eject_payload)
        read_ext(0x18)
        ctrl_out(4, 0x0083, 0, bytes.fromhex("5b18"))
        read_ext(0x20)
        ctrl_out(4, 0x0083, 0, bytes.fromhex("0f01"))
        read_ext(0x20)
        # Wait for eject motor move to finish
        t_ej = time.time()
        while (time.time() - t_ej) < 8.0:
            st = poll_status_reg()
            if st is not None and (st & 0x01) == 0:
                break
            time.sleep(0.02)
        print(f"[+] Reverse eject complete in {(time.time()-t_ej)*1000:.0f}ms.")
    except Exception as e:
        print(f"[!] Eject sequence error: {e}")

def run_block_scan(mode_cfg, max_blocks=600, timeout_ms=1000, output_path=None, do_eject=True, dynamic_eop=True):
    total_data = bytearray()
    int_watch = start_interrupt_watch() if dynamic_eop else None
    trailing_left = None
    TRAILING_BLOCKS_AFTER_SENSOR = mode_cfg["trailing_blocks"]
    cmd_hex = mode_cfg["cmd_hex"]
    pix_len = mode_cfg["pix_len"]
    st_len = mode_cfg["st_len"]
    blk_len = pix_len + st_len
    output_path = output_path or mode_cfg["default_output"]

    try:
        for block_idx in range(1, max_blocks + 1):
            # Check EP 0x83 paper exit interrupt (0x20)
            if int_watch is not None and trailing_left is None:
                irq_byte = poll_interrupt_watch(int_watch)
                if irq_byte is not None:
                    print(f"[*] EP 0x83 Event: 0x{irq_byte:02X} at block {block_idx}")
                    if (irq_byte & 0x20) != 0 and block_idx >= 10:
                        trailing_left = TRAILING_BLOCKS_AFTER_SENSOR
                        print(f"[+] Trailing edge cleared sensor (EP 0x83=0x{irq_byte:02X})! Reading {TRAILING_BLOCKS_AFTER_SENSOR} trailing blocks to CIS...")
                    else:
                        stop_interrupt_watch(int_watch)
                        int_watch = start_interrupt_watch()
            # Command 0x82 for block size
            ctrl_out(4, 0x0082, 0, bytes.fromhex(cmd_hex))
            # read_ext(0x20) (1 byte)
            read_ext(0x20)

            # Transfer 1: pixel data, Transfer 2: status trailer
            t0 = time.time()
            pixels = bulk_in_exact(pix_len, timeout_ms=timeout_ms)
            dt = (time.time() - t0) * 1000

            if pixels is None or len(pixels) < pix_len:
                got = len(pixels) if pixels else 0
                print(f"[!] TIMEOUT / SHORT READ on Block {block_idx} pixels: got {got}/{pix_len} bytes within {timeout_ms}ms!")
                return False

            status = bulk_in_exact(st_len, timeout_ms=timeout_ms)
            if status is None or len(status) < st_len:
                got_st = len(status) if status else 0
                print(f"[!] TIMEOUT / SHORT READ on Block {block_idx} status: got {got_st}/{st_len} bytes (pixels OK: {len(pixels)} B)!")
                status = status or (b"\x00" * st_len)

            total_data.extend(pixels)
            total_data.extend(status)

            min_p = min(pixels)
            max_p = max(pixels)
            avg_p = sum(pixels) / len(pixels)
            st_hex = status[:8].hex()

            if block_idx == 1 or block_idx % 25 == 0 or trailing_left is not None:
                print(f"[+] Block {block_idx:03d}/{max_blocks:03d} | Received: {blk_len} B in {dt:5.1f}ms | "
                      f"Pixels: min={min_p:3d}, max={max_p:3d}, mean={avg_p:5.1f} | Status: {st_hex}")

            if block_idx == 1:
                print("\n" + "=" * 55)
                print("  PHYSICAL CIS SENSOR & LAMP VERIFICATION (BLOCK 1)")
                print("=" * 55)
                print(f"  Pixel range: [{min_p} .. {max_p}] (0-255)")
                print(f"  Average luminance: {avg_p:.2f}")
                if max_p > 50:
                    print(f"  --> CIS LAMP IS VERIFIED ACTIVE! (Max luminance: {max_p})")
                else:
                    print(f"  --> Warning: Low pixel values (Max luminance: {max_p})")
                print("=" * 55 + "\n")

            if trailing_left is not None:
                trailing_left -= 1
                if trailing_left <= 0:
                    print(f"[+] Dynamic end-of-page reached at block {block_idx}!")
                    break

        with open(output_path, "wb") as f:
            f.write(total_data)
        blocks_read = len(total_data) // blk_len
        print(f"[+] Successfully captured {len(total_data)} bytes ({blocks_read} blocks) to {output_path}")

        if do_eject:
            execute_eject_sequence(mode_cfg, blocks_read=blocks_read)

        return True

    finally:
        stop_interrupt_watch(int_watch)
        panic_stop()

def resolve_mode_key(duplex, dpi600, gray):
    if dpi600 and duplex and gray:
        return "duplex_600_gray"
    if dpi600 and duplex:
        return "duplex_600_color"
    if dpi600 and gray:
        raise ValueError("--600dpi --gray requires --duplex (Simplex 600 DPI Grayscale not captured).")
    if dpi600:
        return "simplex_600_color"
    if duplex and gray:
        return "duplex_300_gray"
    if duplex:
        return "duplex_300_color"
    if gray:
        return "simplex_300_gray"
    return "simplex_300_color"

def main():
    global _panic_stopped
    parser = argparse.ArgumentParser(description="Plustek D600 Fail-Safe Stream Driver")
    parser.add_argument("--max-blocks", type=int, default=600, help="Safety ceiling of blocks to acquire (default: 600)")
    parser.add_argument("--timeout-ms", type=int, default=1000, help="Per-block timeout in ms (default: 1000)")
    parser.add_argument("--output", type=str, default=None, help="Output raw binary path")
    parser.add_argument("--no-eject", action="store_true", help="Skip post-scan eject sequence")
    parser.add_argument("--bite-only", action="store_true", help="Only test paper bite and button press without scanning")
    parser.add_argument("--no-shading", action="store_true", help="Disable digital shading correction (Reg 0x01 = 0x83)")
    parser.add_argument("--fixed-blocks", action="store_true", help="Disable dynamic EP 0x83 end-of-page stop")
    parser.add_argument("--duplex", action="store_true", help="Enable Duplex 300 DPI (Front + Rear CIS)")
    parser.add_argument("--600dpi", dest="dpi600", action="store_true", help="Enable Simplex 600 DPI Color (2480 px width)")
    parser.add_argument("--gray", action="store_true", help="Enable 300 DPI 8-bit Grayscale (Simplex or Duplex)")
    args = parser.parse_args()

    try:
        mode_key = resolve_mode_key(args.duplex, args.dpi600, args.gray)
    except ValueError as e:
        parser.error(str(e))
    mode_cfg = SCAN_MODES[mode_key]
    output_path = args.output or mode_cfg["default_output"]

    print("=" * 65)
    print(f"  PLUSTEK D600 — {mode_cfg['label']} DRIVER")
    print(f"  Max Blocks: {args.max_blocks} | Timeout: {args.timeout_ms}ms | Output: {output_path}")
    print("  Protected by Non-Blocking Overlapped I/O & Automatic Safe Watchdog")
    print("=" * 65)

    open_usb_handles()
    _panic_stopped = False

    try:
        # 1. Arm sensor and execute bite on genuine insertion
        arm_and_execute_bite()

        # 2. Button Press
        wait_for_button_press()

        if args.bite_only:
            print("[+] Bite and Button test complete! Exiting as requested by --bite-only.")
            return

        # 3. Pre-stream exact sequence replay
        execute_exact_pre_stream_sequence(mode_cfg, no_shading=args.no_shading)

        # 4. Block Acquisition Loop (dynamic EP 0x83 end-of-page or --max-blocks ceiling)
        run_block_scan(mode_cfg, max_blocks=args.max_blocks, timeout_ms=args.timeout_ms,
                       output_path=output_path, do_eject=(not args.no_eject),
                       dynamic_eop=(not args.fixed_blocks))

    finally:
        panic_stop()
        close_usb_handles()
        print("[*] USB session closed cleanly.")

if __name__ == '__main__':
    main()
