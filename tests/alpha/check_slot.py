"""Linux slot lifecycle with isolated child processes. Run from a temporary directory."""
import json
import multiprocessing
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

    def test_private_inputs_are_sealed_and_anonymous(self):
        self.server.write_text(f"#!{sys.executable} -B\n" + """
import fcntl, json, sys
from pathlib import Path

for option in ("--lineup", "--admission"):
    path = Path(sys.argv[sys.argv.index(option) + 1])
    assert path.parent == Path("/proc/self/fd")
    with path.open("rb") as source:
        assert source.seekable()
        assert json.load(source)["kind"] == option
        seals = fcntl.fcntl(source, fcntl.F_GET_SEALS)
        required = fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL
        assert seals & required == required
print("ready", flush=True)
""")
        self.server.chmod(0o700)
        assignment = {name: {"kind": "--" + name} for name in ("lineup", "admission")}
        before = set(self.root.iterdir())
        descriptors = Path("/proc/self/fd")
        count = len(list(descriptors.iterdir()))
        with self.slot.start_server(assignment) as process:
            output, _ = process.communicate(timeout=5)
            self.assertEqual(process.returncode, 0)
            self.assertEqual(output, b"ready\n")
        with self.assertRaises(KeyError):
            self.slot.start_server({"lineup": {}})
        self.server.unlink()
        with self.assertRaises(FileNotFoundError):
            self.slot.start_server(assignment)
        self.assertEqual(len(list(descriptors.iterdir())), count)
        self.assertEqual(set(self.root.iterdir()), before - {self.server})

    def assert_failed(self):
        self.assertEqual(self.closed, [0])
        self.assertEqual(self.slot.count, 0)
        self.assertEqual(json.loads(self.health.read_bytes())["state"], "failed")
        self.assertEqual(self.probe(), 1)

    def test_health(self):
        def run():
            self.slot.status("assembling")
            self.assertEqual(self.probe(), 0)
            self.slot.status("unknown")
            self.assertEqual(self.probe(), 1)
            for offset in (-60, 60):
                with patch.object(host.time, "time", return_value=time.time() + offset):
                    self.slot.status("running")
                self.assertEqual(self.probe(), 1)
            self.slot.status("idle")
            self.assertEqual(self.probe(), 0)

        self.slot.run = run
        self.slot.serve()
        self.assertEqual(self.probe(), 1)

    def test_killed_slot_is_unhealthy_before_timeout(self):
        context = multiprocessing.get_context("fork")
        ready = context.Event()

        def run():
            self.slot.status("running")
            ready.set()
            self.slot.stop.wait(15)

        self.slot.run = run
        process = context.Process(target=self.slot.serve)
        process.start()
        try:
            self.assertTrue(ready.wait(5))
            self.assertEqual(self.probe(), 0)
            before = self.health.read_bytes()
        finally:
            process.kill()
            process.join(5)
        self.assertFalse(process.is_alive())
        self.assertEqual(self.health.read_bytes(), before)
        self.assertLess(time.time() - json.loads(before)["timestamp"], 55)
        self.assertEqual(self.probe(), 1)

    def test_snapshot_replaced_during_probe(self):
        load = json.load

        def read(snapshot):
            data = load(snapshot)
            if data["state"] == "idle":
                self.slot.status("assembling")
            return data

        def run():
            self.slot.status("idle")
            with patch.object(host.json, "load", side_effect=read):
                data, healthy = self.slot.health()
            self.assertTrue(healthy)
            self.assertEqual(data["state"], "assembling")

        self.slot.run = run
        self.slot.serve()


if __name__ == "__main__":
    unittest.main()
