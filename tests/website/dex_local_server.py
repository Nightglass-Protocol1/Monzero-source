#!/usr/bin/env python3
"""Serve this branch's website/ on 127.0.0.1 for tests of the DEX page with a wallet app on an
emulator, without PHP: static files, plus stand-ins for the three endpoints the page reads.

    dex_local_server.py [port=8090] [relay=http://127.0.0.1:18790]

  /dex/relay.php   -> the same JSON shape as website/dex/relay.php, read from ONE local test relay
  /dex/api.php     -> {"live": true}
  /markets/api.php -> {"coins": []}

Open http://127.0.0.1:<port>/dex/?testnet=1 (a local copy of the page trades test networks only).
Test use only: never run it against a live relay as a public server.
"""
import http.server, json, os, sys, urllib.parse, urllib.request

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8090
RELAY = sys.argv[2] if len(sys.argv) > 2 else "http://127.0.0.1:18790"
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "website")
ALLOWED = {"info", "sponsor", "listings", "prints", "candles", "trades"}


class Handler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *a, **k):
        super().__init__(*a, directory=ROOT, **k)

    def send_json(self, obj):
        body = json.dumps(obj).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        url = urllib.parse.urlparse(self.path)
        q = urllib.parse.parse_qs(url.query)
        if url.path == "/dex/api.php":
            return self.send_json({"live": True})
        if url.path == "/markets/api.php":
            return self.send_json({"coins": []})
        if url.path == "/dex/relay.php":
            what = (q.get("what") or ["info"])[0]
            if what not in ALLOWED:
                return self.send_json({"error": "what"})
            query = {}
            if "pair" in q:
                query["pair"] = q["pair"][0]
            if what == "listings":
                query["partial"] = 1
            try:
                with urllib.request.urlopen(RELAY + "/v1/" + what + "?" + urllib.parse.urlencode(query), timeout=8) as r:
                    data = json.load(r)
            except Exception:
                return self.send_json({"relay": None})
            out = {"relay": "local test relay"}
            if isinstance(data, dict):
                out.update(data)
            return self.send_json(out)
        return super().do_GET()

    def log_message(self, *a):
        pass


if __name__ == "__main__":
    http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
