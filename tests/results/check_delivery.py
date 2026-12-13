#!/usr/bin/env python3
"""Exercise delivery and receipt validation against a loopback mTLS fixture."""

import argparse
from contextlib import closing, contextmanager
import hashlib
import http.client
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import socket
import sqlite3
import ssl
import subprocess
import tempfile
import threading
import time
import uuid


PATH = "/internal/v1/match-results"
MEDIA = "application/x-protobuf"
MAX_PAYLOAD = 16_384
MAX_RECEIPT = 128


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def rows(database):
    with closing(sqlite3.connect(database.as_uri() + "?mode=ro", uri=True)) as source:
        return source.execute("SELECT seq,match_id,payload FROM pending ORDER BY seq").fetchall()


def copy_queue(source, destination):
    # A database can have committed records in its WAL. Snapshot via SQLite.
    deadline = time.monotonic() + 5

    def progress(_status, _remaining, _total):
        require(time.monotonic() < deadline, "Timed out copying the fixture queue")

    with closing(sqlite3.connect(source.as_uri() + "?mode=ro", uri=True, timeout=1)) as original:
        with closing(sqlite3.connect(destination, timeout=1)) as copy:
            original.backup(copy, pages=32, progress=progress, sleep=0.05)


def receipt(match_id, payload):
    # Receipt fields 1 (16-byte UUID) and 2 (SHA-256) are length-delimited.
    return b"\x0a\x10" + match_id + b"\x12\x20" + hashlib.sha256(payload).digest()


class DeliveryServer(HTTPServer):
    def __init__(self, context, match_id):
        self.context = context
        self.match_id = match_id
        self.mode = "accept"
        self.count = 0
        self.payload = None
        self.error = None
        super().__init__(("127.0.0.1", 0), DeliveryHandler)

    def get_request(self):
        connection, address = super().get_request()
        connection.settimeout(2)
        try:
            return self.context.wrap_socket(connection, server_side=True), address
        except BaseException:
            connection.close()
            raise

    def handle_error(self, request, client_address):
        self.error = "Unexpected HTTP fixture handler failure"

    def receive(self, payload):
        self.count += 1
        if not payload.startswith(b"\x0a\x10" + self.match_id):
            self.error = "The request did not contain the queued match ID in protobuf field 1"
            return 400, MEDIA, b""
        if self.payload is None:
            self.payload = payload
        if self.payload != payload:
            self.error = "The payload changed between attempts or sender processes"
            return 409, MEDIA, b""

        ack = receipt(self.match_id, payload)
        if self.mode == "lost":
            return None
        if self.mode == "conflict":
            return 409, MEDIA, ack
        if self.mode == "wrong-receipt":
            return 200, MEDIA, ack[:-1] + bytes([ack[-1] ^ 1])
        if self.mode == "oversized-receipt":
            return 200, MEDIA, ack + bytes(MAX_RECEIPT)
        if self.mode == "wrong-media":
            return 200, "application/octet-stream", ack
        return 200, MEDIA, ack


class DeliveryHandler(BaseHTTPRequestHandler):
    def handle_one_request(self):
        # libcurl can reject the host after the TLS handshake, before HTTP.
        try:
            super().handle_one_request()
        except (BrokenPipeError, ConnectionResetError):
            if hasattr(self, "raw_requestline"):
                raise
            self.close_connection = True

    def log_message(self, *_args):
        # Neither request targets nor bodies belong in test output.
        pass

    def do_POST(self):
        lengths = self.headers.get_all("Content-Length", [])
        if (self.path != PATH or self.headers.get_all("Content-Type") != [MEDIA]
                or len(lengths) != 1 or not lengths[0].isascii() or not lengths[0].isdecimal()
                or len(lengths[0]) > 5 or not 0 < int(lengths[0]) <= MAX_PAYLOAD):
            self.server.error = "Unexpected result endpoint, media type or request size"
            self.send_response(400)
            self.end_headers()
            return

        length = int(lengths[0])
        payload = self.rfile.read(length)
        if len(payload) != length:
            self.server.error = "The request ended before its declared content length"
            return
        response = self.server.receive(payload)
        if response is None:
            # Persist the exact bytes in the fixture and close without an ACK.
            self.close_connection = True
            return
        status, media, body = response
        self.send_response(status)
        self.send_header("Content-Type", media)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


