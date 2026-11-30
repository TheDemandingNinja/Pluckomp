"""A local stand-in for the GitHub Releases API, to test the launcher's install and update without a real release.

    python tests/launcher/fake_releases.py --root DIR [--port 8765] [--rate KIB_PER_S]

DIR holds one folder per release, named by its version, with that release's assets (installer/make_release.py
output). Serves what the launcher asks:

    GET /repos/<owner>/<name>/releases/latest        the highest version in DIR
    GET /repos/<owner>/<name>/releases/tags/v<ver>
    GET /download/<ver>/<asset>

Point the launcher at it in launcher.toml: [update] api = 'http://127.0.0.1:8765'. Each request is logged with its
headers, so a test can check that the launcher sends nothing but the URL, its User-Agent and Accept. --rate slows
downloads, to stop an update in the middle of one. Standard library only.
"""

import argparse
import json
import re
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path


def version_key(v: str) -> tuple:
    return tuple(int(x) if x.isdigit() else 0 for x in v.split("."))


class Handler(BaseHTTPRequestHandler):
    root: Path
    rate: int
    port: int

    def log_message(self, fmt, *args):
        pass

    def release(self, ver: str) -> dict | None:
        d = self.root / ver
        if not (d / "release.json").is_file():
            return None
        assets = [{"name": p.name, "size": p.stat().st_size,
                   "browser_download_url": f"http://127.0.0.1:{self.port}/download/{ver}/{p.name}"}
                  for p in sorted(d.iterdir()) if p.is_file()]
        return {"tag_name": f"v{ver}", "name": f"Pluckomp {ver}", "draft": False, "prerelease": False, "assets": assets}

    def send(self, code: int, body: bytes, ctype: str) -> None:
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        headers = {k: v for k, v in self.headers.items()}
        print(f"GET {self.path} {json.dumps(headers)}", flush=True)
        if m := re.fullmatch(r"/repos/[^/]+/[^/]+/releases/latest", self.path):
            vers = sorted((p.name for p in self.root.iterdir() if (p / "release.json").is_file()), key=version_key)
            rel = self.release(vers[-1]) if vers else None
        elif m := re.fullmatch(r"/repos/[^/]+/[^/]+/releases/tags/v([^/]+)", self.path):
            rel = self.release(m.group(1))
        elif m := re.fullmatch(r"/download/([^/]+)/([^/]+)", self.path):
            f = self.root / m.group(1) / m.group(2)
            if not f.is_file() or ".." in self.path:
                return self.send(404, b"not found", "text/plain")
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(f.stat().st_size))
            self.end_headers()
            with open(f, "rb") as fh:
                while chunk := fh.read(64 * 1024):
                    try:
                        self.wfile.write(chunk)
                    except OSError:
                        return
                    if self.rate:
                        time.sleep(len(chunk) / (self.rate * 1024))
            return
        else:
            return self.send(404, b'{"message": "Not Found"}', "application/json")
        if rel is None:
            return self.send(404, b'{"message": "Not Found"}', "application/json")
        self.send(200, json.dumps(rel).encode(), "application/json")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--root", type=Path, required=True)
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--rate", type=int, default=0, help="KiB/s for downloads (0: as fast as possible)")
    a = ap.parse_args()
    Handler.root, Handler.rate, Handler.port = a.root.resolve(), a.rate, a.port
    print(f"serving releases from {Handler.root} on http://127.0.0.1:{a.port}", flush=True)
    ThreadingHTTPServer(("127.0.0.1", a.port), Handler).serve_forever()


if __name__ == "__main__":
    sys.exit(main())
