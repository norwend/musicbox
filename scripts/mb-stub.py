#!/usr/bin/env python3
"""mb-stub.py — локальный stub внешних сервисов для E2E.

  python3 scripts/mb-stub.py <port> <root>

Отдаёт файлы из <root> (MusicBrainz, CAA, LRCLIB) и отвечает на
last.fm API (/2.0/): track.updateNowPlaying, track.scrobble и track.getSimilar.
"""
import json
import sys
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 18090
ROOT = sys.argv[2] if len(sys.argv) > 2 else "build/mb-stub"


class Handler(SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=ROOT, **kwargs)

    def send_json(self, payload):
        data = json.dumps(payload).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        parsed = urlparse(self.path)
        if parsed.path.startswith("/bot") and parsed.path.rstrip("/").endswith("/sendMessage"):
            params = parse_qs(parsed.query)
            print("TELEGRAM sendMessage chat_id=%s text=%s" % (
                (params.get("chat_id") or [""])[0], (params.get("text") or [""])[0]), flush=True)
            self.send_json({"ok": True, "result": {"message_id": 1}})
            return
        if parsed.path.rstrip("/") == "/2.0":
            self.handle_lastfm(parse_qs(parsed.query))
            return
        super().do_GET()

    def do_POST(self):
        parsed = urlparse(self.path)
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length).decode("utf-8", "replace")
        if parsed.path.rstrip("/") == "/2.0":
            params = parse_qs(body)
            self.handle_lastfm(params)
            return
        self.send_response(404)
        self.end_headers()

    def handle_lastfm(self, params):
        method = (params.get("method") or [""])[0]
        artist = (params.get("artist") or [""])[0]
        track = (params.get("track") or [""])[0]
        if method in ("track.scrobble", "track.updateNowPlaying"):
            # E2E проверяет, что play и complete дают разные вызовы last.fm.
            print("LASTFM %s artist=%s track=%s" % (method, artist, track), flush=True)
        if method == "track.scrobble":
            payload = {"scrobbles": {"@attr": {"accepted": 1, "ignored": 0},
                                     "scrobble": {"artist": artist,
                                                  "track": track,
                                                  "timestamp": (params.get("timestamp") or [""])[0]}}}
        elif method == "track.updateNowPlaying":
            payload = {"nowplaying": {"artist": artist, "track": track}}
        elif method == "track.getSimilar":
            payload = {"similartracks": {"track": [
                {"name": "Similar One", "artist": {"name": "Similar Artist"}},
                {"name": "Similar Two", "artist": {"name": "Similar Artist"}},
            ]}}
        else:
            payload = {"error": 3, "message": f"unknown method {method}"}
        data = json.dumps(payload).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args):
        pass


ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
