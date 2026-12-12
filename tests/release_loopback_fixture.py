#!/usr/bin/env python3
"""Actual loopback HTTP acceptance for release-loopback-test; never uses GitHub."""
import argparse
from collections import Counter
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import time


PAYLOAD = json.dumps({
    "tag_name": "v99.0.0", "draft": False, "prerelease": False,
    "html_url": "https://github.com/keithxc/tio-gui/releases/tag/v99.0.0",
    "published_at": "2026-12-12T00:00:00Z", "name": "Fixture", "body": "Test",
}).encode()
LIMIT = 1024 * 1024


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def do_GET(self):
        mode = self.path.strip("/")
        if mode in ("oversize", "chunked", "slow", "checkoversize", "checkchunked", "checkslow"):
            self.close_connection = True
        self.server.requests[mode] += 1
        expected = self.server.version
        for key, value in {
            "Accept": "application/vnd.github+json",
            "X-GitHub-Api-Version": "2022-11-28",
            "User-Agent": f"tio-gui/{expected} (Desktop)",
        }.items():
            if self.headers.get(key) != value:
                self.server.errors.append(f"{mode}: {key}={self.headers.get(key)!r}")
        try:
            self.respond(mode)
        except (BrokenPipeError, ConnectionResetError, OSError):
            self.server.aborted[mode] += 1

    def respond(self, mode):
        original = mode
        if mode.startswith("check"):
            time.sleep(0.2)
            mode = mode[5:]
        if mode in ("success", "startup", "queued"):
            time.sleep(0.2)
            conditional = self.headers.get("If-None-Match")
            if self.server.requests[mode] == 2 or mode == "queued":
                if conditional != '"fixture"':
                    self.server.errors.append(f"{mode}: missing conditional ETag")
                self.send_response(304)
                self.send_header("ETag", '"fixture"')
                self.end_headers()
            else:
                if conditional is not None:
                    self.server.errors.append(f"{mode}: unexpected initial ETag")
                self.send_response(200)
                self.send_header("Content-Length", str(len(PAYLOAD)))
                self.send_header("ETag", '"fixture"')
                self.end_headers()
                self.wfile.write(PAYLOAD)
        elif mode in ("500", "background500"):
            if self.headers.get("If-None-Match") != '"fixture"':
                self.server.errors.append(f"{mode}: cached ETag not sent")
            time.sleep(0.2)
            self.send_response(500)
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif mode == "redirect":
            self.send_response(302)
            self.send_header("Location", f"http://127.0.0.1:{self.server.server_port}/redirect-target")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif mode in ("oversize", "chunked", "slow"):
            self.send_response(200)
            if mode == "oversize":
                self.send_header("Content-Length", str(LIMIT + 1))
            else:
                self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            if mode == "oversize":
                self.wfile.write(b"x" * 16384)
                self.wfile.flush()
                time.sleep(0.1)
            elif mode == "slow":
                for _ in range(160):
                    self.wfile.write(b"1\r\nx\r\n")
                    self.wfile.flush()
                    time.sleep(0.2)
            else:
                for _ in range(1024):
                    block = b"x" * 16384
                    self.wfile.write(f"{len(block):x}\r\n".encode() + block + b"\r\n")
                    self.wfile.flush()
                    self.server.sent[original] += len(block)
                    time.sleep(0.002)
                self.wfile.write(b"0\r\n\r\n")
        else:
            self.server.errors.append(f"Unexpected request: {mode}")
            self.send_error(404)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--scratch", type=Path)
    args = parser.parse_args()
    scratch = args.scratch or (Path(os.environ["MYGIT_TESTS_DIR"]) / "release-loopback"
                               if os.environ.get("MYGIT_TESTS_DIR") else None)
    if scratch is None:
        parser.error("Pass --scratch or MYGIT_TESTS_DIR; test outputs stay outside the source tree")
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="run-", dir=scratch) as temporary:
        root = Path(temporary)
        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        server.daemon_threads = True
        server.requests, server.aborted, server.sent = Counter(), Counter(), Counter()
        server.errors = []
        server.version = (Path(__file__).resolve().parents[1] / "VERSION").read_text().strip()
        threading.Thread(target=server.serve_forever, daemon=True).start()
        cases = ("guards", "simulation", "success", "startup", "queued", "preloadprefs", "coldexit",
                 "500", "background500", "offline", "oversize", "chunked", "redirect", "slow",
                 "checkoversize", "checkchunked", "checkslow")
        try:
            for mode in cases:
                config = root / mode
                config.mkdir()
                environment = dict(os.environ, TIO_LOOPBACK_CASE=mode,
                    TIO_GUI_SETTINGS_PATH=str(config / "serial.ini"),
                    TIO_GUI_UPDATE_API_URL=f"http://127.0.0.1:{server.server_port}/{mode}")
                # Even an explicitly configured proxy must never see loopback traffic.
                environment.update(http_proxy="http://127.0.0.1:1", HTTP_PROXY="http://127.0.0.1:1",
                                   ALL_PROXY="http://127.0.0.1:1", all_proxy="http://127.0.0.1:1",
                                   no_proxy="", NO_PROXY="")
                for key in ("TIO_GUI_DISABLE_UPDATE_CHECK", "TIO_MATRIX_ISOLATED_CONFIG"):
                    environment.pop(key, None)
                if mode == "simulation":
                    environment["TIO_MATRIX_ISOLATED_CONFIG"] = "1"
                if mode == "offline":
                    with socket.socket() as closed:
                        closed.bind(("127.0.0.1", 0))
                        port = closed.getsockname()[1]
                    environment["TIO_GUI_UPDATE_API_URL"] = f"http://127.0.0.1:{port}/offline"
                result = subprocess.run([str(args.executable.resolve())], env=environment,
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=20)
                if result.returncode:
                    raise AssertionError(f"{mode} exited {result.returncode}:\n{result.stdout}")
                print(f"PASS {mode}", flush=True)
                if mode == "success":
                    cache = json.loads((config / "update-cache.json").read_text())
                    assert cache["release"]["tag_name"] == "v99.0.0"
                    assert cache["etag"] == '"fixture"'
                    assert cache["auto_check_updates"] is False
                    assert cache["ignored_tag"] == "v99.0.0"
                if mode == "simulation":
                    assert not (config / "update-cache.json").exists()
                if mode in ("queued", "preloadprefs", "coldexit"):
                    cache = json.loads((config / "update-cache.json").read_text())
                    assert cache["auto_check_updates"] is False
                    assert cache["ignored_tag"] is None
                    assert cache["release"]["tag_name"] == "v99.0.0"
            time.sleep(0.3)  # Allow server to observe promptly closed chunked streams.
            assert not server.errors, server.errors
            expected = Counter(success=2, startup=1, queued=1, **{
                "500": 1, "background500": 1, "oversize": 1,
                "chunked": 1, "redirect": 1, "slow": 1,
                "checkoversize": 1, "checkchunked": 1, "checkslow": 1})
            assert server.requests == expected, (server.requests, expected)
            assert server.sent["chunked"] < LIMIT + 256 * 1024, server.sent
            assert server.aborted["chunked"] == 1, server.aborted
            assert server.sent["checkchunked"] < LIMIT + 256 * 1024, server.sent
            assert server.aborted["checkchunked"] == 1, server.aborted
            print("PASS exact headers, conditional ETag, guards, redirect rejection, "
                  "bounded streaming, hard deadline, persistence and UI responsiveness", flush=True)
        finally:
            server.shutdown()
            server.server_close()


if __name__ == "__main__":
    main()
