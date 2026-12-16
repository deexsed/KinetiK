"""Exercise ten simultaneous signups against an isolated Linux account service."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import secrets
import tempfile
from threading import Barrier
from time import monotonic

from check_match import check, invoke, port, service


def run(args, root):
    listen = port()
    client = (args.client, f"https://localhost:{listen}", args.ca)
    # Settle all ten connections before queueing any subsequent requests.
    start = Barrier(10)

    def signup(index):
        body = dict(nickname="Гонщик" + secrets.token_hex(4), password=secrets.token_hex(25))
        start.wait(timeout=10)
        begin = monotonic()
        response = invoke(*client, "signup", body=body)
        elapsed = monotonic() - begin
        path = root / f"session-{index}"
        path.write_text(response["token"], encoding="ascii")
        return path, elapsed

    with service(root / "accounts.log", "listening_accounts=", args.backend, "127.0.0.1",
                 str(listen), "--accounts", args.server_cert, args.server_key, user=args.api):
        with ThreadPoolExecutor(start.parties) as pool:
            sessions = list(pool.map(signup, range(start.parties)))
        for path, _ in sessions:
            check(invoke(*client, "signout", path, body={}) == {"ok": True}, "Session not usable")
        print(f"registrations={len(sessions)} slowest_s={max(t for _, t in sessions):.3f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--api", required=True, help="PostgreSQL role for account HTTPS")
    for name in ("backend", "client", "ca", "server_cert", "server_key"):
        parser.add_argument(name, type=Path)
    os.umask(0o077)
    with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix="registration-") as directory:
        run(parser.parse_args(), Path(directory))
