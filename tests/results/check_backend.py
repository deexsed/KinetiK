"""Run against a disposable migrated PostgreSQL database as the receiver role."""

from concurrent.futures import ThreadPoolExecutor
from contextlib import closing, contextmanager
import http.client
import json
import os
from pathlib import Path
import select
import socket
import sqlite3
import ssl
import subprocess
import tempfile
import uuid

from check_delivery import (MEDIA, PATH, check_no_client_certificate, copy_queue, invoke,
                            parse_args, receipt, require, rows)


@contextmanager
def service(args, **environment):
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    with subprocess.Popen([args.backend, "127.0.0.1", str(port), args.ca, args.server_cert, args.server_key],
                          stdout=subprocess.PIPE, env={**os.environ, **environment}) as process:
        try:
            require(select.select([process.stdout], [], [], 10)[0] and
                    process.stdout.readline().strip() == f"listening_https={port}".encode(),
                    "Backend failed to bind")
            yield port
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                raise


def stored(match_id):
    # match_id is a generated UUID, never text from the fixture.
    query = f"SELECT encode(wire,'hex') FROM kinetik_results.match_results WHERE match_id='{match_id}'"
    result = subprocess.run(["psql", "-XAt", "-v", "ON_ERROR_STOP=1", "-c", query],
                            capture_output=True, check=True, timeout=10)
    lines = result.stdout.splitlines()
    require(len(lines) <= 1, "Duplicate result rows")
    return bytes.fromhex(lines[0].decode()) if lines else None


def update(queue, match_id, payload):
    with closing(sqlite3.connect(queue)) as db, db:
        db.execute("UPDATE pending SET match_id=?,payload=?",
                   (str(match_id), json.dumps(payload, sort_keys=True, separators=(",", ":"))))


def run(args, root):
    queue = root / "Итоги матча.sqlite"
    copy_queue(args.database, queue)
    original, = rows(queue)
    payload = json.loads(original[2])
    match_id = uuid.uuid4()
    payload["matchId"] = str(match_id)
    update(queue, match_id, payload)
    original = rows(queue)
    require(stored(match_id) is None, "Expected a fresh match ID")
    with service(args, PGHOST=str(root / "missing-socket")) as port:
        failure = invoke(args, queue, f"https://localhost:{port}", "database offline")
        require(b"status persisted after retries: 503" in failure, "Expected repeated HTTP 503 responses")
        require(rows(queue) == original and stored(match_id) is None, "Database failure lost a result")

    with service(args) as port:
        origin = f"https://localhost:{port}"
        check_no_client_certificate(args, port)
        context = ssl.create_default_context(cafile=args.ca)
        context.load_cert_chain(args.client_cert, args.client_key)

        def post(body, expected, media=MEDIA):
            with closing(http.client.HTTPSConnection("localhost", port, context=context, timeout=5)) as connection:
                connection.request("POST", PATH, body, {"Content-Type": media})
                response = connection.getresponse()
                require(response.status == expected, f"Expected {expected}, received {response.status}")
                return response.read()

        post(b"bad", 415, "text/plain")
        post(b"bad", 400)
        post(bytes(16385), 413)
        second = root / "copy.sqlite"
        copy_queue(queue, second)
        with ThreadPoolExecutor(2) as workers:
            tasks = [workers.submit(invoke, args, db, origin, "concurrent delivery", True)
                     for db in (queue, second)]
            for task in tasks:
                task.result()
        require(not rows(queue) and not rows(second), "A duplicate did not receive a receipt")
        wire = stored(match_id)
        require(wire and post(wire, 200) == receipt(match_id.bytes, wire), "Incorrect stored receipt")
        post(wire + b"\x00", 400)

        copy_queue(args.database, queue)
        payload["finishTick"] += 1
        update(queue, match_id, payload)
        changed = rows(queue)
        failure = invoke(args, queue, origin, "conflicting match")
        require(b"status 409" in failure and rows(queue) == changed and stored(match_id) == wire,
                "Conflict did not preserve both records")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        run(parse_args(backend=True), Path(directory))
    print("PostgreSQL result delivery and conflict checks passed")
