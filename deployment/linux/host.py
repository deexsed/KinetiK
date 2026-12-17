"""One Linux UDP slot. All paths and hashes come from the operator, never players."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import selectors
import signal
import subprocess as sp
import tempfile
import time
from threading import Event

FILES = ("map.json", "lineup.json", "linux-server.kpak")


def pins(folder):
    result = {}
    for name in FILES:
        with (folder / name).open("rb") as stream:
            result[name] = hashlib.file_digest(stream, "sha256").hexdigest()
    return result


def pool(config):
    root = Path(config["mapRoot"])
    if config["version"] != 1 or config["sha256"] != pins(root):
        raise ValueError("Unsupported configuration or untrusted map")
    metadata = json.loads((root / "map.json").read_bytes())
    lineup = json.loads((root / "lineup.json").read_bytes())
    if metadata["players"] != len(lineup["vehicles"]):
        raise ValueError("Seat count mismatch")
    return dict(map=metadata["id"], revision=metadata["revision"], lineup=lineup,
                protocol=8, endpoint=config["endpoint"])


class Host:
    def __init__(self, config):
        self.config = config
        self.state = Path(config["state"])
        self.db = self.state / "results.sqlite"
        self.stop = Event()
        self.count = 0
        self.snapshot = None

    def status(self, phase):
        temp = self.state / "health.tmp"
        # Publish the lock with the snapshot. A killed slot releases it immediately.
        snapshot = temp.open("w", encoding="utf-8")
        try:
            fcntl.flock(snapshot, fcntl.LOCK_EX | fcntl.LOCK_NB)
            json.dump(dict(state=phase, completed=self.count, draining=self.stop.is_set(),
                           timestamp=int(time.time())), snapshot)
            snapshot.flush()
            temp.replace(self.state / "health.json")
        except BaseException:
            snapshot.close()
            raise
        previous, self.snapshot = self.snapshot, snapshot
        if previous:
            previous.close()

    def health(self):
        path = self.state / "health.json"
        live = {"recovering", "idle", "starting", "assembling", "running", "finished", "delivering"}
        for _ in range(2):
            with path.open("rb") as snapshot:
                data = json.load(snapshot)
                try:
                    fcntl.flock(snapshot, fcntl.LOCK_SH | fcntl.LOCK_NB)
                except BlockingIOError:
                    return data, data["state"] in live and 0 <= time.time() - data["timestamp"] < 55
                # A concurrent publisher may already have replaced this inode.
                if os.path.samestat(os.fstat(snapshot.fileno()), path.stat()):
                    break
        return data, False

    def backend(self, command, data):
        return json.loads(sp.check_output([self.config["backend"], command],
                                          input=json.dumps(data).encode(), timeout=10))

    def deliver(self):
        c = self.config
        if self.db.exists():
            sp.run([c["sender"], self.db, c["resultOrigin"], c["ca"], c["certificate"], c["key"]],
                   timeout=45, check=True)

    def match(self, assignment, work):
        c = self.config
        admission = assignment["admission"]
        match_id = admission["matchId"]
        for name in ("lineup", "admission"):
            (work / name).write_bytes(json.dumps(assignment[name]).encode())
        args = [c["server"], "--map", Path(c["mapRoot"]) / FILES[2], "--listen-test", c["listen"],
                "--tdm", c["tdm"], "--result-db", self.db, "--lineup", work / "lineup",
                "--admission", work / "admission"]
        deadline = time.monotonic() + 60
        renew = None
        phase = "starting"
        pending = b""
        environment = {k: v for k, v in os.environ.items() if not k.startswith("PG")}
        with selectors.DefaultSelector() as events, sp.Popen(args, stdout=sp.PIPE, env=environment) as process:
            try:
                events.register(process.stdout, selectors.EVENT_READ)
                while True:
                    now = time.monotonic()
                    if now >= deadline and phase != "assembling":
                        raise TimeoutError("Match deadline exceeded")
                    if renew is not None and renew <= now < deadline:
                        self.backend("--instance", dict(matchId=match_id, state="ready"))
                        renew = now + 15
                    self.status(phase)
                    # Drain any start or exit notification queued at the assembly deadline.
                    if not events.select(max(0, min(1, deadline - now))):
                        if now >= deadline and process.poll() is None:
                            print("assembly_timeout=1", flush=True)
                            return False
                        continue
                    data = os.read(process.stdout.fileno(), 16384)
                    if not data:
                        break
                    os.write(1, data)
                    *lines, pending = (pending + data).split(b"\n")
                    if len(pending) > 65536:
                        raise ValueError("Server log line too long")
                    for line in lines:
                        if line.startswith(b"listening_udp="):
                            phase = "assembling"
                            renew = 0
                        elif line.startswith(b"match_started_tick="):
                            phase = "running"
                            deadline = now + int(c["tdm"].split(",")[0]) + 90
                        elif line.startswith(b"match_finished_tick="):
                            phase = "finished"
                            try:
                                self.deliver()
                            except (sp.CalledProcessError, sp.TimeoutExpired):
                                print("result_pending=1", flush=True)
                if process.wait(timeout=5) or phase != "finished":
                    raise RuntimeError("Match stopped without a committed result")
                return True
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=5)
                    except sp.TimeoutExpired:
                        process.kill()

    def serve(self):
        self.state.mkdir(mode=0o700, exist_ok=True, parents=True)
        with (self.state / "slot.lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            try:
                self.run()
            except Exception:
                self.status("failed")
                raise
            finally:
                if self.snapshot:
                    self.snapshot.close()
                    self.snapshot = None

    def run(self):
        config = pool(self.config)
        self.status("recovering")
        self.deliver()
        while not self.stop.is_set():
            self.status("idle")
            while not self.stop.is_set():
                assignment = self.backend("--allocate", config)
                if assignment.get("state") != "waiting":
                    break
                self.status("idle")
                self.stop.wait(1)
            else:
                break
            try:
                # Content may have changed during a long wait in the queue.
                pool(self.config)
                with tempfile.TemporaryDirectory(dir=self.state) as folder:
                    if not self.match(assignment, Path(folder)):
                        continue
            finally:
                self.backend("--instance", dict(matchId=assignment["admission"]["matchId"], state="closed"))
            self.status("delivering")
            self.deliver()
            self.count += 1
        self.status("stopped")


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--pins", action="store_true")
    group.add_argument("--health", action="store_true")
    args = parser.parse_args()
    if args.pins:
        print(json.dumps(pins(args.path)))
    else:
        host = Host(json.loads(args.path.read_bytes()))
        if args.health:
            health, healthy = host.health()
            print(json.dumps(health))
            raise SystemExit(int(not healthy))
        signal.signal(signal.SIGTERM, lambda *_: host.stop.set())
        host.serve()
