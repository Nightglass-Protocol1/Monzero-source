#!/usr/bin/env node
/* The QR link between the DEX page on a computer and the Monzero Wallet app on a phone
   (website/dex/dex-link-remote.js, "monzero-dex-link/1") and its use in the trade panel (dex-trade.js).
   1. The shared vectors (tests/website/dex_qr_link_vectors.json, made with Python `cryptography`; the
      app's DexLinkTest checks the same file): boxes, key derivation, code, QR text, sealed bytes.
   2. A session against a fake relay and a fake app built from the same primitives: scan, code, accept,
      status, a request, replays, forged mail, a wrong secret, expiry, two answering devices, bye, silence.
   3. The trade panel on a desktop: the phone button, the QR, the code, connected = app mode, take = ask.
   Run: node tests/website/test_dex_qr_link.cjs */
"use strict";
const fs = require("fs"), path = require("path"), vm = require("vm"), assert = require("assert");
const WEB = path.join(__dirname, "..", "..", "website", "dex");
const REMOTE_SRC = fs.readFileSync(path.join(WEB, "dex-link-remote.js"), "utf8");
const TRADE_SRC = fs.readFileSync(path.join(WEB, "dex-trade.js"), "utf8");
const QR_SRC = fs.readFileSync(path.join(WEB, "qrcode-generator-2.0.4.js"), "utf8");
const VECTORS = JSON.parse(fs.readFileSync(path.join(__dirname, "dex_qr_link_vectors.json"), "utf8")).vectors;
const subtle = globalThis.crypto.subtle;
let passed = 0;
function ok(cond, what) { assert(cond, what); passed++; }
function eq(a, b, what) { assert.strictEqual(a, b, what); passed++; }

function loadRemote(extra) {
  const ctx = Object.assign({ crypto: globalThis.crypto, TextEncoder, TextDecoder, btoa, setTimeout, clearTimeout, console, Promise, Uint8Array, JSON, Math, Date, Number, String, Object, Array, parseInt, encodeURIComponent }, extra || {});
  ctx.globalThis = ctx;
  vm.createContext(ctx);
  vm.runInContext(REMOTE_SRC, ctx);
  return ctx.MonzeroDexRemote;
}
const R = loadRemote(), T = R._t;
const hexb = h => Uint8Array.from(Buffer.from(h, "hex"));
const b64u = b => Buffer.from(b).toString("base64url");
async function privKey(privHex, pubHex) {
  return subtle.importKey("jwk", { kty: "OKP", crv: "X25519", d: b64u(hexb(privHex)), x: b64u(hexb(pubHex)) }, { name: "X25519" }, false, ["deriveBits"]);
}
async function keyPair(privHex, pubHex) {
  return { privateKey: await privKey(privHex, pubHex), publicKey: await subtle.importKey("raw", hexb(pubHex), { name: "X25519" }, true, []) };
}
async function x25519(privHex, pubHex, otherPub) {
  const other = await subtle.importKey("raw", otherPub, { name: "X25519" }, false, []);
  return new Uint8Array(await subtle.deriveBits({ name: "X25519", public: other }, await privKey(privHex, pubHex), 256));
}

