#!/usr/bin/env python3
"""
tiramisu/tools/serve-remote-assets.py

Lightweight threaded HTTP/1.1 Keep-Alive Range asset server for Tiramisu's
remote Z: VFS streamer (`src/trt/vfs_remote.cpp`).

Usage:
    python3 tools/serve-remote-assets.py /path/to/game/dir --port 9130
"""
import argparse
import os
import sys
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


class AssetIndex:
    def __init__(self, root: str):
        self.root = os.path.abspath(root)
        self.files = {}  # rel_exact -> (full_path, size)
        self.index_bytes = b""
        self.rebuild()

    def rebuild(self):
        lines = []
        files = {}
        for dirpath, dirnames, filenames in os.walk(self.root):
            dirnames.sort()
            filenames.sort()
            for fn in filenames:
                full = os.path.join(dirpath, fn)
                try:
                    st = os.stat(full)
                except OSError:
                    continue
                if not os.path.isfile(full):
                    continue
                rel = os.path.relpath(full, self.root).replace(os.sep, "/")
                files[rel] = (full, st.st_size)
                lines.append(f"{rel.lower()}\t{rel}\t{st.st_size}\n")
        self.files = files
        self.index_bytes = "".join(lines).encode("utf-8")


def make_handler(index: AssetIndex, quiet: bool):
    class RangeHandler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            if not quiet:
                sys.stderr.write(f"[remote-assets] {self.address_string()} - {fmt % args}\n")

        def do_GET(self):
            raw_path = urllib.parse.urlsplit(self.path).path
            if raw_path == "/__index__":
                body = index.index_bytes
                self.send_response(200)
                self.send_header("Content-Type", "text/plain; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Connection", "keep-alive")
                self.end_headers()
                self.wfile.write(body)
                return

            rel = urllib.parse.unquote(raw_path.lstrip("/"))
            entry = index.files.get(rel)
            if entry is None:
                self.send_response(404)
                self.send_header("Content-Length", "0")
                self.send_header("Connection", "keep-alive")
                self.end_headers()
                return

            full_path, size = entry
            range_hdr = self.headers.get("Range")
            start = 0
            end = size - 1 if size > 0 else 0
            status = 200

            if range_hdr and range_hdr.startswith("bytes="):
                spec = range_hdr[6:].split(",", 1)[0].strip()
                if "-" in spec:
                    a, b = spec.split("-", 1)
                    try:
                        start = int(a) if a else 0
                        end = int(b) if b else (size - 1)
                    except ValueError:
                        self.send_response(416)
                        self.send_header("Content-Length", "0")
                        self.send_header("Connection", "keep-alive")
                        self.end_headers()
                        return
                    if start >= size or start < 0 or end < start:
                        self.send_response(416)
                        self.send_header("Content-Range", f"bytes */{size}")
                        self.send_header("Content-Length", "0")
                        self.send_header("Connection", "keep-alive")
                        self.end_headers()
                        return
                    if end >= size:
                        end = size - 1
                    status = 206

            length = (end - start + 1) if size > 0 else 0
            self.send_response(status)
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Content-Type", "application/octet-stream")
            if status == 206:
                self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
            self.send_header("Content-Length", str(length))
            self.send_header("Connection", "keep-alive")
            self.end_headers()

            if length == 0:
                return

            try:
                with open(full_path, "rb") as fp:
                    fp.seek(start)
                    remaining = length
                    while remaining > 0:
                        chunk = fp.read(min(262144, remaining))
                        if not chunk:
                            break
                        self.wfile.write(chunk)
                        remaining -= len(chunk)
            except (BrokenPipeError, ConnectionResetError):
                self.close_connection = True

    return RangeHandler


class ReusableThreadingHTTPServer(ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True


def main():
    ap = argparse.ArgumentParser(description="Tiramisu LAN HTTP Range Asset Server")
    ap.add_argument("root", help="Game directory to serve over HTTP Range")
    ap.add_argument("--bind", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=9135)
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    idx = AssetIndex(args.root)
    total_mb = sum(sz for _, sz in idx.files.values()) // (1024 * 1024)
    print(f"Serving {len(idx.files)} files ({total_mb} MiB) from {idx.root} on http://{args.bind}:{args.port}",
          flush=True)

    srv = ReusableThreadingHTTPServer((args.bind, args.port), make_handler(idx, args.quiet))
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
