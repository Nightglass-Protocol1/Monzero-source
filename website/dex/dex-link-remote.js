/* The DEX page on a computer <-> the Monzero Wallet app on a phone, over the DEX relays' sealed mail
   ("monzero-dex-link/1"; design: tests/website/dex-qr-link/DESIGN.md).

   The page shows a QR code with a one-time secret, its fresh X25519 public key, the relay and an
   expiry. The app scans it, answers with its own fresh key; both derive the same keys (X25519 ->
   HKDF-SHA256 salted with the secret) and show the same six-digit code, which the user compares
   before accepting in the app (with the PIN). Every message after that is AES-256-GCM sealed in
   one direction's key, numbered (replays are dropped) and bound to the session id. A relay sees
   two random mailbox ids and sealed bytes; it can delay or drop mail, never read or forge it.

   The page holds no key of the user's: it can do exactly what the phone's own browser can do over
   the app's loopback link (read balances, ASK for a swap); every swap is confirmed in the app.
   Needs WebCrypto with X25519 (Chrome/Edge 133+, Firefox 130+, Safari 17+). No other library. */
(function (root) {
  "use strict";
  var LABEL = "monzero-dex-link/1";
  var QR_SECONDS = 180, QR_GRACE = 60, POLL_MS = 2500, PING_MS = 120000, SILENT_MS = 180000, SESSION_MS = 12 * 3600 * 1000, CALL_MS = 30000;
  var enc = new TextEncoder(), dec = new TextDecoder();
  function subtle() { return root.crypto && root.crypto.subtle; }

  // ---- bytes
  function concat() {
    var n = 0, i, parts = Array.prototype.slice.call(arguments);
    for (i = 0; i < parts.length; i++) n += parts[i].length;
    var out = new Uint8Array(n), at = 0;
    for (i = 0; i < parts.length; i++) { out.set(parts[i], at); at += parts[i].length; }
    return out;
  }
  function hex(b) { var s = ""; for (var i = 0; i < b.length; i++) s += (b[i] < 16 ? "0" : "") + b[i].toString(16); return s; }
  function unhex(s) {
    s = String(s).replace(/^0x/, "");
    if (s.length % 2 || /[^0-9a-fA-F]/.test(s)) return null;
    var out = new Uint8Array(s.length / 2);
    for (var i = 0; i < out.length; i++) out[i] = parseInt(s.substr(i * 2, 2), 16);
    return out;
  }
  function b64u(b) { var s = ""; for (var i = 0; i < b.length; i++) s += String.fromCharCode(b[i]); return btoa(s).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, ""); }
  function u16(n) { return new Uint8Array([(n >> 8) & 255, n & 255]); }
  function u64(n) {   // n < 2^53
    var out = new Uint8Array(8), hi = Math.floor(n / 4294967296), lo = n >>> 0;
    out[0] = hi >>> 24; out[1] = (hi >>> 16) & 255; out[2] = (hi >>> 8) & 255; out[3] = hi & 255;
    out[4] = lo >>> 24; out[5] = (lo >>> 16) & 255; out[6] = (lo >>> 8) & 255; out[7] = lo & 255;
    return out;
  }
  function readU64(b, at) { var hi = ((b[at] << 24) >>> 0) + (b[at + 1] << 16) + (b[at + 2] << 8) + b[at + 3]; var lo = ((b[at + 4] << 24) >>> 0) + (b[at + 5] << 16) + (b[at + 6] << 8) + b[at + 7]; return hi * 4294967296 + lo; }
  function random(n) { var b = new Uint8Array(n); root.crypto.getRandomValues(b); return b; }
  function sha256(b) { return subtle().digest("SHA-256", b).then(function (d) { return new Uint8Array(d); }); }

  // ---- the protocol's derivations (the same in DexLink.java; vectors in tests/website/dex_qr_link_vectors.json)
  function boxes(secret, sid) {
    var l = enc.encode(LABEL);
    return Promise.all([sha256(concat(l, new Uint8Array([1]), sid, secret)), sha256(concat(l, new Uint8Array([2]), sid, secret))])
      .then(function (b) { return { toApp: "0x" + hex(b[0]), toPage: "0x" + hex(b[1]) }; });
  }
  function info(sid, pagePub, appPub, origin, relay, expires) {
    var o = enc.encode(origin), r = enc.encode(relay);
    return concat(enc.encode(LABEL), sid, pagePub, appPub, u16(o.length), o, u16(r.length), r, u64(expires));
  }
  function keys(shared, secret, inf) {
    var zero = true;
    for (var i = 0; i < shared.length; i++) if (shared[i]) zero = false;
    if (zero) return Promise.reject(new Error("bad key"));
    return subtle().importKey("raw", shared, "HKDF", false, ["deriveBits"]).then(function (k) {
      return subtle().deriveBits({ name: "HKDF", hash: "SHA-256", salt: secret, info: inf }, k, 68 * 8);
    }).then(function (bits) {
      var okm = new Uint8Array(bits), n = ((okm[64] << 24) >>> 0) + (okm[65] << 16) + (okm[66] << 8) + okm[67];
      return { pageToApp: okm.slice(0, 32), appToPage: okm.slice(32, 64), code: String(n % 1000000).padStart(6, "0") };
    });
  }
  function header(kind, seq, appPub) { return concat(new Uint8Array([1, kind]), u64(seq), appPub || new Uint8Array(0)); }
  function nonce(kind, seq) { return concat(new Uint8Array([0, 0, 0, kind]), u64(seq)); }
  function aes(raw, use) { return subtle().importKey("raw", raw, "AES-GCM", false, [use]); }
  // kind 1: the app's hello (carries its key, seq 0); 2: page -> app; 3: app -> page
  function seal(keyRaw, kind, seq, sid, plain, appPub) {
    var h = header(kind, seq, appPub);
    if (h.length + plain.length + 16 < 48) plain = concat(plain, enc.encode(" ".repeat(48 - h.length - plain.length - 16)));
    return aes(keyRaw, "encrypt").then(function (k) {
      return subtle().encrypt({ name: "AES-GCM", iv: nonce(kind, seq), additionalData: concat(h, sid), tagLength: 128 }, k, plain);
    }).then(function (ct) { return concat(h, new Uint8Array(ct)); });
  }
  function parse(sealed) {
    if (!sealed || sealed.length < 48 || sealed[0] !== 1 || sealed[1] < 1 || sealed[1] > 3) return null;
    var kind = sealed[1], seq = readU64(sealed, 2), at = 10, appPub = null;
    if (kind === 1) { appPub = sealed.slice(10, 42); at = 42; if (seq !== 0) return null; }
    else if (seq < 1) return null;
    return { kind: kind, seq: seq, appPub: appPub, header: sealed.slice(0, at), body: sealed.slice(at) };
  }
  function open(keyRaw, m, sid) {
    return aes(keyRaw, "decrypt").then(function (k) {
      return subtle().decrypt({ name: "AES-GCM", iv: nonce(m.kind, m.seq), additionalData: concat(m.header, sid), tagLength: 128 }, k, m.body);
    }).then(function (p) { return JSON.parse(dec.decode(new Uint8Array(p))); });
  }
  // Numbers seen from the other side: each accepted once; older than the last 64 refused
  function Window() { this.max = 0; this.seen = {}; }
  Window.prototype.accept = function (seq) {
    if (seq <= this.max - 64 || this.seen[seq]) return false;
    this.seen[seq] = true;
    if (seq > this.max) {
      this.max = seq;
      for (var k in this.seen) if (Number(k) <= this.max - 64) delete this.seen[k];
    }
    return true;
  };
  function qrText(origin, relay, sid, pagePub, secret, expires) {
    return "monzero-dex-link:1?o=" + encodeURIComponent(origin) + "&r=" + encodeURIComponent(relay) + "&s=" + b64u(sid) +
      "&k=" + b64u(pagePub) + "&p=" + b64u(secret) + "&e=" + expires;
  }

  function supported() {
    if (!subtle() || !root.crypto.getRandomValues || !root.TextEncoder) return Promise.resolve(false);
    return subtle().generateKey({ name: "X25519" }, false, ["deriveBits"]).then(function () { return true; }, function () { return false; });
  }

  /* One link session. `mail` is the transport: mail("get", {to, since}) -> {mail: [{at, sealed}]},
     mail("post", {to, sealed}) -> {kept: true}; both through the site's /dex/mail.php. */
  function Session(opts) {
    this.origin = opts.origin; this.relay = opts.relay; this.mail = opts.mail;
    this.now = opts.now || function () { return Date.now(); };
    this.state = "starting"; this.code = ""; this.status = null; this.error = "";
    this.sendSeq = 0; this.window = new Window(); this.pending = {}; this.cursor = 0; this.timers = [];
    this.listeners = []; this.heard = 0; this.started = this.now();
  }
  Session.prototype.on = function (f) { this.listeners.push(f); };
  Session.prototype.emit = function () { var s = this; this.listeners.forEach(function (f) { try { f(s); } catch (e) {} }); };
  Session.prototype.set = function (state, why) {
    if (this.state === state) return;
    this.state = state; if (why) this.error = why;
    if (state === "refused" || state === "expired" || state === "ended" || state === "conflict" || state === "lost") this.stop();
    this.emit();
  };
  Session.prototype.start = function (fixed) {
    var s = this;
    fixed = fixed || {};
    s.secret = fixed.secret || random(32); s.sid = fixed.sid || random(16);
    s.expires = fixed.expires || Math.floor(s.now() / 1000) + QR_SECONDS;
    var pair = fixed.keyPair ? Promise.resolve(fixed.keyPair) : subtle().generateKey({ name: "X25519" }, false, ["deriveBits"]);
    return pair.then(function (kp) {
      s.keyPair = kp;
      return subtle().exportKey("raw", kp.publicKey);
    }).then(function (raw) {
      s.pagePub = new Uint8Array(raw);
      return boxes(s.secret, s.sid);
    }).then(function (b) {
      s.boxes = b;
      s.qr = qrText(s.origin, s.relay, s.sid, s.pagePub, s.secret, s.expires);
      s.set("waiting");
      if (!fixed.noPoll) s.loop();
      return s;
    });
  };
  Session.prototype.stop = function () { this.stopped = true; this.timers.forEach(clearTimeout); this.timers = [];
    var p = this.pending; this.pending = {};
    Object.keys(p).forEach(function (id) { p[id].no(new Error("The link to the app has ended.")); }); };
  Session.prototype.later = function (f, ms) { var s = this; if (!s.stopped) s.timers.push(setTimeout(function () { if (!s.stopped) f(); }, ms)); };
  Session.prototype.loop = function () {
    var s = this;
    s.poll().catch(function () {}).then(function () { s.check(); s.later(function () { s.loop(); }, POLL_MS); });
  };
  // Time limits: an unanswered code expires; a connected app that stops talking, or 12 hours, ends it
  Session.prototype.check = function () {
    var now = this.now();
    if ((this.state === "waiting" || this.state === "answered") && now / 1000 > this.expires + QR_GRACE + (this.state === "answered" ? 180 : 0)) this.set("expired");
    else if (this.state === "connected" && now - this.heard > SILENT_MS) this.set("lost", "The Monzero Wallet app stopped answering.");
    else if (this.state === "connected" && now - this.started > SESSION_MS) this.close();
    else if (this.state === "connected" && now - (this.lastSent || 0) > PING_MS) this.send({ t: "ping" }).catch(function () {});
  };
  Session.prototype.poll = function () {
    var s = this;
    return s.mail("get", { to: s.boxes.toPage, since: s.cursor }).then(function (r) {
      var list = (r && r.mail) || [], chain = Promise.resolve();
      list.forEach(function (m) {
        if (typeof m.at === "number" && m.at > s.cursor) s.cursor = m.at;
        chain = chain.then(function () { return s.receive(unhex(m.sealed)); }).catch(function () {});
      });
      return chain;
    });
  };
  Session.prototype.receive = function (bytes) {
    var s = this, m = parse(bytes);
    if (!m || s.stopped) return Promise.resolve();
    if (m.kind === 1) {
      if (s.app && hex(m.appPub) === hex(s.app)) return Promise.resolve();   // the same hello again
      if (s.now() / 1000 > s.expires + QR_GRACE) return Promise.resolve();
      return subtle().importKey("raw", m.appPub, { name: "X25519" }, false, []).then(function (pub) {
        return subtle().deriveBits({ name: "X25519", public: pub }, s.keyPair.privateKey, 256);
      }).then(function (shared) {
        return keys(new Uint8Array(shared), s.secret, info(s.sid, s.pagePub, m.appPub, s.origin, s.relay, s.expires));
      }).then(function (k) {
        return open(k.appToPage, m, s.sid).then(function (hello) {
          if (!hello || hello.t !== "hello" || hello.app !== "monzero-wallet") return;
          // A second, different app answering this code: someone else has it too. Nothing is trusted.
          if (s.app) { s.set("conflict", "Two devices answered this code. For safety it was cancelled; make a new one."); return; }
          if (s.state !== "waiting") return;
          s.app = m.appPub; s.k = k; s.code = k.code; s.heard = s.now();
          s.set("answered");
        });
      });
    }
    if (m.kind !== 3 || !s.k) return Promise.resolve();
    return open(s.k.appToPage, m, s.sid).then(function (msg) {
      if (!s.window.accept(m.seq)) return;
      s.heard = s.now();
      if (msg.t === "pair") {
        if (msg.state === "accepted" && s.state === "answered") { s.started = s.lastSent = s.now(); s.set("connected"); }
        else if (msg.state === "refused") s.set("refused", "The connection was refused in the app.");
      } else if (msg.t === "status" && s.state === "connected" && msg.body) { s.status = msg.body; s.emit(); }
      else if (msg.t === "res" && s.pending[msg.id]) { var p = s.pending[msg.id]; delete s.pending[msg.id]; p.ok(msg.body || {}); }
      else if (msg.t === "bye") { s.why = String(msg.why || ""); s.set("ended", "The link was ended in the Monzero Wallet app."); }
    });
  };
  Session.prototype.send = function (msg) {
    var s = this;
    if (!s.k) return Promise.reject(new Error("not connected"));
    msg.ts = Math.floor(s.now() / 1000);
    var seq = ++s.sendSeq;
    s.lastSent = s.now();
    return seal(s.k.pageToApp, 2, seq, s.sid, enc.encode(JSON.stringify(msg))).then(function (sealed) {
      return s.mail("post", { to: s.boxes.toApp, sealed: "0x" + hex(sealed) });
    }).then(function (r) { if (!r || !r.kept) throw new Error("The relay did not take the message" + (r && r.error ? ": " + r.error : ".")); return r; });
  };
  // A request of the loopback API (/v1/...), answered by the app. Status is pushed by the app: no round trip.
  Session.prototype.call = function (path, body) {
    var s = this;
    if (path === "/v1/status" && !body) {
      if (s.state !== "connected") return Promise.resolve({ ok: false, error: "not connected" });
      if (s.status) return Promise.resolve(s.status);
      return new Promise(function (ok) { var n = 0; (function wait() { if (s.status || ++n > 40 || s.state !== "connected") ok(s.status || { ok: false, error: "no status yet" }); else setTimeout(wait, 250); })(); });
    }
    if (s.state !== "connected") return Promise.reject(new Error("The app is not connected."));
    var id = hex(random(6));
    return new Promise(function (ok, no) {
      var t = setTimeout(function () { if (s.pending[id]) { delete s.pending[id]; no(new Error("The Monzero Wallet app did not answer. Is it open, with Swap on?")); } }, CALL_MS);
      s.pending[id] = { ok: function (r) { clearTimeout(t); ok(r); }, no: function (e) { clearTimeout(t); no(e); } };
      s.send({ t: "req", id: id, method: body ? "POST" : "GET", path: path, body: body || {} }).catch(function (e) { if (s.pending[id]) { delete s.pending[id]; clearTimeout(t); no(e); } });
    });
  };
  Session.prototype.close = function () {
    var s = this, bye = s.k && (s.state === "connected" || s.state === "answered") ? s.send({ t: "bye" }).catch(function () {}) : Promise.resolve();
    s.set("ended");
    return bye;
  };

  root.MonzeroDexRemote = {
    supported: supported,
    start: function (opts, fixed) { return new Session(opts).start(fixed); },
    _t: { boxes: boxes, info: info, keys: keys, seal: seal, parse: parse, open: open, Window: Window, qrText: qrText, hex: hex, unhex: unhex, b64u: b64u, Session: Session }
  };
})(typeof window !== "undefined" ? window : globalThis);