// A fake relay: mailboxes as the relay keeps them (at >= since, oldest first, the same letter once)
function relay() {
  const boxes = {}; let clock = 1000;
  return {
    boxes, tick() { clock++; },
    mail(op, p) {
      if (op === "get") return Promise.resolve({ to: p.to, mail: (boxes[p.to] || []).filter(m => m.at >= p.since) });
      const b = boxes[p.to] = boxes[p.to] || [];
      if (!b.some(m => m.sealed === p.sealed)) b.push({ at: clock, sealed: p.sealed });
      return Promise.resolve({ to: p.to, kept: true });
    },
  };
}
// A fake app from the same primitives (the Java side is checked against the vectors in DexLinkTest)
async function fakeApp(qr, net, opts) {
  opts = opts || {};
  const u = new URL(qr.replace("monzero-dex-link:1?", "http://x/?"));
  const g = k => u.searchParams.get(k);
  const sid = Buffer.from(g("s"), "base64url"), pagePub = Buffer.from(g("k"), "base64url");
  const secret = opts.secret || Buffer.from(g("p"), "base64url"), expires = Number(g("e"));
  const kp = await subtle.generateKey({ name: "X25519" }, true, ["deriveBits"]);
  const appPub = new Uint8Array(await subtle.exportKey("raw", kp.publicKey));
  const shared = new Uint8Array(await subtle.deriveBits({ name: "X25519", public: await subtle.importKey("raw", pagePub, { name: "X25519" }, false, []) }, kp.privateKey, 256));
  const k = await T.keys(shared, secret, T.info(sid, pagePub, appPub, g("o"), g("r"), expires));
  const boxes = await T.boxes(secret, sid);
  let seq = 0; const got = [];
  const app = {
    code: k.code, boxes, k, got, sent: [],
    async post(kind, msg, forceSeq) {
      const s = kind === 1 ? 0 : (forceSeq || ++seq);
      const sealed = "0x" + T.hex(await T.seal(kind === 1 ? k.appToPage : k.appToPage, kind, s, sid, Buffer.from(JSON.stringify(msg)), kind === 1 ? appPub : undefined));
      app.sent.push(sealed);
      return net.mail("post", { to: boxes.toPage, sealed });
    },
    hello() { return app.post(1, { t: "hello", app: "monzero-wallet", bridge: 2, ts: 1 }); },
    async read() {
      const r = await net.mail("get", { to: boxes.toApp, since: 0 });
      const out = [];
      for (const m of r.mail) {
        const p = T.parse(T.unhex(m.sealed));
        try { out.push(await T.open(k.pageToApp, p, sid)); } catch (e) { out.push(null); }
      }
      return out;
    },
  };
  return app;
}
const wait = ms => new Promise(r => setTimeout(r, ms || 20));

