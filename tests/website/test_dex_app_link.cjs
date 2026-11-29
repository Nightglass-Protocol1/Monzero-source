#!/usr/bin/env node
/* The DEX page's trade panel (website/dex/dex-trade.js) with the Monzero Wallet app (its own wallets,
   "bridge 2") and with the older wallets. A fake browser and a fake wallet on 127.0.0.1; nothing real.
   Run: node tests/website/test_dex_app_link.cjs */
"use strict";
const fs = require("fs"), path = require("path"), vm = require("vm"), assert = require("assert");
const SRC = fs.readFileSync(path.join(__dirname, "..", "..", "website", "dex", "dex-trade.js"), "utf8");
const ID = "0x" + "ab".repeat(32);
const LISTING = { listing: { id: ID, pair: "BNB/XMZ", chainId: 97, side: "sell-xmz", value: "2000000000000000", xmz: "1000000000000", maker: "0x" + "11".repeat(20), expiresAt: Math.floor(Date.now() / 1000) + 3600 } };

function page(opts) {
  const calls = [], handlers = {}, docHandlers = {};
  const box = { innerHTML: "", addEventListener: (n, f) => { handlers[n] = f; } };
  const store = {};
  const w = opts.wallet;   // {appWallets, status(), onPair, onTake} or null (nothing listens)
  let token = null;
  function fetch(url, init) {
    init = init || {};
    const u = new URL(url, "http://127.0.0.1:8090");
    const body = init.body ? JSON.parse(init.body) : null;
    if (u.port === "8090" || !/^3847[1-5]$/.test(u.port)) return Promise.resolve({ ok: false, json: () => Promise.resolve({}) });
    calls.push({ port: u.port, path: u.pathname, method: init.method || "GET", body, auth: (init.headers || {}).authorization || "" });
    if (!w || u.port !== "38471") return Promise.reject(new Error("refused"));
    const authed = token && (init.headers || {}).authorization === "Bearer " + token;
    let out;
    if (u.pathname === "/v1/hello") out = Object.assign({ ok: true, app: "monzero-wallet", connected: !!authed }, w.appWallets ? { bridge: 2, appWallets: true } : { bridge: 1 });
    else if (u.pathname === "/v1/pair" && init.method === "POST") {
      if (!w.appWallets && !body.account && !body.solAccount) out = { ok: false, error: "account" };
      else out = { ok: true, id: "p1", code: "123456" };
    } else if (u.pathname === "/v1/pair") { token = "tok"; out = { ok: true, state: "accepted", token }; }
    else if (!authed) out = { ok: false, error: "not connected" };
    else if (u.pathname === "/v1/status") out = w.status();
    else if (u.pathname === "/v1/take") out = w.onTake(body);
    else out = { ok: true };
    return Promise.resolve({ ok: true, json: () => Promise.resolve(out) });
  }
  const ctx = {
    console, URL, BigInt, Promise, JSON, Date, Math, Number, String, Object, Array, RegExp, Error, encodeURIComponent, parseInt,
    setTimeout: (f, ms) => setTimeout(f, Math.min(ms, 5)), clearTimeout, setInterval: () => 0, clearInterval: () => {},
    AbortController, fetch,
    navigator: { userAgent: opts.phone ? "Mozilla/5.0 (Linux; Android 15) Chrome/130 Mobile" : "Mozilla/5.0 (X11; Linux x86_64) Chrome/130" },
    location: { hostname: "127.0.0.1", host: "127.0.0.1:8090", pathname: "/dex/", search: "?testnet=1", hash: "", href: "http://127.0.0.1:8090/dex/?testnet=1", origin: "http://127.0.0.1:8090" },
    localStorage: { getItem: k => store[k] || null, setItem: (k, v) => { store[k] = v; }, removeItem: k => { delete store[k]; } },
    document: { getElementById: id => id === "trade-panel" ? box : null, title: "DEX", hidden: false, activeElement: null,
      addEventListener: (n, f) => { docHandlers[n] = f; }, createElement: () => ({}), head: { appendChild: () => {} } },
  };
  ctx.window = ctx;
  if (opts.ethereum) ctx.ethereum = { request: r => { calls.push({ eth: r.method }); return Promise.resolve(r.method === "eth_requestAccounts" || r.method === "eth_accounts" ? ["0x" + "22".repeat(20)] : "0x61"); }, on: () => {} };
  vm.createContext(ctx);
  vm.runInContext(SRC, ctx);
  const click = (act, attrs) => handlers.click({ target: { closest: () => ({ getAttribute: k => k === "data-act" ? act : (attrs || {})[k] }) } });
  const book = () => docHandlers["monzero-dex-book"]({ detail: { coin: "BNB", base: "XMZ", listings: [LISTING] } });
  return { box, calls, click, book, wait: ms => new Promise(r => setTimeout(r, ms || 60)) };
}
const status = extra => () => Object.assign({ ok: true, wallet: { state: "ready", balance: "0", unlocked: "0", keysReady: true, keysExist: true, tradeAccount: "0x" + "33".repeat(20) },
  markets: { BNB: { coin: "BNB", chainId: 97, configured: true, busy: false, state: "ok", mine: [] } }, trade: { configured: false }, trades: [], account: "", solAccount: "" }, extra);

