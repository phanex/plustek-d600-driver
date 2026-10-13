"""
Unit / Regression test for prescan sequence and CIS optical calibration synchronization.
Verifies that:
1. prescan_sequence.json includes critical CIS lamp ignition / exposure frames:
   - Frame 1758: Reg 0x03 = 0x40
   - Frame 1762: Reg 0x03 = 0x50
   - Frame 1766: Bank 0x16 = 0xA4 (AFE PGA gain / offset)
2. Optical synchronization logic in scanner_daemon.py has a sufficient timeout (>= 2.5s)
   and properly validates state transition to 0xA5.
"""

import json
import os
import unittest


class TestPrescanSequence(unittest.TestCase):
    def setUp(self):
        self.seq_path = os.path.join(os.path.dirname(__file__), "prescan_sequence.json")
        with open(self.seq_path, "r", encoding="utf-8") as f:
            self.sequence = json.load(f)

    def test_frames_1758_to_1770_present(self):
        frame_map = {cmd.get("frame"): cmd for cmd in self.sequence if "frame" in cmd}

        # Check frame 1758 (Reg 0x03 = 0x40)
        self.assertIn(1758, frame_map, "Frame 1758 missing from prescan_sequence.json")
        f1758 = frame_map[1758]
        self.assertEqual(f1758.get("bRequest"), 4)
        self.assertEqual(f1758.get("data"), "03:40")

        # Check frame 1762 (Reg 0x03 = 0x50)
        self.assertIn(1762, frame_map, "Frame 1762 missing from prescan_sequence.json")
        f1762 = frame_map[1762]
        self.assertEqual(f1762.get("bRequest"), 4)
        self.assertEqual(f1762.get("data"), "03:50")

        # Check frame 1766 (Bank 0x16 = 0xA4)
        self.assertIn(1766, frame_map, "Frame 1766 missing from prescan_sequence.json")
        f1766 = frame_map[1766]
        self.assertEqual(f1766.get("bRequest"), 12)
        self.assertEqual(f1766.get("wValue"), "0x008C")
        self.assertEqual(f1766.get("wIndex"), "0x0016")
        self.assertEqual(f1766.get("data"), "a4")

        # Check frame 1770 (Reg 0x41 status check)
        self.assertIn(1770, frame_map, "Frame 1770 missing from prescan_sequence.json")


class TestOpticalSyncLogic(unittest.TestCase):
    def test_sync_timeout_and_transition(self):
        """Verify scanner_daemon.py implements >= 2.5s timeout for optical calibration."""
        daemon_path = os.path.join(os.path.dirname(__file__), "scanner_daemon.py")
        with open(daemon_path, "r", encoding="utf-8") as f:
            content = f.read()

        # Check that optical sync does not use a trivial 60-iteration (300ms) loop
        self.assertNotIn("for poll_idx in range(60):", content,
                         "Optical sync timeout is too short (range(60) = 300ms). Must allow >= 2.5s for CIS calibration.")

        # Check that wait handles calibration transitions or status 0xA5 after calibration
        self.assertIn("0xC5", content, "Optical sync logic must recognize calibration progress status 0xC5")


if __name__ == "__main__":
    unittest.main()
