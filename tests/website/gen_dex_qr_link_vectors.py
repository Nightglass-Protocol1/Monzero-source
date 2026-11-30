#!/usr/bin/env python3
"""Test vectors of the DEX page <-> phone app QR link ("monzero-dex-link/1", see tests/website/dex-qr-link/DESIGN.md),
made with an implementation independent of both sides (Python `cryptography`). The page (dex-link-remote.js, WebCrypto)
and the app (DexLink.java, Bouncy Castle + javax.crypto) must give the same bytes.

    python3 -I tests/website/gen_dex_qr_link_vectors.py > tests/website/dex_qr_link_vectors.json

Fixed keys and secrets: test values only, never used anywhere else.
"""
import base64, hashlib, json, struct, sys, urllib.parse
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives import hashes, serialization

LABEL = b"monzero-dex-link/1"


def b64u(b): return base64.urlsafe_b64encode(b).rstrip(b"=").decode()
def pub(priv): return X25519PrivateKey.from_private_bytes(priv).public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def boxes(secret, sid):
    return (hashlib.sha256(LABEL + b"\x01" + sid + secret).digest(), hashlib.sha256(LABEL + b"\x02" + sid + secret).digest())


def info(sid, page_pub, app_pub, origin, relay, expires):
    o, r = origin.encode(), relay.encode()
    return LABEL + sid + page_pub + app_pub + struct.pack(">H", len(o)) + o + struct.pack(">H", len(r)) + r + struct.pack(">Q", expires)


def keys(shared, secret, inf):
    okm = HKDF(algorithm=hashes.SHA256(), length=68, salt=secret, info=inf).derive(shared)
    return okm[:32], okm[32:64], "%06d" % (struct.unpack(">I", okm[64:68])[0] % 1000000)


def seal(key, kind, seq, sid, plain, app_pub=b""):
    header = bytes([1, kind]) + struct.pack(">Q", seq) + app_pub
    nonce = b"\x00\x00\x00" + bytes([kind]) + struct.pack(">Q", seq)
    if len(header) + len(plain) + 16 < 48:
        plain = plain + b" " * (48 - len(header) - len(plain) - 16)
    return header + AESGCM(key).encrypt(nonce, plain, header + sid)


def vector(name, page_priv, app_priv, secret, sid, origin, relay, expires):
    pp, ap = pub(page_priv), pub(app_priv)
    shared = X25519PrivateKey.from_private_bytes(app_priv).exchange(X25519PrivateKey.from_private_bytes(page_priv).public_key())
    to_app, to_page = boxes(secret, sid)
    inf = info(sid, pp, ap, origin, relay, expires)
    k_p2a, k_a2p, code = keys(shared, secret, inf)
    qr = "monzero-dex-link:1?" + "&".join([
        "o=" + urllib.parse.quote(origin, safe=""), "r=" + urllib.parse.quote(relay, safe=""), "s=" + b64u(sid),
        "k=" + b64u(pp), "p=" + b64u(secret), "e=" + str(expires)])
    hello_plain = b'{"t":"hello","app":"monzero-wallet","bridge":2,"ts":1764500000}'
    req_plain = b'{"t":"req","id":"0001","method":"POST","path":"/v1/take","body":{"id":"0x' + b"ab" * 32 + b'"}}'
    res_plain = b'{"t":"res","id":"0001","status":200,"body":{"ok":true}}'
    short_plain = b'{"t":"bye"}'
    return {
        "name": name, "pagePriv": page_priv.hex(), "appPriv": app_priv.hex(), "secret": secret.hex(), "sid": sid.hex(),
        "origin": origin, "relay": relay, "expires": expires,
        "pagePub": pp.hex(), "appPub": ap.hex(), "shared": shared.hex(), "qr": qr,
        "boxToApp": "0x" + to_app.hex(), "boxToPage": "0x" + to_page.hex(), "info": inf.hex(),
        "keyPageToApp": k_p2a.hex(), "keyAppToPage": k_a2p.hex(), "code": code,
        "hello": {"plain": hello_plain.decode(), "sealed": seal(k_a2p, 1, 0, sid, hello_plain, ap).hex()},
        "pageMessage": {"seq": 1, "plain": req_plain.decode(), "sealed": seal(k_p2a, 2, 1, sid, req_plain).hex()},
        "appMessage": {"seq": 7, "plain": res_plain.decode(), "sealed": seal(k_a2p, 3, 7, sid, res_plain).hex()},
        "shortMessage": {"seq": 2, "plain": short_plain.decode(), "sealed": seal(k_p2a, 2, 2, sid, short_plain).hex()},
    }


def h(label, n=32): return hashlib.sha256(b"monzero-dex-link test vector " + label).digest()[:n]


out = {"schema": "monzero-dex-link/1 vectors", "vectors": [
    vector("site", h(b"page"), h(b"app"), h(b"secret"), h(b"sid", 16), "https://monzero.org", "https://relay1.monzero.org", 1764500180),
    vector("local test page", h(b"page2"), h(b"app2"), h(b"secret2"), h(b"sid2", 16), "http://127.0.0.1:8090", "http://127.0.0.1:18790", 1764600000),
]}
json.dump(out, sys.stdout, indent=1)
sys.stdout.write("\n")
