"""
Unit test for USB Bulk Endpoint 0x81 recovery and stall prevention.
Verifies that:
1. scanner_daemon.py invokes dev.clear_halt(0x81) during scan cleanup / stream finish.
2. Under mock USBTimeoutError conditions, clear_halt(0x81) is guaranteed to execute.
"""

import os
import sys
import unittest
from unittest.mock import MagicMock, patch
import usb.core

sys.path.insert(0, os.path.dirname(__file__))

class TestEndpointRecovery(unittest.TestCase):
    def test_clear_halt_present_in_daemon(self):
        daemon_path = os.path.join(os.path.dirname(__file__), "scanner_daemon.py")
        with open(daemon_path, "r", encoding="utf-8") as f:
            content = f.read()
        self.assertIn("clear_halt(0x81)", content,
                      "scanner_daemon.py must call dev.clear_halt(0x81) to recover bulk IN endpoint from stalls.")

    def test_clear_halt_called_on_scan_completion(self):
        from scanner_daemon import D600Daemon
        daemon = D600Daemon()
        daemon.dev = MagicMock()
        daemon.prescan_cmds = []
        daemon.payloads = {}
        daemon.read_ext = MagicMock()
        daemon.write_indirect = MagicMock()
        daemon.read_indirect = MagicMock(return_value=0xA5)
        daemon.execute_reverse_eject = MagicMock()
        daemon.release_motor_coils = MagicMock()

        # Simulate read raising USBTimeoutError on first line
        daemon.dev.read.side_effect = usb.core.USBTimeoutError("Connection timed out")

        # Execute scan
        daemon.execute_scan(mode="SIMPLEX")

        # Verify clear_halt was called with 0x81
        daemon.dev.clear_halt.assert_any_call(0x81)

if __name__ == "__main__":
    unittest.main()
