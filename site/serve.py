#!/usr/bin/env python3
"""Small static server for the NBUI site with HTTP byte-range support.

Python's stock http.server does not answer Range requests, which mobile Safari
needs for inline MP4 playback. Usage:

    python3 serve.py [--bind 0.0.0.0] [--port 8000]
"""
import argparse
import mimetypes
import os
import re
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.realpath(__file__))
RANGE_RE = re.compile(r"^bytes=(\d*)-(\d*)$")
CHUNK = 64 * 1024


class RangeHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        # Keep the terminal quiet; the server is meant to just sit and serve.
        pass

    def _resolve(self):
        raw = urllib.parse.urlsplit(self.path).path
        path = urllib.parse.unquote(raw)
        if path in ("", "/"):
            path = "/index.html"
        rel = os.path.normpath(path.lstrip("/"))
        if rel.startswith(".."):
            return None
        full = os.path.realpath(os.path.join(ROOT, rel))
        if full != ROOT and not full.startswith(ROOT + os.sep):
            return None
        return full

    def _send_common_headers(self, content_type, size, last_modified):
        self.send_header("Content-Type", content_type)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Last-Modified", last_modified)

    def do_HEAD(self):
        self._serve(head_only=True)

    def do_GET(self):
        self._serve(head_only=False)

    def _serve(self, head_only):
        full = self._resolve()
        if not full or not os.path.isfile(full):
            body = b"Not found\n"
            self.send_response(404)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            if not head_only:
                self.wfile.write(body)
            return

        content_type = mimetypes.guess_type(full)[0] or "application/octet-stream"
        stat = os.stat(full)
        size = stat.st_size
        last_modified = self.date_time_string(stat.st_mtime)

        start, end = 0, size - 1
        partial = False
        range_header = self.headers.get("Range")
        if range_header:
            match = RANGE_RE.match(range_header.strip())
            if not match:
                self.send_error(416, "Invalid Range")
                return
            first, last = match.groups()
            if not first and not last:
                self.send_error(416, "Invalid Range")
                return
            if first == "":
                length = int(last)
                if length <= 0:
                    self.send_error(416, "Invalid Range")
                    return
                start = max(0, size - length)
                end = size - 1
            else:
                start = int(first)
                end = int(last) if last else size - 1
                if start >= size or end < start:
                    self.send_response(416)
                    self.send_header("Content-Range", f"bytes */{size}")
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                end = min(end, size - 1)
            partial = True

        length = max(0, end - start + 1)
        self.send_response(206 if partial else 200)
        self._send_common_headers(content_type, size, last_modified)
        if partial:
            self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
        self.send_header("Content-Length", str(length))
        self.end_headers()
        if head_only or length == 0:
            return

        with open(full, "rb") as fh:
            fh.seek(start)
            remaining = length
            try:
                while remaining > 0:
                    chunk = fh.read(min(CHUNK, remaining))
                    if not chunk:
                        break
                    self.wfile.write(chunk)
                    remaining -= len(chunk)
            except (BrokenPipeError, ConnectionResetError):
                pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8000)
    args = parser.parse_args()
    server = ThreadingHTTPServer((args.bind, args.port), RangeHandler)
    print(f"Serving {ROOT} on http://{args.bind}:{args.port}/", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
