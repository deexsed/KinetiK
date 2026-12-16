"""Linux slot lifecycle with isolated child processes. Run from a temporary directory."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "deployment/linux"))
import host


class SlotTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(dir=Path.cwd())
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.server = self.root / "server"
        self.config = self.root / "config.json"
        self.slot = host.Host(dict(state=str(self.root), mapRoot=str(self.root),
                                   server=str(self.server), listen="127.0.0.1:0", tdm="30,3,1"))
        self.config.write_text(json.dumps(self.slot.config))
        self.health = self.root / "health.json"
        self.closed = []
        self.phases = []
        self.clock = 100

    def probe(self):
        return subprocess.run([sys.executable, "-B", host.__file__, "--health", self.config],
                              stdout=subprocess.PIPE, timeout=5).returncode

    def run_slot(self, scripts, expire):
        def backend(command, data):
            if command == "--allocate":
                index, script = next(assignments)
                self.assertEqual(len(self.closed), index)
                self.server.write_text("#!/bin/sh\n" + script + "\n")
                self.server.chmod(0o700)
                return dict(admission=dict(matchId=index), lineup={})
            self.assertEqual(command, "--instance")
            if data["state"] == "closed":
                self.closed.append(data["matchId"])
                if len(self.closed) == len(scripts):
                    self.slot.stop.set()

        def status(phase):
            host.Host.status(self.slot, phase)
            self.phases.append(phase)
            if phase == expire and not self.closed:
                self.clock += 200

        assignments = enumerate(scripts)
        with patch.object(host, "pool", return_value={}), patch.object(host, "time") as clock:
            clock.time.side_effect = time.time
            clock.monotonic.side_effect = lambda: self.clock
            self.slot.backend = backend
            self.slot.status = status
            self.slot.serve()

    def test_missing_driver_then_finished_match(self):
        self.run_slot(["echo listening_udp=1; exec sleep 10",
                       "echo listening_udp=1; echo match_started_tick=1; echo match_finished_tick=2"],
                      "assembling")
        self.assertEqual(self.closed, [0, 1])
        self.assertEqual(self.phases.count("delivering"), 1)
        self.assertEqual(self.slot.count, 1)
        self.assertEqual(self.phases[-1], "stopped")
        self.assertEqual(self.probe(), 1)

    def test_active_timeout(self):
        with self.assertRaises(TimeoutError):
            self.run_slot(["echo listening_udp=1; echo match_started_tick=1; exec sleep 10"], "running")
        self.assert_failed()

    def test_startup_timeout(self):
        with self.assertRaises(TimeoutError):
            self.run_slot(["exec sleep 10"], "starting")
        self.assert_failed()

    def test_server_exit(self):
        with self.assertRaises(RuntimeError):
            self.run_slot(["echo listening_udp=1; exit 3"], None)
        self.assert_failed()

    def assert_failed(self):
        self.assertEqual(self.closed, [0])
        self.assertEqual(self.slot.count, 0)
        self.assertEqual(json.loads(self.health.read_bytes())["state"], "failed")
        self.assertEqual(self.probe(), 1)

    def test_health(self):
        self.slot.status("assembling")
        self.assertEqual(self.probe(), 0)
        self.slot.status("unknown")
        self.assertEqual(self.probe(), 1)
        self.health.write_text(json.dumps(dict(state="running", timestamp=time.time()-60)))
        self.assertEqual(self.probe(), 1)


if __name__ == "__main__":
    unittest.main()
