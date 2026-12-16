"""Regression checks for the local capacity decision. Run on the Linux host."""
import json
from pathlib import Path
import unittest

from report import session_gates


class CapacityChecks(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        path = Path(__file__).resolve().parents[3] / "docs/roadmap/phase-14-knet8.json"
        cls.report = json.loads(path.read_bytes())
        cls.healthy = cls.report["runs"][0]["sessions"][0]

    def test_observed_pauses(self):
        runs = self.report["runs"] + [self.report["repeat"]]
        for run, expected in zip(runs, (True, True, False, False, False), strict=True):
            gates = session_gates(run["sessions"], run["manifest"]["players"])
            self.assertTrue(gates["tick"])
            self.assertEqual(gates["cadence"], expected)
            self.assertEqual(run["passed"], expected)
        self.assertEqual(self.report["local_limit_16"], 2)

    def test_single_late_session(self):
        at_limit = dict(self.healthy, tick_gap_max_ns=66_666_666, overruns=0)
        self.assertTrue(session_gates([at_limit], 16)["cadence"])
        for violation in (dict(tick_gap_max_ns=66_666_667), dict(overruns=1)):
            gates = session_gates([self.healthy, at_limit | violation], 16)
            self.assertFalse(gates["cadence"])
            self.assertTrue(gates["tick"])

    def test_public_network_limits(self):
        limits = dict(peak_peer_tx_Bps=20480, peak_match_tx_Bps=327680, snapshot_bytes=1100,
                      snapshots_over_1100=0, peak_reliable_bytes=4096, peak_reliable_age_ms=500)
        at_limit = self.healthy | limits
        self.assertTrue(session_gates([at_limit], 16)["network"])
        for field, value in limits.items():
            with self.subTest(field=field):
                sessions = [self.healthy, at_limit | {field:value+1}]
                self.assertFalse(session_gates(sessions, 16)["network"])
                self.assertNotIn("network", session_gates(sessions, 32))


if __name__ == "__main__":
    unittest.main()
