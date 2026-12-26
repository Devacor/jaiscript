"""Serves the site locally the way jaiscript.com serves it: the Demos page cross-origin isolated (as play/.htaccess makes
them on Apache), .wasm as application/wasm, a part of a file where a browser asks for one (a video is sought that way),
and 404.html for a path that is not there.

    python docs/site_tools/serve_site.py [--port 8000] [--root docs/site] [--no-isolation]

--no-isolation leaves the headers off, so the Demos page falls back to the stepped engine.
"""
import argparse
import functools
import http.server
import pathlib
import re

SITE = pathlib.Path(__file__).resolve().parent.parent / "site"


class SiteHandler(http.server.SimpleHTTPRequestHandler):
    isolate = True

    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".wasm": "application/wasm",
                      ".js": "text/javascript", ".json": "application/json", ".mp4": "video/mp4", ".webm": "video/webm"}

    def send_head(self):
        if self.path.split("?")[0] in ("/examples", "/examples/", "/examples/index.html"):   # as .htaccess says
            self.send_response(301)
            self.send_header("Location", "/play/index.html")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return None
        wanted = re.fullmatch(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        path = pathlib.Path(self.translate_path(self.path))
        if not wanted or not path.is_file():
            return super().send_head()
        size = path.stat().st_size
        first, last = int(wanted[1]), min(int(wanted[2] or size - 1), size - 1)
        if first > last:
            self.send_response(416)
            self.send_header("Content-Range", "bytes */%d" % size)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return None
        self.send_response(206)
        self.send_header("Content-Type", self.guess_type(str(path)))
        self.send_header("Content-Range", "bytes %d-%d/%d" % (first, last, size))
        self.send_header("Content-Length", str(last - first + 1))
        self.end_headers()
        source = path.open("rb")
        source.seek(first)
        self.left = last - first + 1
        return source

    def copyfile(self, source, outputfile):
        left, self.left = getattr(self, "left", None), None
        try:
            if left is None:
                super().copyfile(source, outputfile)
                return
            while left > 0:
                block = source.read(min(left, 1 << 16))
                if not block:
                    break
                outputfile.write(block)
                left -= len(block)
        except (ConnectionResetError, ConnectionAbortedError, BrokenPipeError):
            pass   # a player that has what it wants hangs up

    def end_headers(self):
        address = self.path.split("?")[0]
        if self.isolate and (address.startswith("/play/") or address in ("/", "/index.html")):
            self.send_header("Cross-Origin-Opener-Policy", "same-origin")
            self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        elif self.isolate and address.endswith("/sample-worker.js"):   # the front page starts it, and .htaccess says the same
            self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def send_error(self, code, message=None, explain=None):
        page = pathlib.Path(self.directory) / "404.html"
        if code != 404 or self.command != "GET" or not page.is_file():
            super().send_error(code, message, explain)
            return
        body = page.read_bytes()
        self.send_response(404)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


class SiteServer(http.server.ThreadingHTTPServer):
    request_queue_size = 128   # a page asks for its pictures all at once


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--root", default=str(SITE))
    parser.add_argument("--no-isolation", action="store_true")
    args = parser.parse_args()
    SiteHandler.isolate = not args.no_isolation
    handler = functools.partial(SiteHandler, directory=args.root)
    with SiteServer(("127.0.0.1", args.port), handler) as server:
        print("serving %s on http://127.0.0.1:%d/" % (args.root, args.port), flush=True)
        server.serve_forever()


if __name__ == "__main__":
    main()