(async () => {
  // ---- 1. vectors
  for (const v of VECTORS) {
    const sid = hexb(v.sid), secret = hexb(v.secret), pp = hexb(v.pagePub), ap = hexb(v.appPub);
    const shared = await x25519(v.appPriv, v.appPub, pp);
    eq(T.hex(shared), v.shared, v.name + ": X25519 (app side)");
    eq(T.hex(await x25519(v.pagePriv, v.pagePub, ap)), v.shared, v.name + ": X25519 (page side)");
    const b = await T.boxes(secret, sid);
    eq(b.toApp, v.boxToApp, v.name + ": mailbox to the app"); eq(b.toPage, v.boxToPage, v.name + ": mailbox to the page");
    const inf = T.info(sid, pp, ap, v.origin, v.relay, v.expires);
    eq(T.hex(inf), v.info, v.name + ": transcript");
    const k = await T.keys(shared, secret, inf);
    eq(T.hex(k.pageToApp), v.keyPageToApp, v.name + ": key page->app"); eq(T.hex(k.appToPage), v.keyAppToPage, v.name + ": key app->page"); eq(k.code, v.code, v.name + ": code");
    eq(T.qrText(v.origin, v.relay, sid, pp, secret, v.expires), v.qr, v.name + ": QR text");
    eq(T.hex(await T.seal(k.appToPage, 1, 0, sid, Buffer.from(v.hello.plain), ap)), v.hello.sealed, v.name + ": sealed hello");
    eq(T.hex(await T.seal(k.pageToApp, 2, 1, sid, Buffer.from(v.pageMessage.plain))), v.pageMessage.sealed, v.name + ": sealed page message");
    eq(T.hex(await T.seal(k.appToPage, 3, 7, sid, Buffer.from(v.appMessage.plain))), v.appMessage.sealed, v.name + ": sealed app message");
    eq(T.hex(await T.seal(k.pageToApp, 2, 2, sid, Buffer.from(v.shortMessage.plain))), v.shortMessage.sealed, v.name + ": short message padded to the relay's 48 bytes");
    // opening: right key works; wrong key, wrong session id, a flipped bit fail
    const pm = T.parse(hexb(v.pageMessage.sealed));
    eq(JSON.stringify(await T.open(k.pageToApp, pm, sid)), JSON.stringify(JSON.parse(v.pageMessage.plain)), v.name + ": opens");
    await assert.rejects(T.open(k.appToPage, pm, sid)); passed++;
    await assert.rejects(T.open(k.pageToApp, pm, hexb("00".repeat(16)))); passed++;
    const bad = hexb(v.pageMessage.sealed); bad[bad.length - 1] ^= 1;
    await assert.rejects(T.open(k.pageToApp, T.parse(bad), sid)); passed++;
    // the hello names its key; a hello with seq != 0 or a message with seq 0 is not parsed
    eq(T.hex(T.parse(hexb(v.hello.sealed)).appPub), v.appPub, v.name + ": hello carries the app key");
    const h2 = hexb(v.hello.sealed); h2[9] = 1; eq(T.parse(h2), null, "hello with seq 1 refused");
    const m0 = hexb(v.pageMessage.sealed); m0[9] = 0; eq(T.parse(m0), null, "message with seq 0 refused");
  }
  // replay window
  const w = new T.Window();
  ok(w.accept(1) && w.accept(3) && w.accept(2), "window: new numbers, out of order");
  ok(!w.accept(2) && !w.accept(3), "window: a number seen is refused");
  ok(w.accept(100) && !w.accept(36) && w.accept(37), "window: older than 64 behind refused");

  // ---- 2. sessions
  {
    const net = relay();
    const s = await R.start({ origin: "https://monzero.org", relay: "https://relay1.monzero.org", mail: net.mail }, { noPoll: true });
    eq(s.state, "waiting", "session: waiting for the scan");
    ok(/^monzero-dex-link:1\?o=https%3A%2F%2Fmonzero\.org&r=https%3A%2F%2Frelay1\.monzero\.org&s=[A-Za-z0-9_-]{22}&k=[A-Za-z0-9_-]{43}&p=[A-Za-z0-9_-]{43}&e=\d+$/.test(s.qr), "session: QR text");
    ok(s.expires - Date.now() / 1000 > 170 && s.expires - Date.now() / 1000 <= 180, "session: the code expires in 3 minutes");
    const app = await fakeApp(s.qr, net);
    await app.hello(); await s.poll();
    eq(s.state, "answered", "session: the app answered"); eq(s.code, app.code, "session: the same code on both");
    await s.call("/v1/take", { id: "x" }).then(() => assert.fail("call before accept"), e => ok(/not connected/.test(e.message), "no requests before the app accepts"));
    await app.post(3, { t: "pair", state: "accepted" }); net.tick(); await s.poll();
    eq(s.state, "connected", "session: connected after the app accepted");
    await app.post(3, { t: "status", body: { ok: true, wallet: { keysReady: true }, n: 1 } }); net.tick(); await s.poll();
    eq((await s.call("/v1/status")).n, 1, "status: the app's pushed status, no round trip");
    eq((await app.read()).length, 0, "status: nothing written to the relay for it");
    // a request: written sealed to the app's box, answered by id
    const pending = s.call("/v1/take", { id: "0xab", xmz: "10" });
    await wait();
    const asked = await app.read();
    eq(asked.length, 1, "request: one sealed message"); eq(asked[0].path, "/v1/take", "request: path"); eq(asked[0].method, "POST", "request: method"); eq(asked[0].body.xmz, "10", "request: body");
    await app.post(3, { t: "res", id: asked[0].id, status: 200, body: { ok: true, confirm: true, ask: "a1" } }); net.tick(); await s.poll();
    eq((await pending).ask, "a1", "request: answered");
    // replay: the same status letter again (a relay or anyone re-posting it) changes nothing
    await app.post(3, { t: "status", body: { ok: true, n: 2 } }); net.tick(); await s.poll();
    const old = app.sent[2];   // the status with n = 1
    net.boxes[app.boxes.toPage].push({ at: s.cursor, sealed: old }); await s.poll();
    eq(s.status.n, 2, "replay: an old status is not taken again");
    // the same sequence number with other content (forged without the key): refused
    const forged = await T.seal(new Uint8Array(32), 3, 50, new Uint8Array(16), Buffer.from('{"t":"status","body":{"n":9}}'));
    net.boxes[app.boxes.toPage].push({ at: s.cursor, sealed: "0x" + T.hex(forged) }); await s.poll();
    eq(s.status.n, 2, "forged: a letter sealed with another key is ignored");
    // bye from the app ends the session
    await app.post(3, { t: "bye", why: "app" }); net.tick(); await s.poll();
    eq(s.state, "ended", "bye: the app ended the link");
    eq(s.error, "The link was ended in the Monzero Wallet app.", "bye: said in words, not the app's reason code");
    await s.call("/v1/take", { id: "y" }).then(() => assert.fail("after bye"), () => passed++);
  }
  {
    // wrong secret: the app's hello cannot be opened, the page keeps waiting
    const net = relay();
    const s = await R.start({ origin: "https://monzero.org", relay: "https://relay1.monzero.org", mail: net.mail }, { noPoll: true });
    const app = await fakeApp(s.qr, net, { secret: Buffer.alloc(32, 7) });
    // it writes to the box of ITS secret, so copy the letter to the page's box as an attacker could
    await app.hello();
    const pb = (await T.boxes(Buffer.from(new URL(s.qr.replace("monzero-dex-link:1?", "http://x/?")).searchParams.get("p"), "base64url"), Buffer.from(new URL(s.qr.replace("monzero-dex-link:1?", "http://x/?")).searchParams.get("s"), "base64url"))).toPage;
    net.boxes[pb] = (net.boxes[app.boxes.toPage] || []).slice();
    await s.poll();
    eq(s.state, "waiting", "wrong secret: not answered");
  }
  {
    // another origin in the transcript (a page that put another origin in its QR than the app checks): no code
    const net = relay();
    const s = await R.start({ origin: "https://monzero.org", relay: "https://relay1.monzero.org", mail: net.mail }, { noPoll: true });
    const app = await fakeApp(s.qr.replace("o=https%3A%2F%2Fmonzero.org", "o=https%3A%2F%2Fevil.example"), net);
    await app.hello(); await s.poll();
    eq(s.state, "waiting", "other origin: the keys differ, the page ignores the hello");
  }
  {
    // two devices answer the same code: cancelled
    const net = relay();
    const s = await R.start({ origin: "https://monzero.org", relay: "https://relay1.monzero.org", mail: net.mail }, { noPoll: true });
    const a1 = await fakeApp(s.qr, net), a2 = await fakeApp(s.qr, net);
    await a1.hello(); await s.poll(); eq(s.state, "answered", "first device");
    await a1.hello(); await s.poll(); eq(s.state, "answered", "the same hello again is fine");
    await a2.hello(); net.tick(); await s.poll();
    eq(s.state, "conflict", "a second device: cancelled");
  }
  {
    // expiry: a hello after the code's time is ignored and the session expires
    const net = relay(); let now = Date.now();
    const s = await R.start({ origin: "https://monzero.org", relay: "https://relay1.monzero.org", mail: net.mail, now: () => now }, { noPoll: true });
    now += 245 * 1000;
    const app = await fakeApp(s.qr, net);
    await app.hello(); await s.poll(); eq(s.state, "waiting", "late hello ignored");
    s.check(); eq(s.state, "expired", "expired");
  }
  {
    // a connected app that goes silent: lost after 3 minutes; the page pings every 2 minutes
    const net = relay(); let now = Date.now();
    const s = await R.start({ origin: "https://monzero.org", relay: "https://relay1.monzero.org", mail: net.mail, now: () => now }, { noPoll: true });
    const app = await fakeApp(s.qr, net);
    await app.hello(); await s.poll(); await app.post(3, { t: "pair", state: "accepted" }); net.tick(); await s.poll();
    eq(s.state, "connected", "connected");
    now += 125 * 1000; s.check(); await wait();
    ok((await app.read()).some(m => m && m.t === "ping"), "keepalive ping sent");
    now += 60 * 1000; s.check();
    eq(s.state, "lost", "silent app: lost");
  }
  {
    // the app refuses
    const net = relay();
    const s = await R.start({ origin: "https://monzero.org", relay: "https://relay1.monzero.org", mail: net.mail }, { noPoll: true });
    const app = await fakeApp(s.qr, net);
    await app.hello(); await s.poll(); await app.post(3, { t: "pair", state: "refused" }); net.tick(); await s.poll();
    eq(s.state, "refused", "refused in the app");
    // closing a connected session tells the app
    const s2 = await R.start({ origin: "https://monzero.org", relay: "https://relay1.monzero.org", mail: net.mail }, { noPoll: true });
    const app2 = await fakeApp(s2.qr, net);
    await app2.hello(); await s2.poll(); await app2.post(3, { t: "pair", state: "accepted" }); net.tick(); await s2.poll();
    await s2.close(); await wait();
    ok((await app2.read()).some(m => m && m.t === "bye"), "page disconnect: bye sent to the app");
  }

  // ---- 3. the trade panel on a desktop
  {
    const net = relay(); const handlers = {}, docHandlers = {}, store = {}, calls = [];
    const box = { innerHTML: "", addEventListener: (n, f) => { handlers[n] = f; } };
    const ID = "0x" + "ab".repeat(32);
    function fetch(url, init) {
      init = init || {};
      const u = new URL(url, "http://127.0.0.1:8090");
      calls.push(u.pathname + u.search);
      if (u.pathname === "/dex/mail.php") {
        if (u.searchParams.get("what") === "relay") return Promise.resolve({ json: () => Promise.resolve({ relay: "http://127.0.0.1:18790" }) });
        const r = init.method === "POST" ? net.mail("post", JSON.parse(init.body)) : net.mail("get", { to: u.searchParams.get("to"), since: Number(u.searchParams.get("since")) });
        return r.then(x => ({ json: () => Promise.resolve(x) }));
      }
      if (/^3847/.test(u.port)) return Promise.reject(new Error("refused"));
      return Promise.resolve({ ok: false, json: () => Promise.resolve({}) });
    }
    const ctx = {
      console, URL, BigInt, Promise, JSON, Date, Math, Number, String, Object, Array, RegExp, Error, encodeURIComponent, parseInt, Uint8Array, TextEncoder, TextDecoder, btoa,
      crypto: globalThis.crypto, setTimeout, clearTimeout, setInterval: () => 0, clearInterval: () => {}, AbortController, fetch,
      navigator: { userAgent: "Mozilla/5.0 (X11; Linux x86_64) Chrome/158" },
      location: { hostname: "127.0.0.1", host: "127.0.0.1:8090", pathname: "/dex/", search: "?testnet=1", hash: "", href: "http://127.0.0.1:8090/dex/?testnet=1", origin: "http://127.0.0.1:8090" },
      localStorage: { getItem: k => store[k] || null, setItem: (k, v) => { store[k] = v; }, removeItem: k => { delete store[k]; } },
      document: { getElementById: id => id === "trade-panel" ? box : null, title: "DEX", hidden: false, activeElement: null,
        addEventListener: (n, f) => { docHandlers[n] = f; }, createElement: () => ({}), head: { appendChild: () => {} } },
    };
    ctx.window = ctx; ctx.globalThis = ctx;
    vm.createContext(ctx);
    vm.runInContext(QR_SRC, ctx); vm.runInContext(REMOTE_SRC, ctx);
    const captured = [], realStart = ctx.MonzeroDexRemote.start;
    ctx.MonzeroDexRemote.start = (o, f) => realStart(o, Object.assign({ noPoll: true }, f)).then(x => { captured.push(x); return x; });
    vm.runInContext(TRADE_SRC, ctx);
    const click = (act, attrs) => handlers.click({ target: { closest: () => ({ getAttribute: k => k === "data-act" ? act : (attrs || {})[k] }) } });
    docHandlers["monzero-dex-book"]({ detail: { coin: "BNB", base: "XMZ", listings: [{ listing: { id: ID, pair: "BNB/XMZ", chainId: 97, side: "sell-xmz", value: "2000000000000000", xmz: "1000000000000", maker: "0x" + "11".repeat(20), expiresAt: Math.floor(Date.now() / 1000) + 3600 } }] } });
    await wait();
    ok(/Get MetaMask/.test(box.innerHTML), "desktop: MetaMask still offered");
    ok(/data-act="remote"[^>]*>Connect Monzero Wallet \(phone\)/.test(box.innerHTML), "desktop: the phone button");
    click("remote"); await wait(200);
    ok(/<svg class="tp-qr"/.test(box.innerHTML) && /<path d="M/.test(box.innerHTML), "QR shown as SVG");
    ok(/Waiting for the scan/.test(box.innerHTML), "status: waiting for scan");
    ok(calls.some(c => c === "/dex/mail.php?what=relay"), "the relay is asked of the site");
    const sess = captured[0];
    ok(sess && sess.state === "waiting", "the page's session waits");
    const app = await fakeApp(sess.qr, net);
    ok(new URL(sess.qr.replace("monzero-dex-link:1?", "http://x/?")).searchParams.get("o") === "http://127.0.0.1:8090", "QR names the page's own origin");
    await app.hello(); await sess.poll(); await wait();
    ok(new RegExp(app.code.slice(0, 3) + " " + app.code.slice(3)).test(box.innerHTML) && /Check that the Monzero Wallet app shows this code/.test(box.innerHTML), "status: the code to compare");
    await app.post(3, { t: "pair", state: "accepted" }); net.tick(); await sess.poll(); await wait();
    await app.post(3, { t: "status", body: { ok: true, wallet: { state: "ready", balance: "0", unlocked: "0", keysReady: true, keysExist: true },
      markets: { BNB: { coin: "BNB", chainId: 97, configured: true, busy: false, state: "ok", mine: [] } }, trade: { configured: false }, trades: [], account: "", solAccount: "",
      features: ["partial", "usdt-v2", "app-wallets"], ask: {}, appWallets: { XMZ: { name: "xmz1", balance: "40" }, BNB: { name: "bsc1", address: "0x" + "44".repeat(20), balances: { BNB: "0.05" } } } } });
    net.tick(); await sess.poll(); click("side", { "data-side": "buy" }); await wait(50);
    await wait(50);
    ok(/Monzero Wallet app<\/span><strong>connected · on your phone/.test(box.innerHTML), "connected: app mode, on your phone");
    ok(/xmz1 · 40 XMZ/.test(box.innerHTML) && /bsc1 · 0\.05 BNB/.test(box.innerHTML), "connected: the app's balances");
    ok(!/Or post your own/.test(box.innerHTML) && /data-act="take"/.test(box.innerHTML), "connected: take only, as on the phone");
    click("take", { "data-id": ID });
    // take = refresh the pair, wait until idle, then ask: answer each request as the app would
    for (let i = 0; i < 30; i++) {
      await wait(40);
      const got = await app.read();
      for (const m of got.slice(app.answered || 0)) {
        if (m && m.t === "req") await app.post(3, { t: "res", id: m.id, status: 200, body: m.path === "/v1/take" ? { ok: true, confirm: true, ask: "a1", message: "Confirm this swap in the Monzero Wallet app." } : { ok: true } });
      }
      app.answered = got.length; net.tick(); await sess.poll();
      if (/confirm in the Monzero Wallet app/i.test(box.innerHTML)) break;
    }
    const reqs = (await app.read()).filter(m => m && m.t === "req");
    ok(reqs.some(m => m.path === "/v1/take" && m.body.id === ID), "take: asked of the app over the link");
    ok(/confirm in the Monzero Wallet app/i.test(box.innerHTML), "take: confirm in the app");
    ok(!calls.some(c => /^\/v1\//.test(c)), "nothing went to a loopback port");
    click("disconnect"); await wait(80);
    ok((await app.read()).some(m => m && m.t === "bye"), "disconnect: the app is told");
    ok(/Connect Monzero Wallet \(phone\)/.test(box.innerHTML), "disconnect: back to the start");
    ok(!Object.keys(store).length, "the phone link is never stored in the browser");
  }
  console.log("test_dex_qr_link: all " + passed + " checks passed");
  process.exit(0);
})().catch(e => { console.error("FAILED:", e && e.stack || e); process.exit(1); });
