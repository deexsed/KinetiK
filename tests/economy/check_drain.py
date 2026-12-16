"""Exercise SIGTERM and receipt recovery on a disposable Linux duel slot."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing, contextmanager
import json
import os
from pathlib import Path
import secrets
import socket
import sqlite3
import subprocess as sp
import sys
import tempfile
import time

from check_match import check, invoke, match_arguments, port, service

HOST = Path(__file__).resolve().parents[2] / "deployment/linux/host.py"


def health(root):
    path = root / "health.json"
    return json.loads(path.read_bytes()) if path.exists() else {}


def wait_for(proc, root, phase, draining=False):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        state = health(root)
        check(proc.poll() is None, f"Slot exited early in {state}")
        if state.get("state") == phase and state["draining"] == draining:
            return
        time.sleep(0.05)
    raise TimeoutError(phase)


@contextmanager
def supervise(root):
    with (root / "host.log").open("ab") as log, sp.Popen(
            [sys.executable, "-B", HOST, root / "slot.json"], stdout=log, stderr=sp.STDOUT) as proc:
        try:
            wait_for(proc, root, "idle")
            yield proc
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=60)
                except sp.TimeoutExpired:
                    proc.kill()


def pending(root):
    with closing(sqlite3.connect((root / "results.sqlite").as_uri() + "?mode=ro", uri=True)) as db:
        return [row[0] for row in db.execute("SELECT match_id FROM pending")]


def run(args, root):
    public, internal = port(), port()
    while internal == public:
        internal = port()
    endpoint = f"127.0.0.1:{port(socket.SOCK_DGRAM)}"
    arena = args.package
    metadata = json.loads((arena / "map.json").read_bytes())
    check(metadata["players"] == 2, "Use a two-seat map")
    group = dict(map=metadata["id"], revision=metadata["revision"], protocol=8)
    pins = json.loads(sp.check_output([sys.executable, "-B", HOST, "--pins", arena], timeout=10))
    config = dict(version=1, state=root, mapRoot=arena, server=args.server, backend=args.backend,
                  sender=args.sender, listen=endpoint, endpoint=endpoint, sha256=pins, tdm="30,3,1",
                  resultOrigin=f"https://localhost:{internal}", ca=args.ca,
                  certificate=args.client_cert, key=args.client_key)
    (root / "slot.json").write_text(json.dumps(config, default=str), encoding="utf-8")
    users = [root / f"user-{i}" for i in range(2)]

    def request(action, body, *token):
        return invoke(args.client, f"https://localhost:{public}", args.ca, action, *token, body=body)

    def play(proc):
        tickets = [request("join", group, user) for user in users]

        def drive(index):
            ticket = tickets[index]
            for _ in range(30):
                reply = request("poll", {"ticketId": ticket["ticketId"]}, users[index])
                if reply["state"] == "ready":
                    break
                time.sleep(0.3)
            check(reply["state"] == "ready" and reply["endpoint"] == endpoint, "Wrong slot")
            lineup, secret = root / f"lineup-{index}", root / f"secret-{index}"
            lineup.write_bytes(json.dumps(reply["lineup"]).encode())
            secret.write_text(ticket["secret"], encoding="ascii")
            output = sp.check_output([args.bot, arena / "windows-client.kpak", endpoint,
                                      str(reply["seat"]), "--lineup", lineup, "--ticket", secret], timeout=50)
            check(b"result=passed" in output, "Incomplete session")
            return reply["matchId"]

        with ThreadPoolExecutor(2) as pool:
            drivers = [pool.submit(drive, i) for i in range(2)]
            wait_for(proc, root, "running")
            proc.terminate()
            wait_for(proc, root, "running", draining=True)
            first, second = (driver.result() for driver in drivers)
            check(first == second, "Players assigned to different matches")
            return first

    def verify_history(expected):
        check(not pending(root), "Unacknowledged results")
        for user in users:
            history = request("profile", {}, user)["progress"]["history"]
            check([row["matchId"] for row in history] == expected, "Missing or repeated settlement")

    with service(root / "api.log", "listening_accounts=", args.backend, "127.0.0.1", str(public),
                 "--accounts", args.server_cert, args.server_key, user=args.api):
        for user in users:
            credentials = dict(nickname="Пилот" + secrets.token_hex(4), password=secrets.token_hex(24))
            user.write_text(request("signup", credentials)["token"], encoding="ascii")
        # The receiver is deliberately offline until the first process exits.
        with supervise(root) as proc:
            first = play(proc)
            check(proc.wait(timeout=30) != 0 and health(root)["state"] == "failed", "False clean exit")
            check(pending(root) == [first], "Result lost during shutdown")
        with service(root / "receiver.log", "listening_https=", args.backend, "127.0.0.1", str(internal),
                     args.ca, args.server_cert, args.server_key, user=args.receiver), supervise(root) as proc:
            verify_history([first])
            second = play(proc)
            check(second != first and proc.wait(timeout=30) == 0, "Drain failed")
            state = health(root)
            check(state["state"] == "stopped" and state["completed"] == 1, "Unexpected slot state")
            verify_history([second, first])
            for user in users:
                check(request("signout", {}, user)["ok"], "Signout failed")
    print("SIGTERM, persistent retry and both account histories verified")


if __name__ == "__main__":
    os.umask(0o077)
    with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix="drain-") as folder:
        run(match_arguments(__doc__), Path(folder))
