"""Exercise two authorized TDM matches against a disposable migrated PostgreSQL database."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, ExitStack
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import subprocess as sp
import tempfile
import time
import uuid


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def port(kind=socket.SOCK_STREAM):
    with socket.socket(type=kind) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


@contextmanager
def service(log, marker, *args, user=None):
    env = {**os.environ, "PGUSER": user} if user else None
    with log.open("w", encoding="utf-8") as output, sp.Popen(args, stdout=output, env=env) as process:
        try:
            for _ in range(200):
                if marker in log.read_text(encoding="utf-8"):
                    break
                check(process.poll() is None, f"Startup failed: {marker}")
                time.sleep(0.05)
            else:
                raise TimeoutError(marker)
            yield process
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except sp.TimeoutExpired:
                    process.kill()


def invoke(*argv, body=None, accepted=True):
    result = sp.run(argv, input=json.dumps(body).encode() if body is not None else b"",
                    stdout=sp.PIPE, timeout=45)
    check((result.returncode == 0) == accepted, f"Unexpected status from {Path(argv[0]).name}")
    return json.loads(result.stdout) if accepted and body is not None else None


def run(a, root):
    public, internal = port(), port()
    while internal == public:
        internal = port()
    base = json.loads((Path(__file__).parents[1] / "vehicle/fleet.lineup.json").read_text(encoding="utf-8"))
    people = [root / f"user-{i}" for i in (1, 2)]
    key = lambda: str(uuid.uuid4())

    def request(action, body, token=None, accepted=True):
        return invoke(a.client, f"https://localhost:{public}", a.ca, action, *([token] if token else []),
                      body=body, accepted=accepted)

    def profile():
        return request("profile", {}, people[0])

    def state(data):
        return next(i["state"] for i in data["shop"]["items"] if i["id"] == "paint.cobalt")

    def play(number):
        tickets = [request("ticket", {}, p) for p in people]
        assignment = {"lineup": base, "players": [
            {"seat": index + 1, "entity": vehicle["entity"], "ticketId": tickets[index]["ticketId"]}
            for index, vehicle in enumerate(base["vehicles"])]}
        bad = json.loads(json.dumps(assignment))
        bad["lineup"]["vehicles"][0]["speed"] = 25
        invoke(a.backend, "--prepare", body=bad, accepted=False)
        bad = json.loads(json.dumps(assignment))
        bad["players"][1]["ticketId"] = key()
        invoke(a.backend, "--prepare", body=bad, accepted=False)
        assignment["lineup"]["vehicles"][0]["skin"] = {"paint": "#2864D8", "trail": "spark"}
        match = invoke(a.backend, "--prepare", body=assignment)
        invoke(a.backend, "--prepare", body=assignment, accepted=False)
        skin = match["lineup"]["vehicles"][0]["skin"]
        check(skin["trail"] == "none", "Unowned trail copied from template")
        check((skin["paint"] == "#2864D8") == (number == 2), "Wrong active cosmetic")
        lineup, admission = root / "Состав.json", root / "admission.json"
        lineup.write_text(json.dumps(match["lineup"]), encoding="utf-8")
        admission.write_text(json.dumps(match["admission"]), encoding="utf-8")
        db = root / f"match-{number}.sqlite"
        endpoint = f"127.0.0.1:{port(socket.SOCK_DGRAM)}"
        log = root / f"server-{number}.log"
        with service(log, "listening_udp=", a.server, "--map", a.package / "linux-server.kpak",
                     "--listen-test", endpoint, "--tdm", "30,3,1", "--lineup", lineup,
                     "--admission", admission, "--result-db", db):
            def bot(seat, ticket):
                path = root / f"seat-{seat}"
                path.write_text(ticket["secret"], encoding="ascii")
                return [a.bot, a.package / "windows-client.kpak", endpoint, str(seat),
                        "--lineup", lineup, "--ticket", path]

            denied = sp.run(bot(1, tickets[1]), capture_output=True, timeout=10)
            check(denied.returncode and b"Disconnected" in denied.stderr and
                  "match_started_tick" not in log.read_text(), "Cross-seat access")
            with ThreadPoolExecutor(2) as pool:
                tasks = [pool.submit(sp.run, bot(i, t), capture_output=True, timeout=45)
                         for i, t in enumerate(tickets, 1)]
                for seat, task in enumerate(tasks, 1):
                    result = task.result()
                    if result.returncode or b"result=passed" not in result.stdout:
                        detail = result.stderr.decode("utf-8", errors="replace")[-300:]
                        summary = log.read_text(encoding="utf-8").splitlines()[-4:]
                        raise RuntimeError(f"Bot {seat} exited {result.returncode}: {detail}, server {summary}")
        check("match_finished_tick=" in log.read_text(), "TDM did not finish")
        duplicate = root / "retry.sqlite"
        shutil.copyfile(db, duplicate)
        def deliver(queue):
            invoke(a.sender, queue, f"https://localhost:{internal}", a.ca, a.client_cert, a.client_key)
        deliver(db)
        before = profile()
        deliver(duplicate)
        check(profile() == before, "Duplicate result affected account")
        check(before["progress"]["history"][0]["matchId"] == match["admission"]["matchId"], "Match ID mismatch")
        print("match", number, "XP", before["progress"]["xp"], "credits", before["wallet"]["credits"],
              "state", state(before), flush=True)
        return before

    with ExitStack() as stack:
        for route, listen, marker in (("--accounts", public, "listening_accounts="),
                                      (a.ca, internal, "listening_https=")):
            stack.enter_context(service(root / f"{listen}.log", marker, a.backend,
                                        "127.0.0.1", str(listen), route, a.server_cert, a.server_key,
                                        user=a.api if listen == public else a.receiver))
        for path in people:
            credentials = {"nickname": "Игрок" + secrets.token_hex(6), "password": secrets.token_hex(20)}
            issued = request("signup", credentials)
            path.write_text(issued["token"], encoding="ascii")
            replacement = request("signin", credentials)
            request("profile", {}, path, accepted=False)
            path.write_text(replacement["token"], encoding="ascii")
        request("profile", {"xp": 100}, people[0], accepted=False)
        check(state(profile()) == "locked", "New account not locked")
        order = {"offer": "paint.cobalt", "key": key()}
        check(not request("buy", order, people[0])["ok"], "Rank bypass")
        check(not request("equip", {"drive": "tracked", "item": "paint.cobalt", "key": key()},
                          people[0])["ok"], "Ownership bypass")
        first = play(1)
        check(first["progress"]["rankOrder"] >= 2 and state(first) == "available", "Promotion failed")
        order["key"] = key()
        with ThreadPoolExecutor(4) as pool:
            receipts = list(pool.map(lambda _: request("buy", order, people[0]), range(4)))
        check(receipts[0]["ok"] and all(r == receipts[0] for r in receipts), "Concurrent purchase diverged")
        owned = profile()
        check(state(owned) == "owned" and owned["wallet"]["credits"] == first["wallet"]["credits"] - 100,
              "Incorrect debit or ownership")
        equip = {"drive": "tracked", "item": "paint.cobalt", "key": key()}
        check(request("equip", equip, people[0])["ok"] and state(profile()) == "equipped", "Equip failed")
        check(play(2)["progress"]["xp"] > first["progress"]["xp"], "Missing second reward")
        request("signout", {}, people[0])
        request("profile", {}, people[0], accepted=False)
        print("Account TDM checks passed")


def match_arguments(description):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--api", required=True, help="PostgreSQL role for account HTTPS")
    parser.add_argument("--receiver", required=True, help="PostgreSQL role for mTLS results")
    for name in ("backend", "client", "sender", "server", "bot", "package", "ca",
                 "server_cert", "server_key", "client_cert", "client_key"):
        parser.add_argument(name, type=lambda p: Path(p).resolve())
    return parser.parse_args()


if __name__ == "__main__":
    os.umask(0o077)
    with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix="accounts-") as directory:
        run(match_arguments(__doc__), Path(directory))
