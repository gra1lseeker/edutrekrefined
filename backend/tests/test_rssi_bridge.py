#!/usr/bin/env python3

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from receiver_bridge import EVENTS, OBSERVATIONS, ReceiverBridge
from rssi_filter import MODES, FilterConfig, RssiFilter

EPOCH = 1_800_000_000_000


class FilterTest(unittest.TestCase):
    def test_constant_signal_and_sustained_step(self):
        for mode in MODES:
            with self.subTest(mode=mode):
                smoother = RssiFilter(FilterConfig(mode))
                for i in range(10):
                    self.assertAlmostEqual(smoother.update(-80, i * 250), -80)
                for i in range(10, 30):
                    value = smoother.update(-59, i * 250)
                    self.assertTrue(-80 <= value <= -59)
                self.assertAlmostEqual(value, -59, delta=1)
                self.assertEqual(smoother.samples, 30)

    def test_causal_hampel_suppresses_single_spike(self):
        smoother = RssiFilter(FilterConfig("hampel-ema"))
        for i in range(5):
            smoother.update(-80, i * 250)
        self.assertEqual(smoother.update(-35, 1250), -80)

    def test_gap_resets_all_modes(self):
        for mode in MODES:
            with self.subTest(mode=mode):
                smoother = RssiFilter(FilterConfig(mode))
                smoother.update(-65, 0)
                smoother.update(-62, 200)
                self.assertEqual(smoother.update(-93, 4200), -93)
                self.assertEqual(smoother.samples, 1)


class BridgeTest(unittest.TestCase):
    def setUp(self):
        self.bridge = ReceiverBridge(FilterConfig("median"), now_ms=lambda: EPOCH)

    def observation(self, line):
        (path, payload), = self.bridge.parse_line(line)
        self.assertEqual(path, OBSERVATIONS)
        return payload

    def test_new_and_legacy_input(self):
        path_a, path_b = self.bridge.parse_line("ENTER,S01,T01,-61,100")
        self.assertEqual(path_a[0], OBSERVATIONS)
        self.assertEqual(path_b[0], EVENTS)
        self.assertEqual(path_a[1]["ts_ms"], EPOCH)
        data = self.observation("OBS,S01,T01,300,-77")
        self.assertEqual(data["rssi"], -77)
        self.assertEqual(data["ts_ms"], EPOCH + 200)
        self.assertEqual(data["filter"]["samples"], 2)

        (event,) = self.bridge.parse_line("CLICK_SEEN,S01,T01,-77,300")
        self.assertEqual(event[0], EVENTS)
        self.assertEqual(event[1]["rssi_a"], -77)
        (exchange,) = self.bridge.parse_line("CONTACT_EXCHANGE,T01,T02,300,S01")
        self.assertEqual(exchange[1]["kind"], "exchange")
        self.assertEqual(exchange[1]["tag_b"], "T02")
        (leave,) = self.bridge.parse_line("LEAVE,S01,T01,4321")
        self.assertEqual(leave[1]["kind"], "leave")

    def test_state_is_independent_and_survives_rescan(self):
        self.observation("OBS,R01,T01,100,-62")
        self.observation("OBS,R01,T01,200,-64")
        for independent in ("OBS,R01,T02,300,-90", "OBS,R02,T01,300,-90"):
            self.assertEqual(self.observation(independent)["filter"]["smoothed"], -90)
        self.bridge.parse_line("READY,SCAN,R01")
        self.assertEqual(self.observation("OBS,R01,T01,400,-63")["filter"]["samples"], 3)
        self.bridge.parse_line("BOOT,R01")
        self.assertEqual(self.observation("OBS,R01,T01,20,-90")["filter"]["samples"], 1)
        self.assertEqual(self.observation("OBS,R02,T01,400,-90")["filter"]["samples"], 2)

    def test_wrap_and_legacy_reboot(self):
        first = self.observation("OBS,R01,T01,4294967200,-60")
        wrapped = self.observation("OBS,R01,T01,100,-65")
        self.assertEqual(wrapped["ts_ms"] - first["ts_ms"], 196)
        self.assertEqual(wrapped["filter"]["samples"], 2)
        restarted = self.observation("OBS,R01,T01,10,-90")
        self.assertEqual(restarted["filter"]["samples"], 1)

    def test_invalid_input_and_server_fallback(self):
        for line in ("OBS,R01,T01,10,-999", "OBS,R01,T01,-10,-80",
                     "OBS,R01,T01,nan,-70", "OBS,,T01,10,-70", "NEAREST,NONE"):
            self.assertEqual(self.bridge.parse_line(line), [])
        bridge = ReceiverBridge(None, now_ms=lambda: EPOCH)
        (request,) = bridge.parse_line("OBS,R01,T01,10,-80")
        self.assertNotIn("filter", request[1])


if __name__ == "__main__":
    unittest.main()