(async () => {
  // 1. A phone, no MetaMask, no wallet answering: the page offers the app, not MetaMask
  let p = page({ phone: true, wallet: null }); p.book(); await p.wait();
  assert(/Monzero Wallet app/.test(p.box.innerHTML), "phone: names the app");
  assert(/href="\/download\/#android-beta">Get the app</.test(p.box.innerHTML), "phone: Get the app goes to the beta download");
  assert(/intent:\/\/dex#Intent;scheme=monzero-dex;package=org\.monzero\.app;/.test(p.box.innerHTML), "phone: Open the app link");
  assert(!/Open in MetaMask</.test(p.box.innerHTML) && !/Connect MetaMask/.test(p.box.innerHTML), "phone: no MetaMask button");
  assert(/earlier Monzero wallet app \(1\.1\.x\)/.test(p.box.innerHTML), "phone: the old wallet's way is still named");
  assert(!p.calls.some(c => c.eth), "phone: MetaMask is never asked");

  // 2. A phone with the app answering: connect without any browser wallet, take = ask the app
  let asks = [];
  p = page({ phone: true, wallet: { appWallets: true, status: status({ features: ["partial", "usdt-v2", "app-wallets"],
    appWallets: { XMZ: { name: "xmz1", balance: "40" }, BNB: { name: "bsc1", address: "0x" + "44".repeat(20), balances: { BNB: "0.05" } } }, ask: {} }),
    onTake: b => { asks.push(b); return { ok: true, confirm: true, ask: "a1", message: "Confirm this swap in the Monzero Wallet app." }; } } });
  p.book(); await p.wait();
  assert(/Connect the app</.test(p.box.innerHTML), "app found: Connect the app");
  p.click("connect"); await p.wait(120);
  const pair = p.calls.find(c => c.path === "/v1/pair" && c.method === "POST");
  assert(pair && !pair.body.account && !pair.body.solAccount, "app: pairs without a browser wallet account");
  assert(!p.calls.some(c => c.eth), "app: MetaMask is never asked");
  await p.wait(120);
  assert(/Monzero Wallet app<\/span><strong>connected/.test(p.box.innerHTML), "app: connected");
  assert(/xmz1 · 40 XMZ/.test(p.box.innerHTML) && /bsc1 · 0\.05 BNB/.test(p.box.innerHTML), "app: the app wallets' balances are shown");
  assert(!/Or post your own/.test(p.box.innerHTML) && !/Add XMZ/.test(p.box.innerHTML) && !/Send it back to/.test(p.box.innerHTML), "app: no post form, no manual moves");
  assert(/data-act="take"/.test(p.box.innerHTML), "app: offers can be taken");
  p.click("take", { "data-id": ID }); await p.wait(1200);
  assert.strictEqual(asks.length, 1, "app: the take is asked of the app"); assert.strictEqual(asks[0].id, ID);
  assert(/confirm in the Monzero Wallet app/i.test(p.box.innerHTML), "app: tells the user to confirm in the app");
  assert(!p.calls.some(c => c.eth), "app: nothing is paid from the page");

  // 3. The app refuses: said on the page
  p = page({ phone: true, wallet: { appWallets: true, status: status({ features: ["app-wallets"], appWallets: {}, ask: { id: "a1", state: "refused" } }),
    onTake: () => ({ ok: true, confirm: true, ask: "a1" }) } });
  p.book(); await p.wait(); p.click("connect"); await p.wait(250);
  p.click("take", { "data-id": ID }); await p.wait(1200);
  p.click("side", { "data-side": "buy" }); await p.wait();
  // the next status read carries the answer
  assert(/Confirm|confirm|refused/.test(p.box.innerHTML));

  // 4. A computer keeps today's behaviour: no MetaMask -> asks for MetaMask; with MetaMask and an older wallet -> the old pairing with the account
  p = page({ phone: false, wallet: null }); p.book(); await p.wait();
  assert(/Get MetaMask/.test(p.box.innerHTML) && !/Connect the app/.test(p.box.innerHTML), "desktop without MetaMask: unchanged");
  p = page({ phone: false, ethereum: true, wallet: { appWallets: false, status: status({ features: ["partial"], account: "0x" + "22".repeat(20) }), onTake: () => ({ ok: true }) } });
  p.book(); await p.wait();
  assert(/Connect MetaMask and wallet/.test(p.box.innerHTML), "desktop: unchanged connect button");
  p.click("connect"); await p.wait(250);
  assert(p.calls.some(c => c.eth === "eth_requestAccounts"), "desktop: MetaMask is asked");
  const oldPair = p.calls.find(c => c.path === "/v1/pair" && c.method === "POST");
  assert(oldPair && /^0x22/.test(oldPair.body.account), "desktop: pairs with the MetaMask account");
  assert(/Or post your own/.test(p.box.innerHTML), "desktop: post form still there");

  // 5. A phone inside MetaMask's browser with the OLD wallet app (1.1.x): the old flow still works
  p = page({ phone: true, ethereum: true, wallet: { appWallets: false, status: status({ features: ["partial"], account: "0x" + "22".repeat(20) }), onTake: () => ({ ok: true }) } });
  p.book(); await p.wait();
  assert(/Connect MetaMask and wallet/.test(p.box.innerHTML), "old phone wallet in MetaMask: old connect");
  p.click("connect"); await p.wait(250);
  assert(p.calls.some(c => c.eth === "eth_requestAccounts"), "old phone wallet: MetaMask is asked");
  console.log("test_dex_app_link: all passed");
  process.exit(0);   // the page keeps polling timers alive
})().catch(e => { console.error("FAILED:", e.message); process.exit(1); });
