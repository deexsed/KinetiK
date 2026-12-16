"""Verify attribution of a stalled log consumer on a local Linux server."""
import argparse
import os
from pathlib import Path
import selectors
import subprocess
import tempfile
import time

from report import fields, gap_diagnostics, MAX_TICK_GAP_NS
from run import client_environment, require


def capture(server, arena, port, folder):
    command = [server, "--map", arena/"linux-server.kpak", "--lineup", arena/"lineup.json",
               "--listen-test", f"127.0.0.1:{port}", "--tdm", "30,3,1",
               "--result-db", folder/"results.sqlite"]
    env = dict(client_environment(), KINETIK_TICK_SAMPLES="1")
    log = bytearray()
    with subprocess.Popen(command, stdout=subprocess.PIPE, env=env, pipesize=4096,
                          bufsize=0) as child, selectors.DefaultSelector() as events:
        events.register(child.stdout, selectors.EVENT_READ)

        def read_until(marker):
            deadline = time.monotonic()+15
            while marker not in log:
                require(events.select(max(0,deadline-time.monotonic())), "Server output timed out")
                chunk = os.read(child.stdout.fileno(), 8192)
                require(chunk, "Server closed its log")
                log.extend(chunk)
                require(len(log)<1024*1024, "Unexpected log volume")

        try:
            read_until(b"listening_udp=")
            # The pipe holds fewer than 60 samples. Block the writer, then
            # drain it until the following sample accounts for that write.
            time.sleep(2)
            read_until(b"sample=100 ")
            child.terminate()
            remaining,_ = child.communicate(timeout=5)
            log.extend(remaining)
            require(child.returncode==0, "Server did not shut down cleanly")
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
    return log.decode().splitlines()


def check(lines):
    rows = [{k:int(v) for k,v in fields(line).items()} for line in lines if line.startswith("sample=")]
    require(len(rows)>=100 and all(row["sample"]==i for i,row in enumerate(rows,1)),
            "Incomplete server timing log")
    gaps = [b["end_ns"]-a["end_ns"] for a,b in zip(rows,rows[1:])]
    worst = gaps.index(max(gaps))
    detail = gap_diagnostics(rows[1:], gaps, worst)
    require(detail, "Server did not emit the timing breakdown")
    delay = detail["tick_gap_output_ns"]
    require(delay>MAX_TICK_GAP_NS and delay*2>gaps[worst], "Log stall attributed to the wrong interval")
    require(any(int(fields(line)["overruns"]) for line in lines if line.startswith("tick=")),
            "Scheduler did not report the forced delay")
    print(f"gap_ns={gaps[worst]} output_ns={delay} tick={rows[worst+1]['sample']}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path)
    parser.add_argument("arena", type=Path)
    parser.add_argument("--port", type=int, default=29590)
    args = parser.parse_args()
    require(1024<=args.port<=65535, "Invalid UDP port")
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as tmp:
        check(capture(args.server.resolve(strict=True), args.arena.resolve(strict=True), args.port, Path(tmp)))
