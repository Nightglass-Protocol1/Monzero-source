#!/usr/bin/env python3
"""website/dex/mail.php (the phone link's mail through the site) against a fake relay, with PHP's own server.
Checks: which relay, same-origin only, relay allowlist, mailbox/sealed formats, size, rate limits, pass-through.
Run: python3 -I tests/website/test_dex_mail_php.py"""
import http.server, json, os, shutil, socket, subprocess, sys, tempfile, threading, time, urllib.error, urllib.request

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "website")
got = []


class Relay(http.server.BaseHTTPRequestHandler):
    def reply(self, obj, code=200):
        b = json.dumps(obj).encode()
        self.send_response(code); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)

    def do_GET(self):
        got.append(("GET", self.path))
        if self.path.startswith("/v1/info"): return self.reply({"relay": True})
        return self.reply({"to": "x", "mail": [{"at": 5, "sealed": "0x" + "ab" * 60}, {"at": "bad", "sealed": 1}]})

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        got.append(("POST", self.path, json.loads(body)))
        return self.reply({"to": "x", "kept": True})

    def log_message(self, *a): pass


def free():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


rp, pp = free(), free()
relay = http.server.ThreadingHTTPServer(("127.0.0.1", rp), Relay)
threading.Thread(target=relay.serve_forever, daemon=True).start()
priv = tempfile.mkdtemp(); tmp = tempfile.mkdtemp()
RELAY = "http://127.0.0.1:%d" % rp
open(os.path.join(priv, "dex-status.php"), "w").write("<?php return ['relays' => ['%s/']];" % RELAY)
env = dict(os.environ, MONZERO_PRIVATE_DIR=priv, TMPDIR=tmp)
php = subprocess.Popen(["php", "-d", "sys_temp_dir=" + tmp, "-S", "127.0.0.1:%d" % pp, "-t", ROOT], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(0.8)
BASE = "http://127.0.0.1:%d/dex/mail.php" % pp
TO = "0x" + "11" * 32
SEALED = "0x" + "22" * 60
n = 0


def call(q, body=None, headers=None, raw=None):
    data = raw if raw is not None else (json.dumps(body).encode() if body is not None else None)
    req = urllib.request.Request(BASE + q, data=data, headers=dict({"Content-Type": "application/json"}, **(headers or {})))
    try:
        with urllib.request.urlopen(req, timeout=10) as r: return r.status, json.loads(r.read())
    except urllib.error.HTTPError as e: return e.code, json.loads(e.read() or b"{}")


def check(cond, what):
    global n
    if not cond: raise SystemExit("FAILED: " + what)
    n += 1


try:
    check(call("?what=relay") == (200, {"relay": RELAY}), "which relay: the configured one, without the slash")
    r = call("?relay=" + RELAY + "&to=" + TO + "&since=3")
    check(r[0] == 200 and r[1]["mail"] == [{"at": 5, "sealed": "0x" + "ab" * 60}], "read: passed through, malformed entries dropped")
    check(got[-1] == ("GET", "/v1/mail?to=" + TO + "&since=3"), "read: the relay's /v1/mail")
    check(call("?relay=https://evil.example&to=" + TO)[0] == 400, "unknown relay refused")
    check(call("?relay=" + RELAY + "&to=0x12")[0] == 400, "bad mailbox refused")
    check(call("?relay=" + RELAY + "&to=" + TO, headers={"Sec-Fetch-Site": "cross-site"})[0] == 403, "cross-site refused")
    check(call("?relay=" + RELAY + "&to=" + TO, headers={"Origin": "https://evil.example"})[0] == 403, "other origin refused")
    check(call("?relay=" + RELAY + "&to=" + TO, headers={"Origin": "http://127.0.0.1:%d" % pp, "Sec-Fetch-Site": "same-origin"})[0] == 200, "same origin fine")
    r = call("?relay=" + RELAY, {"to": TO, "sealed": SEALED})
    check(r == (200, {"to": TO, "kept": True}) and got[-1] == ("POST", "/v1/mail", {"to": TO, "sealed": SEALED}), "write: passed through")
    check(call("?relay=" + RELAY, {"to": TO, "sealed": "0x" + "22" * 47})[0] == 400, "write: under the relay's 48 bytes refused")
    check(call("?relay=" + RELAY, {"to": TO, "sealed": "0xZZ" + "22" * 60})[0] == 400, "write: not hex refused")
    check(call("?relay=" + RELAY, {"to": TO, "sealed": SEALED, "x": 1})[0] == 400, "write: extra fields refused")
    check(call("?relay=" + RELAY, {"to": TO, "sealed": "0x" + "22" * 17000})[0] == 413, "write: over 16 KB refused")
    codes = [call("?relay=" + RELAY, {"to": TO, "sealed": SEALED})[0] for _ in range(25)]
    check(codes.count(200) == 19 and codes[-1] == 429, "write: 20 per minute per visitor (%s)" % codes)
    reads = [call("?relay=" + RELAY + "&to=" + TO)[0] for _ in range(95)]
    check(429 in reads and reads.count(200) <= 90, "read: 90 per minute per visitor")
    check(call("", headers={})[0] == 400, "no relay named refused")
    print("test_dex_mail_php: all %d checks passed" % n)
finally:
    php.terminate(); relay.shutdown(); shutil.rmtree(priv, ignore_errors=True); shutil.rmtree(tmp, ignore_errors=True)
