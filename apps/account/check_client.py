"""Loopback HTTPS checks. Supply the client, CA, localhost certificate and key."""

import argparse
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import os
from pathlib import Path
import ssl
import subprocess
import tempfile
import threading


class Handler(BaseHTTPRequestHandler):
    def handle_one_request(self):
        try:
            super().handle_one_request()
        except (BrokenPipeError, ConnectionResetError):
            # A failed hostname check closes the connection before POST.
            if hasattr(self, "command"):
                raise
            self.close_connection = True

    def log_message(self, *_):
        pass

    def do_POST(self):
        size = int(self.headers["Content-Length"])
        self.server.requests.append((self.path, self.headers.get("Authorization"),
                                     self.headers.get("Content-Type"), self.rfile.read(size)))
        status, media, body, extra = self.server.reply
        if self.server.unavailable:
            self.server.unavailable -= 1
            status, body = 503, b'{"ok":false}'
        self.send_response(status)
        self.send_header("Content-Type", media)
        self.send_header("Content-Length", str(len(body)))
        for header, value in extra.items():
            self.send_header(header, value)
        self.end_headers()
        try:
            self.wfile.write(body)
        except (ConnectionError, ssl.SSLError):
            pass  # Bounded clients may reject an oversized reply immediately.


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def check(args, directory, server):
    origin = f"https://localhost:{server.server_port}"
    path = directory / "Мой токен"
    token = "0123456789abcdef" * 4
    path.write_text(token + "\n", encoding="ascii")
    path.chmod(0o600)
    keylog = directory / "tls.log"
    environment = dict(os.environ, SSLKEYLOGFILE=str(keylog), https_proxy="http://127.0.0.1:1",
                       HTTPS_PROXY="http://127.0.0.1:1", NO_PROXY="", no_proxy="")
    media_type = "application/json"
    response = '{"name":"Водитель"}'.encode()
    server.reply = 200, media_type, response, {}
    server.requests = []
    server.unavailable = 0

    def invoke(action="profile", body=b"{}", url=origin, credential=path, success=True,
               expected=response, transmitted=True, attempts=1):
        command = [args.client.resolve(), url, args.ca, action]
        if credential is not None:
            command.append(credential)
        before = len(server.requests)
        result = subprocess.run(command, input=body, capture_output=True, timeout=15, env=environment)
        require(result.returncode == 0 if success else result.returncode > 0, f"{action}: unexpected exit")
        require(result.stdout == expected, f"{action}: unexpected stdout")
        require(token.encode() not in result.stderr and b"private-string" not in result.stderr,
                "Disclosed credential on stderr")
        require(len(server.requests) == before + (attempts if transmitted else 0), f"{action}: unexpected request count")
        if transmitted:
            authorization = None if credential is None else "Bearer " + token
            require(server.requests[before:] == [(f"/v1/{action}", authorization, media_type, body)] * attempts,
                    f"{action}: unexpected request")

    def reject(**kwargs):
        invoke(success=False, transmitted=False, expected=b"", **kwargs)

    for action in ("signup", "signin"):
        invoke(action, json.dumps({"password": "private-string"}).encode(), credential=None)
    for action in ("profile", "buy", "equip", "unequip", "consume", "ticket", "signout"):
        invoke(action)
    server.unavailable = 1
    invoke("join", success=False, expected=b'{"ok":false}')
    server.unavailable = 1
    invoke("poll", attempts=2)
    server.unavailable = 5
    invoke("poll", attempts=5, success=False, expected=b'{"ok":false}')
    invoke(body=b"{}" + b" " * 4094)
    for body in (b"", b"[]", b'{"k":0,"k":1}', b'{"k":"\xff"}', b"{}" + b" " * 4095):
        reject(body=body)
    for url in (origin.replace("localhost", "127.0.0.1"), origin.replace("https", "http"),
                origin.replace("//", "//user@"), origin + "/other", origin + "?query"):
        reject(url=url)
    reject(credential=None)
    reject(action="signin")
    reject(action="../profile")
    symlink = directory / "link"
    symlink.symlink_to(path)
    reject(credential=symlink)
    path.chmod(0o644)
    reject()
    path.chmod(0o600)
    path.write_text(token[:-1] + "\nX", encoding="ascii")
    reject()
    path.write_text(token, encoding="ascii")

    server.reply = 403, media_type, b'{"ok":false}', {}
    invoke(success=False, expected=b'{"ok":false}')
    server.reply = 307, media_type, b"{}", {"Location": origin + "/elsewhere"}
    invoke(success=False, expected=b"{}")
    for media, body, extra in (
        ("text/plain", b"{}", {}), (media_type, b"{}", {"Content-Encoding": "gzip"}),
        (media_type, b"{}", {"X-Large": "x" * 16384}), (media_type, b'{"a":1,"a":2}', {}),
        (media_type, b"{}" + b" " * (256 * 1024 - 1), {}),
    ):
        server.reply = 200, media, body, extra
        invoke(success=False, expected=b"")
    require(not keylog.exists(), "TLS key logging was not disabled")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("client", "ca", "certificate", "key"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.minimum_version = ssl.TLSVersion.TLSv1_2
    tls.load_cert_chain(args.certificate, args.key)
    with HTTPServer(("127.0.0.1", 0), Handler) as server, tempfile.TemporaryDirectory(dir=Path.cwd()) as temp:
        server.socket = tls.wrap_socket(server.socket, server_side=True)
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            check(args, Path(temp), server)
        finally:
            server.shutdown()
            worker.join(timeout=3)
            require(not worker.is_alive(), "TLS server did not stop")
    print("Account client TLS and JSON checks passed")


if __name__ == "__main__":
    main()