@contextmanager
def server_for(args, match_id):
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(args.server_cert, args.server_key)
    context.load_verify_locations(cafile=args.ca)
    context.verify_mode = ssl.CERT_REQUIRED
    with DeliveryServer(context, match_id) as server:
        worker = threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
        worker.start()
        try:
            yield server
        finally:
            server.shutdown()
            worker.join(timeout=3)
            require(not worker.is_alive(), "TLS fixture thread did not stop")


def invoke(args, queue, origin, label, success=False):
    try:
        process = subprocess.run(
            [str(args.sender), str(queue), origin, str(args.ca), str(args.client_cert), str(args.client_key)],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            timeout=20, check=False,
        )
    except subprocess.TimeoutExpired:
        raise RuntimeError(f"{label}: sender process timed out") from None
    require((process.returncode == 0 if success else process.returncode > 0),
            f"{label}: unexpected sender exit status {process.returncode}")
    return process.stderr


def check_no_client_certificate(args, port):
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.load_verify_locations(cafile=args.ca)
    connection = http.client.HTTPSConnection("localhost", port, timeout=3, context=context)
    try:
        try:
            connection.request("POST", PATH, b"", {"Content-Type": MEDIA})
            connection.getresponse()
        except (ssl.SSLError, ConnectionResetError, http.client.RemoteDisconnected):
            return
        raise RuntimeError("Loopback fixture accepted an HTTPS request without a client certificate")
    finally:
        connection.close()


def check_delivery(args, queue, original, match_id):
    # Keep the loopback port reserved without listening to get a deterministic refusal.
    with socket.socket() as unavailable:
        unavailable.bind(("127.0.0.1", 0))
        invoke(args, queue, f"https://localhost:{unavailable.getsockname()[1]}", "unavailable server")
        require(rows(queue) == original, "Unavailable server changed the queue")

    with server_for(args, match_id) as server:
        port = server.server_port
        origin = f"https://localhost:{port}"
        check_no_client_certificate(args, port)
        # The operator fixture certificate has DNS:localhost as its only SAN.
        invoke(args, queue, f"https://127.0.0.1:{port}", "TLS hostname mismatch")
        require(server.count == 0 and server.error is None and rows(queue) == original,
                "An unauthenticated TLS request reached HTTP or changed the queue")

        for mode in ("wrong-receipt", "oversized-receipt", "wrong-media", "conflict"):
            server.mode = mode
            before = server.count
            invoke(args, queue, origin, mode)
            require(server.error is None, server.error)
            require(server.count == before + 1, f"{mode}: the permanent failure was retried or not reached")
            require(rows(queue) == original, f"{mode}: the result was lost without an exact receipt")

        # Forget all previous rejected requests before simulating a durable write.
        server.payload = None
        server.mode = "lost"
        before = server.count
        invoke(args, queue, origin, "response lost after accepting result")
        require(server.error is None, server.error)
        require(server.count == before + 3 and server.payload is not None,
                "A lost response did not retry the original payload three times")
        require(rows(queue) == original, "Loss of the response removed a pending result")

        server.mode = "accept"
        before = server.count
        invoke(args, queue, origin, "fresh sender after lost response", success=True)
        require(server.error is None, server.error)
        require(server.count == before + 1 and not rows(queue),
                "A fresh sender did not remove exactly the confirmed result")


def parse_args(backend=False):
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("sender", "database", "ca", "server_cert", "server_key", "client_cert", "client_key"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    if backend:
        parser.add_argument("backend", type=lambda value: Path(value).resolve())
    return parser.parse_args()


def main():
    args = parse_args()
    try:
        with tempfile.TemporaryDirectory(prefix="kinetik-delivery-", dir=Path.cwd()) as directory:
            queue = Path(directory) / "Очередь результатов.sqlite3"
            copy_queue(args.database, queue)
            original = rows(queue)
            require(len(original) == 1, "Expected a fixture queue containing exactly one pending result")
            match_id = uuid.UUID(json.loads(original[0][2])["matchId"])
            require(match_id == uuid.UUID(original[0][1]), "Queue result and row IDs do not agree")
            check_delivery(args, queue, original, match_id.bytes)
    except (OSError, KeyError, TypeError, ValueError, RuntimeError, sqlite3.Error) as error:
        # Avoid exposing operator file paths or certificate/key diagnostics from the OS.
        if isinstance(error, RuntimeError):
            parser.exit(1, f"Delivery check failed: {error}\n")
        parser.exit(1, f"Delivery check failed while preparing the queue, TLS fixture or sender ({type(error).__name__})\n")
    print("mTLS result delivery and recovery checks passed")


if __name__ == "__main__":
    main()
