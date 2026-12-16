"""Fill all but one lobby seat on an isolated local test service."""
import argparse
import concurrent.futures
import json
import os
from pathlib import Path
import secrets
import subprocess as sp
import tempfile
import time
from threading import Barrier, BoundedSemaphore, Event


def player(index):
    with tempfile.TemporaryDirectory(dir=".") as folder:
        root = Path(folder)
        token = root / "token"
        def post(action, body):
            command = [args.client, args.origin, args.ca, action]
            if token.exists():
                command.append(token)
            # Keep setup within the account service's four HTTPS workers.
            # All connected drivers still run concurrently over UDP.
            with requests:
                return json.loads(sp.check_output(command, input=json.dumps(body).encode(), timeout=12))

        # Respect the per-origin password budget even when all bots share one IP.
        if index > 10 and cancelled.wait(65):
            raise RuntimeError("Registration cancelled")
        try:
            login = post("signup", dict(nickname="Гонщик"+secrets.token_hex(4), password=secrets.token_hex(25)))
            token.write_text(login["token"], encoding="ascii")
            registered.wait(timeout=100)
        except Exception:
            cancelled.set()
            registered.abort()
            raise
        ticket = post("join", dict(map=arena["id"], revision=arena["revision"], protocol=8))
        for attempt in range(80):
            reply = post("poll", dict(ticketId=ticket["ticketId"]))
            if args.depot_load and attempt == 0:
                if reply["state"] != "queued":
                    queued.abort()
                    raise RuntimeError("Expected an empty depot queue before joining")
                queued.wait(timeout=12)
            if reply["state"] == "ready":
                break
            if reply["state"] == "expired":
                raise RuntimeError("Ticket expired before assignment")
            time.sleep(1)
        else:
            raise TimeoutError("Missing assignment")
        if args.depot_load and reply["seat"] not in range(1, 16):
            raise RuntimeError("Windows client must occupy the final seat")
        lineup, secret = root / "lineup", root / "secret"
        lineup.write_bytes(json.dumps(reply["lineup"]).encode())
        secret.write_text(ticket["secret"], encoding="ascii")
        log = sp.check_output([args.bot, args.map / "windows-client.kpak", reply["endpoint"],
                               str(reply["seat"]), "--lineup", lineup, "--ticket", secret],
                              timeout=430 if args.depot_load else 90)
        if b"result=passed" not in log:
            raise RuntimeError("Incomplete bot session")
        post("signout", {})
        return reply["matchId"], reply["seat"]


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("client", "bot", "ca", "map"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--origin", default="https://localhost:29453")
    parser.add_argument("--depot-load", action="store_true", help="Fill seats 1-15 for the signed 365 s depot game")
    args = parser.parse_args()
    arena = json.loads((args.map / "map.json").read_bytes())
    if arena["players"] not in (2, 12, 14, 16):
        parser.error("Expected a public map or duel")
    if args.depot_load and (arena["players"] != 16 or arena["id"] != "depot"):
        parser.error("--depot-load requires the 16-seat depot package")
    requests = BoundedSemaphore(4)
    cancelled = Event()
    registered = Barrier(arena["players"]-1)
    queued = Barrier(15, action=lambda: print("queued=15", flush=True))
    with concurrent.futures.ThreadPoolExecutor(max_workers=15) as workers:
        results = list(workers.map(player, range(1, arena["players"])))
    if len(set(results)) != arena["players"]-1 or len({result[0] for result in results}) != 1:
        raise RuntimeError("Inconsistent assignments")
    print("Confirmed",len(results),"bot seats",results[0][0])
