#!/usr/bin/env python3
"""Serve build/web locally the way the real host should.

Two things a plain `python -m http.server` gets wrong for this site:
  - COOP/COEP headers. With them the page is "cross-origin isolated",
    which lets the ONNX runtime in tts-worker.js run multi-threaded
    (SharedArrayBuffer); without them it silently falls back to one
    thread and speech synthesis is several times slower.
  - MIME types for .mjs and .wasm (needed for module workers and
    streaming wasm compilation).
The production web server (Caddy on the VPS) needs the same headers.

Usage: tools/serve_web.py [port]   (default 8000, binds 0.0.0.0 so an
iPad on the same network can open http://<this machine>:8000/ - note
iOS only allows the microphone on https or localhost).
"""
import functools, http.server, os, sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "web")


class Handler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".js": "text/javascript", ".mjs": "text/javascript",
        ".wasm": "application/wasm", ".onnx": "application/octet-stream",
        ".bin": "application/octet-stream", ".json": "application/json",
    }

    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cache-Control", "no-cache")
        super().end_headers()


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8000
    handler = functools.partial(Handler, directory=ROOT)
    print(f"serving {os.path.normpath(ROOT)} on http://0.0.0.0:{port}/")
    http.server.ThreadingHTTPServer(("0.0.0.0", port), handler).serve_forever()
