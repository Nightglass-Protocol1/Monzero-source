/* Trading ETH and BNB for XMZ from this page.

   The page is only the screen. The Monzero wallet on this computer is the engine: it holds the
   swap keys, checks every offer itself, and asks its user to approve each trade from the terms
   it holds. This page talks to it over 127.0.0.1 and can read balances and ask to post or take
   an offer; it cannot approve a trade or choose where proceeds go. MetaMask pays the coin into
   the wallet's trade account, and the wallet sends what is left back to the same MetaMask
   account when the trade is over. */
(function () {
  "use strict";
  var box = document.getElementById("trade-panel");
  if (!box) return;

  var LOCAL = /^(localhost|127\.0\.0\.1)$/.test(location.hostname);
  var TEST = LOCAL && /[?&]testnet=1/.test(location.search);   // test networks only from a local copy of the page
  var CHAINS = TEST
    ? { ETH: { id: 11155111, name: "Sepolia test network", control: null, tx: "https://sepolia.etherscan.io/tx/" },
        BNB: { id: 97, name: "BNB Smart Chain test network", control: null, tx: "https://testnet.bscscan.com/tx/" } }
    : { ETH: { id: 1, name: "Ethereum", control: "eth-mainnet", tx: "https://etherscan.io/tx/" },
        BNB: { id: 56, name: "BNB Smart Chain", control: "bnb-mainnet", tx: "https://bscscan.com/tx/",
               add: { chainId: "0x38", chainName: "BNB Smart Chain", nativeCurrency: { name: "BNB", symbol: "BNB", decimals: 18 },
                      rpcUrls: ["https://bsc-dataseed.binance.org"], blockExplorerUrls: ["https://bscscan.com"] } } };
  // SOL: Solana mainnet opens with its signed control document, like ETH and BNB. On a local copy
  // of the page: devnet, or with ?sol=local a local test validator.
  if (!TEST) CHAINS.SOL = { id: 501000101, name: "Solana", control: "sol-mainnet", sol: true, rpc: "https://solana-rpc.publicnode.com", tx: "https://solscan.io/tx/" };
  else CHAINS.SOL = /[?&]sol=local/.test(location.search)
    ? { id: 501000103, name: "Solana (local test)", control: null, sol: true, rpc: "http://127.0.0.1:18899", tx: "https://solscan.io/tx/" }
    : { id: 501000102, name: "Solana Devnet (test network)", control: null, sol: true, rpc: "https://api.devnet.solana.com", tx: "https://solscan.io/tx/", txEnd: "?cluster=devnet" };
  // USDT on BNB Smart Chain (BEP-20 BSC-USD): its own market and limits, traded on chain 56 (`net`)
  // `sponsored`: a relay may pay this market's network fees (USDT on BNB Smart Chain and on Solana only);
  // `gas`: the chain's coin that pays a token market's fees; `sym`, `label`: the token's name in messages
  if (!TEST) CHAINS["USDT-BSC"] = { id: 100000056, net: 56, name: "BNB Smart Chain (USDT)", control: "bnb-usdt-v2-mainnet", tx: "https://bscscan.com/tx/",
                                   evmToken: { address: "0x55d398326f99059fF775485246999027B3197955", decimals: 18 }, add: CHAINS.BNB.add,
                                   gas: "BNB", sym: "USDT", label: "USDT (BNB Chain)", sponsored: true };
  // USDT on Solana (SPL): its own market and limits; the wallet's Solana trade account holds it.
  // On a local copy, ?usdt=<mint> with ?sol=local trades a test mint on the local validator.
  if (!TEST) CHAINS.USDT = { id: 501000201, name: "Solana (USDT)", control: "sol-usdt-v2-mainnet", sol: true, rpc: "https://solana-rpc.publicnode.com", tx: "https://solscan.io/tx/",
                             token: { mint: "Es9vMFrzaCERmJfrF4H2FYD4KCoNkY11McCe8BenwNYB", decimals: 6 }, sym: "USDT", label: "USDT (Solana)", sponsored: true };
  else (function () { var m = /[?&]usdt=([1-9A-HJ-NP-Za-km-z]{32,44})/.exec(location.search);
    if (m && /[?&]sol=local/.test(location.search)) CHAINS.USDT = { id: 501000203, name: "Solana USDT (local test)", control: null, sol: true, rpc: "http://127.0.0.1:18899", tx: "https://solscan.io/tx/", token: { mint: m[1], decimals: 6 }, sym: "USDT", label: "USDT (Solana)", sponsored: true }; })();
  // Prepared markets (website/dex/markets.json): no swap contract is pinned and no signed control
  // document exists for them yet, so loadLimits finds no /dex/control/<name>.json and checks() refuses
  // every offer and take ("not open right now"). dex.js lists none of them until MZ_DEX_PREPARED
  // switches it on, so the market view never picks one. Relays sponsor no fees for any of them.
  if (!TEST) (function () {
    var BASE = { chainId: "0x2105", chainName: "Base", nativeCurrency: { name: "Ether", symbol: "ETH", decimals: 18 },
                 rpcUrls: ["https://mainnet.base.org"], blockExplorerUrls: ["https://basescan.org"] };
    var ARB = { chainId: "0xa4b1", chainName: "Arbitrum One", nativeCurrency: { name: "Ether", symbol: "ETH", decimals: 18 },
                rpcUrls: ["https://arb1.arbitrum.io/rpc"], blockExplorerUrls: ["https://arbiscan.io"] };
    var POLY = { chainId: "0x89", chainName: "Polygon", nativeCurrency: { name: "POL", symbol: "POL", decimals: 18 },
                 rpcUrls: ["https://polygon-rpc.com"], blockExplorerUrls: ["https://polygonscan.com"] };
    function evm(id, net, name, control, tx, add, gas, label, token) {
      var c = { id: id, net: net, name: name, control: control, tx: tx, add: add, gas: gas, label: label };
      if (token) { c.evmToken = { address: token[0], decimals: token[1] }; c.sym = label.split(" ")[0]; }
      return c;
    }
    CHAINS["USDC-BSC"] = evm(200000056, 56, "BNB Smart Chain (USDC)", "bnb-usdc-mainnet", "https://bscscan.com/tx/", CHAINS.BNB.add, "BNB", "USDC (BNB Chain)",
                             ["0x8AC76a51cc950d9822D68b83fE1Ad97B32Cd580d", 18]);
    CHAINS["ETH-BASE"] = evm(8453, 8453, "Base", "base-mainnet", "https://basescan.org/tx/", BASE, "ETH", "ETH (Base)");
    CHAINS["USDC-BASE"] = evm(200008453, 8453, "Base (USDC)", "base-usdc-mainnet", "https://basescan.org/tx/", BASE, "ETH", "USDC (Base)",
                              ["0x833589fCD6eDb6E08f4c7C32D4f71b54bdA02913", 6]);
    CHAINS["ETH-ARB"] = evm(42161, 42161, "Arbitrum One", "arb-mainnet", "https://arbiscan.io/tx/", ARB, "ETH", "ETH (Arbitrum)");
    CHAINS["USDT-ARB"] = evm(100042161, 42161, "Arbitrum One (USDT)", "arb-usdt-mainnet", "https://arbiscan.io/tx/", ARB, "ETH", "USDT (Arbitrum)",
                             ["0xFd086bC7CD5C481DCC9C85ebE478A1C0b69FCbb9", 6]);
    CHAINS["USDC-ARB"] = evm(200042161, 42161, "Arbitrum One (USDC)", "arb-usdc-mainnet", "https://arbiscan.io/tx/", ARB, "ETH", "USDC (Arbitrum)",
                             ["0xaf88d065e77c8cC2239327C5EDb3A432268e5831", 6]);
    CHAINS.POL = evm(137, 137, "Polygon", "pol-mainnet", "https://polygonscan.com/tx/", POLY, "POL", "POL (Polygon)");
    CHAINS["USDT-POL"] = evm(100000137, 137, "Polygon (USDT)", "pol-usdt-mainnet", "https://polygonscan.com/tx/", POLY, "POL", "USDT (Polygon)",
                             ["0xc2132D05D31c914a87C6611C10748AEb04B58e8F", 6]);
    CHAINS["USDC-POL"] = evm(200000137, 137, "Polygon (USDC)", "pol-usdc-mainnet", "https://polygonscan.com/tx/", POLY, "POL", "USDC (Polygon)",
                             ["0x3c499c542cEF5E3811e1192ce70d8cC03d5c3359", 6]);
    CHAINS["USDC-SOL"] = { id: 501000301, name: "Solana (USDC)", control: "sol-usdc-mainnet", sol: true, rpc: "https://solana-rpc.publicnode.com", tx: "https://solscan.io/tx/",
                           token: { mint: "EPjFWdd5AufqSSqeM2qN1xzybapC8G4wEGGkZwyTDt1v", decimals: 6 }, sym: "USDC", label: "USDC (Solana)" };
  })();
  // On an Android phone the wallet is the Monzero app on the same phone: its DEX link answers on
  // the same loopback ports, and it asks the user through notifications (connect, password, approve)
  var PHONE = /Android/i.test(navigator.userAgent || "");
  function dev(computer, phone) { return PHONE ? phone : computer; }
  var LOOK = dev("Look at your Monzero wallet", "Tap the Monzero notification on this phone");
  var PORTS = [38471, 38472, 38473, 38474, 38475];
  // Two wallets on one computer: ?wallet=38472 picks one (the wallet's port is one of the five)
  // Each picked wallet keeps its own saved connection, so two tabs can be linked to two wallets
  var STORE = "monzero-dex-link";
  (function () { var m = /[?&]wallet=(3847[1-5])(&|$)/.exec(location.search); if (m) { PORTS = [Number(m[1])]; STORE += "-" + m[1]; } })();
  var OWNER_GAS = 1500000n, CLAIMER_GAS = 500000n;   // what the wallet's engine wants in reserve, in gas units

  var st = { base: "XMZ",
    coin: "ETH", listings: [], side: "buy", link: null, account: "", status: null, wallets: null,
    pairing: null, note: "", error: "", busy: "", paying: "", told: "", stageKey: "", stageSince: 0, limits: {}, timer: null, form: { xmz: "", price: "", min: "", life: "6", days: "" }, parts: {}, dismissed: ""
  };
  try { st.link = JSON.parse(localStorage.getItem(STORE) || "null"); } catch (e) { st.link = null; }
  if (st.link && PORTS.indexOf(st.link.port) < 0) st.link = null;   // saved for another wallet

  // ---- small helpers
  function esc(s) { return String(s == null ? "" : s).replace(/[&<>"']/g, function (c) { return "&#" + c.charCodeAt(0) + ";"; }); }
  function toUnits(text, places) {
    var m = /^([0-9]{1,30})(?:\.([0-9]{1,30}))?$/.exec(String(text).trim());
    if (!m || (m[2] || "").length > places) return null;
    return BigInt(m[1] + (m[2] || "").padEnd(places, "0"));
  }
  function fromUnits(v, places, show) {
    var s = v.toString().padStart(places + 1, "0");
    var whole = s.slice(0, s.length - places), part = s.slice(s.length - places);
    if (show != null) part = part.slice(0, show);
    part = part.replace(/0+$/, "");
    return part ? whole + "." + part : whole;
  }
  function short(a) { return a ? a.slice(0, 6) + "…" + a.slice(-4) : ""; }
  function chain() { return CHAINS[st.coin]; }
  // What differs on Solana: the coin has 9 decimals (lamports), the user's own wallet is a Solana
  // wallet such as Phantom, and the coin is paid in to the wallet's Solana trade account
  function sol() { var c = chain(); return !!(c && c.sol); }
  function tok() { var c = chain(); return !!(c && c.token); }
  function evmTok() { var c = chain(); return !!(c && c.evmToken); }
  function dec() { return tok() ? chain().token.decimals : evmTok() ? chain().evmToken.decimals : sol() ? 9 : 18; }
  // The token's symbol (USDT, USDC) and its name with its chain, for messages
  function sym() { var c = chain(); return (c && c.sym) || st.coin; }
  function label() { var c = chain(); return (c && c.label) || st.coin; }
  // The new Android app (Monzero Wallet, org.monzero.app, 0.1.0-beta3 or later) trades from its OWN
  // wallets: its hello says appWallets. The page then connects no MetaMask or Phantom, pays nothing in
  // itself, and every swap it asks for is confirmed in the app. Older wallets (desktop, Android
  // 1.1.x) answer without it and work as before.
  function appMode() { return !!(st.link ? st.link.app : st.appFound); }
  function own() { return appMode() ? "your wallet in the app" : sol() ? "Phantom" : "MetaMask"; }
  function ownAccount() { return st.link ? (st.link.app ? "app" : (sol() ? st.link.solAccount : st.link.account) || "") : ""; }
  // Opens the app when it is installed, else the download page (Chrome on Android follows the fallback)
  var APP_LINK = "intent://dex#Intent;scheme=monzero-dex;package=org.monzero.app;S.browser_fallback_url=" + encodeURIComponent("https://monzero.org/download/#android-beta") + ";end";
  var APP_GET = "/download/#android-beta";
  function payIn() { var w = st.status.wallet; return sol() ? w.solTradeAccount : w.tradeAccount; }
  function txLink(id) { var c = chain(); return c.tx + esc(id) + (c.txEnd || ""); }
  function hex(v) { return "0x" + v.toString(16); }
  function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
  function saveLink() { if (st.link && st.link.remote) return; try { if (st.link) localStorage.setItem(STORE, JSON.stringify(st.link)); else localStorage.removeItem(STORE); } catch (e) {} }

  // ---- the wallet on this computer
  // In a phone wallet's own browser (MetaMask, Phantom) the app may allow plain http to the name
  // "localhost" only, so a phone tries both names for the loopback address and keeps what worked
  var HOSTS = PHONE ? ["127.0.0.1", "localhost"] : ["127.0.0.1"], hostAt = 0;
  function wallet(port, path, method, body, token) {
    var headers = {};
    if (body) headers["content-type"] = "application/json";
    if (token) headers.authorization = "Bearer " + token;
    function go(n) {
      var i = (hostAt + n) % HOSTS.length, ctl = new AbortController(), t = setTimeout(function () { ctl.abort(); }, 8000);
      return fetch("http://" + HOSTS[i] + ":" + port + path, { method: method || "GET", headers: headers, body: body ? JSON.stringify(body) : undefined, cache: "no-store", signal: ctl.signal })
        .then(function (r) { hostAt = i; return r.json(); },
          function (e) { if (n + 1 < HOSTS.length && !ctl.signal.aborted) return go(n + 1); throw e; })
        .finally(function () { clearTimeout(t); });
    }
    return go(0);
  }
  function api(path, body) {
    if (st.link && st.link.remote) return st.remote ? st.remote.call(path, body) : Promise.resolve({ ok: false, error: "not connected" });
    return wallet(st.link.port, path, body ? "POST" : "GET", body, st.link.token);
  }

  // ---- the Monzero Wallet app on the user's PHONE, from a computer (dex-link-remote.js)
  // The page shows a QR code; the app scans it and answers over the relays' sealed mail (through this
  // site's /dex/mail.php). Once the user accepts in the app (same code on both, PIN), the page works as
  // in the phone's own browser: balances, offers, and every swap asked here is confirmed in the app.
  var REMOTE = !PHONE && !!window.MonzeroDexRemote;
  function mailVia(relay) {
    return function (op, p) {
      var url = "/dex/mail.php?relay=" + encodeURIComponent(relay);
      return (op === "get" ? fetch(url + "&to=" + p.to + "&since=" + p.since, { cache: "no-store" })
        : fetch(url, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(p), cache: "no-store" }))
        .then(function (r) { return r.json(); });
    };
  }
  function remoteStart() {
    if (st.busy) return;
    if (st.remote) { st.remote.close(); st.remote = null; }
    st.error = ""; st.note = ""; st.busy = "remote"; render();
    window.MonzeroDexRemote.supported().then(function (ok) {
      if (!ok) throw new Error("This browser cannot make the secure link to your phone. Update it (Chrome or Edge 133 or later, Firefox 130, Safari 17) and try again.");
      return fetch("/dex/mail.php?what=relay", { cache: "no-store" }).then(function (r) { return r.json(); });
    }).then(function (r) {
      if (!r || !r.relay) throw new Error("No DEX relay is answering right now. Try again in a minute.");
      return window.MonzeroDexRemote.start({ origin: location.origin, relay: r.relay, mail: mailVia(r.relay) });
    }).then(function (s) {
      st.remote = s; st.busy = "";
      s.on(remoteChanged); render();
    }).catch(function (e) { st.remote = null; fail(e); });
  }
  var REMOTE_ENDS = { expired: "The code expired before the app answered. Show a new one to try again.", refused: "The connection was refused in the app.",
    conflict: "Two devices answered that code, so it was cancelled for safety. Show a new one and scan it only with your own phone.",
    lost: "The Monzero Wallet app on your phone stopped answering. Connect again when it is open.", ended: "The Monzero Wallet app ended the link." };
  function remoteChanged(s) {
    if (s !== st.remote) return;
    if (s.state === "connected") {
      if (!(st.link && st.link.remote)) { st.link = { remote: true, app: true, account: "", solAccount: "" }; st.status = null; st.note = ""; st.error = ""; refresh(); }
      // The app pushes its status when it changes: shown at once (the 4-second tick reads the same copy)
      else if (s.status && s.status !== st.status && !document.hidden) { st.status = s.status; askedAnswer(s.status); render(); }
      return;
    }
    if (s.state === "waiting" || s.state === "answered") { render(); return; }
    st.remote = null;
    if (st.link && st.link.remote) { st.link = null; st.status = null; }
    st.error = s.state === "ended" && !s.error ? "" : (s.error && s.state !== "expired" ? s.error : REMOTE_ENDS[s.state] || "");
    render();
  }
  function remoteCancel() { var s = st.remote; st.remote = null; if (s) s.close(); render(); }
  function qrSvg(text) {
    var q = window.qrcode(0, "M");
    q.addData(text, "Byte"); q.make();
    var n = q.getModuleCount(), d = "";
    for (var r = 0; r < n; r++) for (var c = 0; c < n; c++) if (q.isDark(r, c)) d += "M" + (c + 4) + " " + (r + 4) + "h1v1h-1z";
    return '<svg class="tp-qr" viewBox="0 0 ' + (n + 8) + " " + (n + 8) + '" role="img" aria-label="Code to scan with the Monzero Wallet app" shape-rendering="crispEdges">' +
      '<rect width="' + (n + 8) + '" height="' + (n + 8) + '" fill="#fff"/><path d="' + d + '" fill="#000"/></svg>';
  }
  function remoteHTML() {
    var s = st.remote;
    if (s.state === "answered")
      return '<p class="pro-order-lede">Your phone answered. Check that the Monzero Wallet app shows this code, then press <strong>Connect</strong> there and enter your PIN:</p>' +
        '<p class="tp-code" id="tp-remote-code">' + esc(s.code.slice(0, 3) + " " + s.code.slice(3)) + "</p>" +
        '<p class="tp-note">If the app shows another code, press Refuse there: someone else may have scanned this one.</p>' +
        '<div class="swap-reveal-cta"><button class="button secondary" type="button" data-act="remote-cancel">Cancel</button></div>';
    if (!s.svg) s.svg = window.qrcode ? qrSvg(s.qr) : "";
    var left = Math.max(0, Math.round(s.expires - Date.now() / 1000));
    return '<p class="pro-order-lede">Scan this code with the <strong>Monzero Wallet app</strong> on your phone: open the app, tap <strong>Swap</strong>, then <strong>Connect a computer</strong>.</p>' +
      '<div class="tp-qr-box">' + s.svg + "</div>" +
      '<p class="tp-note" id="tp-remote-state">Waiting for the scan… The code works once' + (left ? " and expires in " + left + " s" : "") +
      '. The phone and this page then talk end-to-end encrypted through a DEX relay; the page never holds your keys, and each swap is confirmed in the app with your PIN.</p>' +
      '<div class="swap-reveal-cta"><button class="button secondary" type="button" data-act="remote-cancel">Cancel</button></div>';
  }
  function remoteOffer() {
    return REMOTE ? '<p class="tp-note">Or use the <strong>Monzero Wallet app</strong> on your phone: it pays from its own wallets and you confirm each swap there.</p>' +
      '<div class="swap-reveal-cta"><button class="button ' + (window.ethereum || solProvider() ? "secondary" : "primary") + '" type="button" data-act="remote"' + (st.busy ? " disabled" : "") + ">Connect Monzero Wallet (phone)</button></div>" : "";
  }
  function findWallets() {
    return Promise.all(PORTS.map(function (p) {
      return wallet(p, "/v1/hello", "GET", null, st.link && st.link.port === p ? st.link.token : null)
        .then(function (r) { return r && r.app === "monzero-wallet" ? { port: p, connected: !!r.connected, app: !!r.appWallets } : null; })
        .catch(function () { return null; });
    })).then(function (all) {
      all = all.filter(Boolean);
      // The app with its own wallets first: on a phone it is the one to use
      all.sort(function (a, b) { return (b.app ? 1 : 0) - (a.app ? 1 : 0); });
      st.appFound = all.length > 0 && all[0].app;
      return all;
    });
  }

  // ---- a Solana wallet in the browser (Phantom) and the cluster
  var B58 = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
  function b58encode(bytes) {
    var n = 0n, out = "", i;
    for (i = 0; i < bytes.length; i++) n = n * 256n + BigInt(bytes[i]);
    while (n > 0n) { out = B58[Number(n % 58n)] + out; n /= 58n; }
    for (i = 0; i < bytes.length && bytes[i] === 0; i++) out = "1" + out;
    return out;
  }
  function b58decode(text) {
    var n = 0n, i, out = [];
    for (i = 0; i < text.length; i++) { var d = B58.indexOf(text[i]); if (d < 0) throw new Error("Not a Solana address."); n = n * 58n + BigInt(d); }
    while (n > 0n) { out.unshift(Number(n % 256n)); n /= 256n; }
    for (i = 0; i < text.length && text[i] === "1"; i++) out.unshift(0);
    return out;
  }
  function solProvider() { return (window.phantom && window.phantom.solana) || (window.solana && window.solana.isPhantom ? window.solana : null) || window.solana || null; }
  function solRpc(method, params) {
    return fetch(chain().rpc, { method: "POST", headers: { "content-type": "application/json" }, cache: "no-store",
      body: JSON.stringify({ jsonrpc: "2.0", id: 1, method: method, params: params || [] }) })
      .then(function (r) { return r.json(); })
      .then(function (r) { if (r.error) throw new Error("Solana: " + (r.error.message || "request failed")); return r.result; });
  }
  function solBalance(account) { return solRpc("getBalance", [account, { commitment: "confirmed" }]).then(function (r) { return BigInt(r.value); }); }
  // Base units of the market's token (USDT) an account holds in its associated token account,
  // read from that account itself: public nodes refuse the "indexed" lookups by owner
  // (getTokenAccountsByOwner, getTokenAccountBalance). Layout: mint 32 | owner 32 | amount u64 LE.
  function tokenBalance(account) {
    return loadWeb3().then(function () {
      var web3 = window.solanaWeb3, mint = new web3.PublicKey(chain().token.mint);
      var TOKEN = new web3.PublicKey("TokenkegQfeZyiNwAJbNbGKPFXCWuBvf9Ss623VQ5DA"), ATA = new web3.PublicKey("ATokenGPvbdGVxr1b2hvZbsiqW5xWH25efTNsLJA8knL");
      var ata = web3.PublicKey.findProgramAddressSync([new web3.PublicKey(account).toBuffer(), TOKEN.toBuffer(), mint.toBuffer()], ATA)[0];
      return solRpc("getAccountInfo", [ata.toBase58(), { encoding: "base64", commitment: "confirmed" }]);
    }).then(function (r) {
      if (!r || !r.value) return 0n;                        // no token account yet: it holds nothing
      var bin = atob(r.value.data[0]), n = 0n;
      if (r.value.owner !== "TokenkegQfeZyiNwAJbNbGKPFXCWuBvf9Ss623VQ5DA" || bin.length < 72) throw new Error("Solana: unexpected token account.");
      for (var i = 71; i >= 64; i--) n = (n << 8n) | BigInt(bin.charCodeAt(i));
      return n;
    });
  }
  // The Solana library the site already hosts (same origin), loaded only when SOL is traded
  function loadWeb3() {
    if (window.solanaWeb3) return Promise.resolve();
    return new Promise(function (ok, no) {
      var el = document.createElement("script");
      el.src = "/app/solana-web3.iife.min.js";
      el.onload = function () { window.solanaWeb3 ? ok() : no(new Error("The Solana library did not load.")); };
      el.onerror = function () { no(new Error("The Solana library did not load.")); };
      document.head.appendChild(el);
    });
  }
  // A plain transfer from the user's Solana wallet, which signs and sends it. Built with the
  // standard library: a message laid out by hand was refused by Phantom ("Reached end of buffer").
  function solSend(to, lamports) {
    var from = st.link.solAccount, p = solProvider();
    return loadWeb3().then(function () { return p.connect(); }).then(function (r) {
      var now = r && r.publicKey ? r.publicKey.toString() : "";
      if (now && now !== from) throw new Error("Phantom is on another account than the one you connected (" + short(from) + "). Switch back, or disconnect and connect again.");
      return solRpc("getLatestBlockhash", [{ commitment: "confirmed" }]);
    }).then(function (b) {
      var web3 = window.solanaWeb3, payer = new web3.PublicKey(from);
      var tx = new web3.Transaction().add(web3.SystemProgram.transfer({ fromPubkey: payer, toPubkey: new web3.PublicKey(to), lamports: lamports }));
      tx.feePayer = payer; tx.recentBlockhash = b.value.blockhash;
      if (typeof p.signAndSendTransaction === "function") return p.signAndSendTransaction(tx);
      return p.request({ method: "signAndSendTransaction", params: { message: b58encode(tx.serializeMessage()) } });
    }).then(function (r) {
      var id = r && (r.signature || r);
      if (typeof id !== "string" || !id) throw new Error("Phantom did not return the payment's id.");
      return id;
    });
  }
  // USDT from the user's own token account to the trade account's (opened first if it has none,
  // paid by the user: about 0.002 SOL once), signed and sent by Phantom
  function tokenSend(to, units) {
    var from = st.link.solAccount, p = solProvider(), t = chain().token;
    return loadWeb3().then(function () { return p.connect(); }).then(function (r) {
      var now = r && r.publicKey ? r.publicKey.toString() : "";
      if (now && now !== from) throw new Error("Phantom is on another account than the one you connected (" + short(from) + "). Switch back, or disconnect and connect again.");
      return solRpc("getLatestBlockhash", [{ commitment: "confirmed" }]);
    }).then(function (b) {
      var web3 = window.solanaWeb3, payer = new web3.PublicKey(from), dest = new web3.PublicKey(to), mint = new web3.PublicKey(t.mint);
      var TOKEN = new web3.PublicKey("TokenkegQfeZyiNwAJbNbGKPFXCWuBvf9Ss623VQ5DA"), ATA = new web3.PublicKey("ATokenGPvbdGVxr1b2hvZbsiqW5xWH25efTNsLJA8knL");
      var ata = function (owner) { return web3.PublicKey.findProgramAddressSync([owner.toBuffer(), TOKEN.toBuffer(), mint.toBuffer()], ATA)[0]; };
      var src = ata(payer), dst = ata(dest);
      var open = new web3.TransactionInstruction({ programId: ATA, data: Uint8Array.from([1]), keys: [
        { pubkey: payer, isSigner: true, isWritable: true }, { pubkey: dst, isSigner: false, isWritable: true },
        { pubkey: dest, isSigner: false, isWritable: false }, { pubkey: mint, isSigner: false, isWritable: false },
        { pubkey: web3.SystemProgram.programId, isSigner: false, isWritable: false }, { pubkey: TOKEN, isSigner: false, isWritable: false }] });
      var data = new Uint8Array(10); data[0] = 12;   // TransferChecked: amount (u64, little-endian), decimals
      var v = BigInt(units); for (var i = 0; i < 8; i++) { data[1 + i] = Number(v & 255n); v >>= 8n; }
      data[9] = t.decimals;
      var move = new web3.TransactionInstruction({ programId: TOKEN, data: data, keys: [
        { pubkey: src, isSigner: false, isWritable: true }, { pubkey: mint, isSigner: false, isWritable: false },
        { pubkey: dst, isSigner: false, isWritable: true }, { pubkey: payer, isSigner: true, isWritable: false }] });
      var tx = new web3.Transaction().add(open).add(move);
      tx.feePayer = payer; tx.recentBlockhash = b.value.blockhash;
      if (typeof p.signAndSendTransaction === "function") return p.signAndSendTransaction(tx);
      return p.request({ method: "signAndSendTransaction", params: { message: b58encode(tx.serializeMessage()) } });
    }).then(function (r) {
      var id = r && (r.signature || r);
      if (typeof id !== "string" || !id) throw new Error("Phantom did not return the payment's id.");
      return id;
    });
  }
  function solConfirmed(signature) {
    var tries = 0;
    function once() {
      return solRpc("getSignatureStatuses", [[signature], { searchTransactionHistory: true }]).then(function (r) {
        var s = r && r.value && r.value[0];
        if (s && s.err) throw new Error("The payment failed on chain.");
        if (s && (s.confirmationStatus === "confirmed" || s.confirmationStatus === "finalized")) return s;
        // Phantom sends on the network it is set to, which the page cannot see. A payment that never
        // shows up here was most likely sent on another one, where it is not valid and moves nothing.
        if (++tries > 20) throw new Error("This payment has not appeared on " + chain().name + ". Check that Phantom is set to the same network" +
          (chain().id === 501000101 ? "" : " (Settings, Developer Settings, Testnet Mode)") + ", then try again. A payment sent on another network is not valid there and moves nothing.");
        return sleep(2000).then(once);
      });
    }
    return once();
  }
  // One payment into the wallet's trade account, from the user's own wallet of this chain
  // (`token`: in the market's token, USDT; else in the chain's coin)
  function pay(to, amount, token) {
    if (sol()) return (token ? tokenSend(to, amount) : solSend(to, amount)).then(function (sig) { st.paying = sig; return sig; }).then(function (sig) {
      say("Payment sent from Phantom. Waiting for the network to confirm it (a few seconds)…");
      return solConfirmed(sig);
    }).then(function (r) { st.paying = ""; return r; }, function (e) { st.paying = ""; throw e; });
    return onChain().then(function () { return eth("eth_sendTransaction", [{ from: st.link.account, to: to, value: hex(amount) }]); }).then(function (tx) {
      st.paying = tx;
      say("Payment sent from MetaMask. Waiting for the network to confirm it (usually under a minute)…");
      return receipt(tx).then(function (r) { st.paying = ""; return r; }, function (e) { st.paying = ""; throw e; });
    });
  }

  // ---- MetaMask
  function eth(method, params) { return window.ethereum.request({ method: method, params: params || [] }); }
  function onChain() {
    var want = hex(BigInt(chain().net || chain().id));
    return eth("eth_chainId").then(function (now) {
      if (BigInt(now) === BigInt(want)) return true;
      return eth("wallet_switchEthereumChain", [{ chainId: want }]).catch(function (e) {
        // MetaMask does not know the network yet: offer to add it (BNB Smart Chain is not built in)
        if (!e || e.code !== 4902 || !chain().add) throw e;
        return eth("wallet_addEthereumChain", [chain().add]);
      }).then(function () { return true; });
    });
  }
  function receipt(tx) {
    var tries = 0;
    function once() {
      return eth("eth_getTransactionReceipt", [tx]).then(function (r) {
        if (r && r.blockNumber) { if (BigInt(r.status || "0x1") !== 1n) throw new Error("The payment failed on chain."); return r; }
        if (++tries > 120) throw new Error("The payment is taking long to confirm. Wait for it in MetaMask, then try again: nothing is sent twice.");
        return sleep(3000).then(once);
      });
    }
    return once();
  }
  // Pay into the wallet's trade account whatever it still lacks for this trade (in the chain's coin)
  function fund(need) {
    var acct = payIn();
    if (!acct) return Promise.reject(new Error("The wallet has not shown its " + st.coin + " trade account yet. Wait a moment and try again."));
    var held = sol() ? solBalance(acct) : onChain().then(function () { return eth("eth_getBalance", [acct, "latest"]); }).then(function (h) { return BigInt(h); });
    var coin = tok() ? "SOL" : evmTok() ? chain().gas || "BNB" : st.coin, places = tok() ? 9 : evmTok() ? 18 : dec();
    return held.then(function (have) {
      var missing = need - have;
      if (missing <= 0n) return null;
      say(own() + " will ask you to send " + fromUnits(missing, places, 8) + " " + coin + (tok() || evmTok() ? " (network fees)" : "") + " to your trade account in the Monzero wallet.");
      return pay(acct, missing);
    });
  }
  // The same for the market's token (USDT)
  function fundToken(need) {
    var acct = payIn();
    if (!acct) return Promise.reject(new Error("The wallet has not shown its Solana trade account yet. Wait a moment and try again."));
    return tokenBalance(acct).then(function (have) {
      var missing = need - have;
      if (missing <= 0n) return null;
      say(own() + " will ask you to send " + fromUnits(missing, dec(), 6) + " " + sym() + " to your trade account in the Monzero wallet.");
      return pay(acct, missing, true);
    });
  }
  // What a trade needs in the trade account: the coin (for a buyer) and the network fees; for a
  // USDT trade the USDT and the fees (in SOL) are two payments
  // The same for USDT on BNB Smart Chain: a BEP-20 transfer from MetaMask
  function fundEvmToken(need) {
    var acct = payIn(), t = chain().evmToken;
    if (!acct) return Promise.reject(new Error("The wallet has not shown its trade account yet. Wait a moment and try again."));
    var pad = function (h) { return h.replace(/^0x/, "").toLowerCase().padStart(64, "0"); };
    return onChain().then(function () { return eth("eth_call", [{ to: t.address, data: "0x70a08231" + pad(acct) }, "latest"]); }).then(function (h) {
      var missing = need - BigInt(h);
      if (missing <= 0n) return null;
      say("MetaMask will ask you to send " + fromUnits(missing, t.decimals, 6) + " " + label() + " to your trade account in the Monzero wallet.");
      return eth("eth_sendTransaction", [{ from: st.link.account, to: t.address, data: "0xa9059cbb" + pad(acct) + pad(missing.toString(16)) }]).then(function (tx) {
        st.paying = tx;
        say("Payment sent from MetaMask. Waiting for the network to confirm it (usually seconds)…");
        return receipt(tx).then(function (r) { st.paying = ""; return r; }, function (e) { st.paying = ""; throw e; });
      });
    });
  }
  // USDT: the relays pay the network fees and are paid in USDT (Solana: both sides; BNB Smart Chain:
  // the seller's claim). A Solana USDT buyer pays in the trade's USDT plus up to SOL_FEE_USDT for the
  // relay's fee (what is not used stays in the trade account and goes back afterwards).
  var SOL_FEE_USDT = 600000n;
  // Whether a relay pays these fees now (an unfunded relay does not): asked once per page
  function sponsored() {
    if (st.sponsor === undefined) st.sponsor = fetch("/dex/relay.php?what=sponsor", { cache: "no-store" })
      .then(function (r) { return r.ok ? r.json() : {}; }).catch(function () { return {}; });
    // Only the markets marked `sponsored` (USDT on BNB Smart Chain and on Solana): no relay pays for USDC or the other chains
    var c = chain();
    if (!c || !c.sponsored) return Promise.resolve(false);
    return st.sponsor.then(function (i) { return tok() ? !!(i && i.solLockFee && i.solClaimFee) : evmTok() ? !!(i && i.bscClaimFee) : false; });
  }
  function fundFor(owner, value) {
    return sponsored().then(function (paid) {
      if (paid && tok()) return owner ? fundToken(value + SOL_FEE_USDT) : null;
      if (paid && evmTok() && !owner) return null;
      // No relay pays: the trade account needs the coin for the fees, as for the other pairs
      return reserve(owner).then(function (gas) {
        if (evmTok()) return fund(gas).then(function () { return owner ? fundEvmToken(value) : null; });
        if (tok()) return fund(gas).then(function () { return owner ? fundToken(value) : null; });
        return fund(owner ? value + gas : gas);
      });
    });
  }
  function reserve(owner) {
    // Solana: fixed fees. The buyer's reserve covers the swap account's rent (returned when the
    // swap closes), fees and the minimum an account must keep; the seller's keeps its account
    // open while it pays for its claim. The same figures as the wallet's engine.
    // A USDT trade also opens token accounts (a vault for the buyer, a USDT account for the seller)
    if (tok()) return Promise.resolve(owner ? 13000000n : 5600000n);
    if (sol()) return Promise.resolve(owner ? 4500000n : 1500000n);
    // On the trade's own network: the fee there is what counts
    // Price plus tip, doubled: the wallet pays a tip on top of the base fee, and a reserve that is too
    // small stops the trade until it is topped up. What is not spent goes back after the trade.
    return onChain().then(function () { return eth("eth_gasPrice"); }).then(function (gp) {
      return eth("eth_maxPriorityFeePerGas").catch(function () { return "0x0"; }).then(function (tip) {
        return (owner ? OWNER_GAS : CLAIMER_GAS) * (BigInt(gp) + BigInt(tip || "0x0")) * 2n;
      });
    });
  }

  // ---- limits the owner signed for this network (the wallet enforces them; shown here so nothing is paid in for a trade it would refuse)
  function loadLimits() {
    var c = chain();
    if (!c || !c.control || st.limits[st.coin]) return;
    st.limits[st.coin] = { loading: true };
    fetch("/dex/control/" + c.control + ".json", { cache: "no-store" }).then(function (r) { return r.ok ? r.json() : null; }).then(function (d) {
      var p = d && d.payload ? JSON.parse(d.payload) : null;
      st.limits[st.coin] = p && p.newTradesEnabled && p.expiresAt * 1000 > Date.now()
        ? { open: true, coin: BigInt(p.maxLtcAtomsPerTrade), xmz: BigInt(p.maxXmzAtomsPerTrade) } : { open: false };
      render();
    }).catch(function () { st.limits[st.coin] = { open: false }; render(); });
  }

  // ---- messages
  function say(text) { st.note = text; st.error = ""; render(); }
  function fail(e) {
    st.busy = "";
    var m = e && e.code === 4001 ? "You cancelled the request in MetaMask. Nothing was sent." : (e && e.message) || String(e);
    st.error = m; st.note = ""; render();
  }

  // ---- connecting
  function connect() {
    try { if (window.Notification && Notification.permission === "default") Notification.requestPermission(); } catch (e) {}
    if (st.busy) return;
    st.busy = "connect"; st.error = "";
    var port, isApp = false;
    // The user's own wallet for this coin; the other one, if connected before, stays connected
    var mine = { account: (st.link && st.link.account) || "", solAccount: (st.link && st.link.solAccount) || "" };
    // The wallet first: the app with its own wallets needs no MetaMask or Phantom at all
    findWallets().then(function (found) {
      if (found.length && found[0].app) { isApp = true; mine = {}; return found; }
      var provider = sol() ? solProvider() : window.ethereum;
      if (!provider) throw new Error(PHONE
        ? "The Monzero Wallet app did not answer on this phone. Open the app, tap Swap, and switch on \"Use with the DEX web page\"; then try again. If your browser asks whether this site may reach apps on your device, allow it."
        : "This browser has no " + own() + ".");
      return (sol()
        ? provider.connect().then(function (r) { mine.solAccount = r.publicKey.toString(); })
        : eth("eth_requestAccounts").then(function (a) { st.account = a[0]; mine.account = a[0]; })).then(function () { return found; });
    }).then(function (found) {
      if (!found.length) throw new Error(dev("No Monzero wallet answered on this computer. Open your wallet (the version with the DEX) and try again. ",
        "No Monzero wallet answered on this phone. Open the Monzero wallet app, open a wallet, choose \"Trade on the DEX\" in its menu and turn the DEX link on; then try again. ") +
        "If your browser asks whether this site may reach apps on your device, allow it. Chrome, Brave, Edge and Firefox work; Safari does not allow this.");
      port = found[0].port;
      return wallet(port, "/v1/pair", "POST", mine);
    }).then(function (r) {
      if (!r.ok) throw new Error(r.error === "account" ? own() + " gave no account." : "The wallet is busy with another connection request. Answer it there, then try again.");
      st.pairing = { id: r.id, code: r.code }; render();
      var tries = 0;
      function poll() {
        return wallet(port, "/v1/pair?id=" + r.id, "GET").then(function (p) {
          if (p.state === "accepted" && p.token) return p.token;
          if (p.state === "refused") throw new Error("The connection was refused in the wallet.");
          if (p.state !== "pending" || ++tries > 130) throw new Error("The connection request ran out of time. Try again.");
          return sleep(1500).then(poll);
        });
      }
      return poll();
    }).then(function (token) {
      st.link = isApp ? { port: port, token: token, app: true, account: "", solAccount: "" }
        : { port: port, token: token, account: mine.account, solAccount: mine.solAccount };
      saveLink();
      st.pairing = null; st.busy = ""; st.note = ""; refresh();
    }).catch(function (e) { st.pairing = null; fail(e); });
  }
  function disconnect() {
    if (st.link && st.link.remote) { var s = st.remote; st.remote = null; st.link = null; st.status = null; if (s) s.close(); render(); return; }
    if (st.link) api("/v1/disconnect", {}).catch(function () {});
    st.link = null; st.status = null; saveLink(); render();
  }

  // ---- reading the wallet
  function refresh() {
    if (!st.link) { render(); return Promise.resolve(); }
    return api("/v1/status").then(function (s) {
      if (!s.ok) { var wasRemote = st.link && st.link.remote; st.link = null; st.status = null; if (!wasRemote) saveLink(); }
      else { st.status = s; askedAnswer(s); }
      render();
    }).catch(function () { st.status = null; render(); });
  }
  function untilIdle() {
    var tries = 0;
    function once() {
      return api("/v1/status").then(function (s) {
        st.status = s.ok ? s : st.status;
        var m = s.ok && mkt(s);
        if (!m || !m.busy) return s;
        if (++tries > 60) throw new Error("The wallet is still busy. Try again in a moment.");
        return sleep(1500).then(once);
      });
    }
    return sleep(800).then(once);
  }

  // ---- trading
  // What a seller's trading wallet must hold ready: the amount plus 1% (at least 1 XMZ, or 0.0005 XMR) for the fee
  function xmzNeeded(atoms) { var extra = atoms / 100n, least = xm() ? 500000000n : 100000000000n; return atoms + (extra > least ? extra : least); }
  function checks(owner, valueWei, xmzAtoms) {
    var s = st.status, lim = st.limits[st.coin];
    if (appMode() && (!s || !s.wallet.keysReady)) return "Swap is not set up in the Monzero Wallet app yet. Open the app, tap Swap and follow it; then try again.";
    if (!s || !s.wallet.keysReady) return "Your trading keys are locked. Press Unlock here; your Monzero wallet asks for your trading password.";
    if (s.trade && s.trade.configured && !(s.trade.snapshot && s.trade.snapshot.done)) return "A trade is already running. It has to finish first.";
    if (chain().control && (!lim || !lim.open)) return "Trading " + st.coin + " is not open right now.";
    // A Monero trade moves no XMZ: only the coin's limit applies
    if (lim && lim.open && (valueWei > lim.coin || (!xm() && xmzAtoms > lim.xmz)))
      return "Above the limit while the DEX is new: at most " + fromUnits(lim.coin, dec(), 6) + " " + st.coin + (xm() ? "" : " and " + fromUnits(lim.xmz, 11, 2) + " XMZ") + " per trade.";
    if (!owner && !appMode()) {
      if (xm() && pw(s).state !== "ready") return "Your Monero trading wallet is still starting. Try again in a minute.";
      var unlocked = toUnits(String(pw(s).unlocked || "0"), PL()) || 0n, wanted = xmzNeeded(xmzAtoms);
      if (unlocked < wanted) return "Your " + (xm() ? "Monero " : "") + "trading wallet needs " + fromUnits(wanted, PL(), 4) + " " + TK() + " unlocked (the amount plus a little for the network fee); it has " + fromUnits(unlocked, PL(), 4) +
        ". Press Add " + TK() + " above, " + (xm() ? "send it from Cake Wallet or your Monero wallet" : "confirm the transfer in your Monzero wallet") + ", and wait about 20 minutes for it to be ready.";
    }
    return "";
  }
  // The coin for `part` XMZ of a partial offer at its price, rounded in the maker's favour as the
  // wallet does (up when the maker sells XMZ); null when the offer does not allow that amount
  function partValue(o, part) {
    var total = BigInt(o.xmz), value = BigInt(o.value);
    if (part === total) return value;
    if (o.minXmz == null) return null;
    var min = BigInt(o.minXmz);
    if (part < min || part >= total || total - part < min) return null;
    var v = value * part / total;
    return o.side === "sell-xmz" && v * total !== value * part ? v + 1n : v;
  }
  // A wallet from before partial offers cannot take part of one (or even see them) and posts whole offers only
  function canPart() { var f = st.status && st.status.features; return !!(f && f.indexOf && f.indexOf("partial") >= 0); }
  // A wallet that may post offers open longer than a day (up to 31 days)
  function canLong() { var f = st.status && st.status.features; return !!(f && f.indexOf && f.indexOf("long-offers") >= 0); }
  // A wallet that keeps an offer open: posts it again shortly before it expires, while it runs
  // USDT needs a wallet that pays its fees right (v1.3.3 / Android 1.1.10): older ones stall
  function canUsdt() { var f = st.status && st.status.features; return !!(f && f.indexOf && f.indexOf("usdt-v2") >= 0); }
  function canRenew() { var f = st.status && st.status.features; return !!(f && f.indexOf && f.indexOf("renew") >= 0); }
  // A phone wallet that trades Monero pairs itself (Android, with Monero's wallet program): the page
  // then trades X/XMR as it trades X/XMZ, with the wallet's Monero trading wallet for the XMR side
  function canXmr() { var f = st.status && st.status.features; return !!(f && f.indexOf && f.indexOf("xmr") >= 0); }
  function xm() { return st.base === "XMR"; }
  // The private coin of this pair: its ticker, decimal places, one coin in atoms, the smallest part of a partial offer
  function TK() { return xm() ? "XMR" : "XMZ"; }
  function PL() { return xm() ? 12 : 11; }
  function ONE() { return xm() ? 1000000000000n : 100000000000n; }
  function MINP() { return xm() ? 1000000000n : 100000000000n; }
  // This pair's market and the wallet holding its private coin, from a wallet status
  function mkt(s) { return ((s && (xm() ? s.xmrMarkets : s.markets)) || {})[st.coin]; }
  function pw(s) { return (s && (xm() ? s.xmrWallet : s.wallet)) || {}; }
  // How long a new offer stays open, in hours (0: not a valid choice)
  function lifeHours() {
    var max = canLong() ? 744 : 24, h;
    if (st.form.life === "c") {
      var d = String(st.form.days || "").trim();
      h = /^[0-9]+(\.[0-9]+)?$/.test(d) ? Math.round(Number(d) * 24) : 0;
    } else h = Number(st.form.life) || 0;
    return h >= 1 && h <= max ? h : 0;
  }
  function post() {
    if (st.busy) return;
    var xmz = toUnits(st.form.xmz, PL()), price = toUnits(st.form.price, dec());
    if (!xmz || !price || xmz === 0n || price === 0n) return fail(new Error("Enter the " + TK() + " amount and the price."));
    // Optional: the least one buyer or seller may take; empty means the offer is taken whole
    var min = canPart() && String(st.form.min || "").trim() ? toUnits(st.form.min, PL()) : null;
    if (canPart() && String(st.form.min || "").trim() && (!min || min < MINP() || min > xmz))
      return fail(new Error("The smallest part must be at least " + (xm() ? "0.001 XMR" : "1 XMZ") + " and at most the whole offer."));
    var value = xmz * price / ONE(), owner = st.side === "buy";
    if (value === 0n) return fail(new Error("The total is too small."));
    var hours = lifeHours();
    if (!hours) return fail(new Error(canLong() ? "An offer stays open from 1 hour to 31 days." : "An offer stays open for at most a day."));
    var why = checks(owner, value, xmz);
    if (why) return fail(new Error(why));
    st.busy = "post"; say("Preparing…");
    fundFor(owner, value).then(function () {
      say("Posting your offer…");
      // "xmz" and "minXmz" are amounts of the pair's private coin; a Monero offer says so with base
      var offer = { chainId: chain().id, side: owner ? "buy-xmz" : "sell-xmz", coin: fromUnits(value, dec()), xmz: fromUnits(xmz, PL()), hours: hours };
      if (xm()) offer.base = "XMR";
      if (min) offer.minXmz = fromUnits(min, PL());
      if (canRenew() && st.form.renew) offer.renew = true;
      return api("/v1/offer", offer);
    }).then(function (r) {
      if (!r.ok) throw new Error(r.message || "The wallet could not post the offer. What you paid in stays in your trade account; you can send it back to " + own() + " below.");
      return untilIdle();
    }).then(function (s) {
      var m = mkt(s);
      st.busy = "";
      if (m && m.state !== "ok" && m.error) return fail(new Error(m.error));
      say("Your offer is posted. " + dev("Keep the wallet open", "Keep the wallet's DEX link on") + ": when someone takes it, the wallet asks you to approve the trade.");
    }).catch(fail);
  }
  function take(id) {
    if (st.busy) return;
    var o = null;
    st.listings.forEach(function (x) { if (x.listing && x.listing.id === id) o = x.listing; });
    if (!o) return fail(new Error("That offer is gone."));
    var value = BigInt(o.value), xmz = BigInt(o.xmz), owner = o.side === "sell-xmz";   // we pay coin when the maker sells XMZ
    // A partial offer: the amount typed next to it (empty: all of it)
    var typed = o.minXmz != null ? String(st.parts[id] || "").trim() : "";
    if (typed) {
      var part = toUnits(typed, PL()), pv = part ? partValue(o, part) : null, u = " " + TK();
      if (pv == null) return fail(new Error("Take at least " + fromUnits(BigInt(o.minXmz), PL(), 4) + u + " and at most " + fromUnits(xmz, PL(), 4) +
        u + ", leaving none or at least " + fromUnits(BigInt(o.minXmz), PL(), 4) + u + "."));
      xmz = part; value = pv;
    }
    var why = checks(owner, value, xmz);
    if (why) return fail(new Error(why));
    if (appMode()) return takeInApp(id, typed ? fromUnits(xmz, PL()) : "");
    st.busy = "take"; say("Preparing…");
    fundFor(owner, value).then(function () {
      say("Asking the wallet to take the offer…");
      return api("/v1/refresh", { pair: st.coin + "/" + TK() });
    }).then(untilIdle).then(function () { return api("/v1/take", typed ? { id: id, xmz: fromUnits(xmz, PL()) } : { id: id }); }).then(function (r) {
      if (!r.ok) throw new Error(r.message || "The wallet could not take this offer. What you paid in stays in your trade account; you can send it back to " + own() + " below.");
      st.busy = "";
      say("Offer taken. Waiting for the other side to answer; then the wallet asks you to approve the trade.");
    }).catch(fail);
  }
  // With the app (its own wallets): the page only asks. The app shows the swap, the user confirms it
  // there with the PIN, and the app pays from its wallet; what the swap brings goes to its wallets.
  function takeInApp(id, xmz) {
    st.busy = "take"; say("Asking the Monzero Wallet app…");
    api("/v1/refresh", { pair: st.coin + "/" + TK() }).then(untilIdle).then(function () {
      return api("/v1/take", xmz ? { id: id, xmz: xmz } : { id: id });
    }).then(function (r) {
      if (!r.ok) throw new Error(r.message || (r.error === "wait a moment" ? "One moment, then try again." : "The app could not take this offer now."));
      st.busy = ""; st.asked = r.ask || "";
      say("Now confirm in the Monzero Wallet app: open it and tap Swap. It shows this swap and the wallets that pay and receive; nothing moves before you confirm there with your PIN.");
    }).catch(fail);
  }
  // The answer given in the app to what this page asked
  function askedAnswer(s) {
    var a = s && s.ask;
    if (!st.asked || !a || a.id !== st.asked || a.state === "pending") return;
    st.asked = "";
    if (a.state === "accepted") say("Accepted in the app. It pays from your wallet after your PIN; the trade shows here once the other side has answered.");
    else if (a.state === "refused") { st.note = ""; st.error = "You refused this swap in the app. Nothing was sent."; }
    else { st.note = ""; st.error = "The app did not get an answer in time. Nothing was sent; try again."; }
  }
  // Things only the wallet may do (password, moving XMZ): the page asks it to show its own screen
  function ask(path, body, told) {
    api(path, body).then(function (r) {
      if (r && r.ok) say(told); else fail(new Error((r && r.message) || (r && r.error === "wait a moment" ? "One moment, then try again." : "The wallet could not do that now.")));
    }).catch(fail);
  }
  // What "Add XMZ" suggests: enough for the amount typed in the sell form (plus the fee margin),
  // less what the trading wallet already holds
  function wantedXmz() {
    var xmz = st.side === "sell" ? toUnits(st.form.xmz, PL()) : null, w = st.status && pw(st.status);
    if (!xmz || !w) return {};
    // One XMZ (0.0001 XMR) over, for the transfer fee and rounding
    var have = toUnits(String(w.balance || "0"), PL()) || 0n, need = xmzNeeded(xmz) - have + (xm() ? 100000000n : 100000000000n);
    if (need <= 0n) return {};
    return xm() ? { xmr: fromUnits(need, 12, 6) } : { xmz: fromUnits(need, 11, 2) };
  }
  function cancel(folder) {
    if (st.busy) return;
    st.busy = "cancel";
    api("/v1/cancel", { folder: folder }).then(function (r) {
      if (!r.ok) throw new Error(r.message || "The wallet could not cancel the offer now. Try again in a few seconds.");
      return untilIdle();
    }).then(function () { st.busy = ""; say("Offer cancelled."); }).catch(fail);
  }
  // A take of ours still waiting for the maker's answer: nothing of it is locked, so the wallet
  // can simply stop waiting (wallets before Linux v1.3.5 / Android 1.1.12 cannot: it then ends
  // when the offer expires)
  function stopWaiting(folder, expiresAt) {
    if (st.busy) return;
    st.busy = "cancel";
    api("/v1/cancel", { folder: folder }).then(function (r) {
      if (!r.ok) {
        // Past the offer's expiry the take is already over: the wallet just has not checked yet
        var over = expiresAt && expiresAt * 1000 <= Date.now();
        throw new Error(r.message || (over
          ? "That offer has expired, so the take is over: nothing of yours was locked. The wallet removes it at its next check; reload this page in a minute. Your coins in the trading account can be sent back now."
          : "The wallet could not stop waiting now. Try again in a few seconds; if it still cannot, your wallet is older than this page " +
            "(update to Linux v1.3.5 or Android 1.1.12) and the take ends by itself when the offer expires" + (expiresAt ? " (" + new Date(expiresAt * 1000).toLocaleString() + ")" : "") +
            ". Nothing of yours is locked by it."));
      }
      return untilIdle();
    }).then(function () { st.busy = ""; say("Stopped waiting for that offer."); }).catch(fail);
  }
  function giveBack() {
    if (st.busy) return;
    st.busy = "return"; say("Sending the unused " + st.coin + " back to " + own() + "…");
    api("/v1/return", { chainId: chain().id }).then(function (r) {
      if (!r.ok) throw new Error(r.message || "The wallet could not send the funds back now.");
      return untilIdle();
    }).then(function (s) {
      var m = s.markets[st.coin] || {}, w = m.withdrawal || {};
      st.busy = "";
      if (m.state !== "ok" && m.error) return fail(new Error(m.error));
      say(w.tx ? "Sent back " + fromUnits(BigInt(w.amountWei), dec(), 8) + " " + st.coin + " to " + short(w.to) + "." : "Nothing to send back.");
    }).catch(fail);
  }
  function topUp() {
    var need = st.status.trade.awaitingFunding || {}, to = sol() ? st.status.trade.solAccount || payIn() : st.status.wallet.tradeAccount;
    if (st.busy || !need.missingWei || !to) return;
    st.busy = "fund";
    say(own() + " will ask you to send " + fromUnits(BigInt(need.missingWei), dec(), 8) + " " + st.coin + ".");
    pay(to, BigInt(need.missingWei)).then(function () { st.busy = ""; say("Paid in. The trade continues by itself."); }).catch(fail);
  }

  // ---- drawing
  var STAGE = {
    "Start": "Ready to lock your coin once you approve.", "LockSent": "Locking your coin in the swap contract…", "Locked": "Your coin is locked. Waiting for the seller to lock the XMZ…",
    "ReadySent": "The XMZ is locked. Releasing the swap…", "Ready": "Waiting for the seller to claim…", "Sweeping": "The seller claimed. Moving the XMZ into your trading wallet…",
    "Done(Swapped)": "Swap complete.", "RefundSent": "Refunding your coin…", "Done(Refunded)": "Refunded: nothing was traded.",
    "WaitingForEvmLock": "Waiting for the buyer to lock the coin…", "XmzLockSent": "Locking your XMZ…", "XmzLocked": "Your XMZ is locked. Waiting for the buyer to release the swap…",
    "ClaimSent": "Claiming the coin…", "WaitingForRefund": "Waiting for the buyer's refund.", "SweepingBack": "The buyer refunded. Taking your XMZ back…"
  };
  // The trade as a list of steps, so it is always clear what has happened, what is happening now
  // and what is waited for. wait: what this step usually takes (the XMZ steps need 10 blocks).
  var XMZ_WAIT = "usually 20 to 40 minutes: it needs 10 XMZ blocks";
  var STEPS = {
    owner: [
      { at: ["Start"], text: "Approve the trade in your Monzero wallet" },
      { at: ["LockSent"], text: "Your %COIN% goes into the swap contract", wait: "under a minute" },
      { at: ["Locked"], text: "The seller locks the XMZ", wait: XMZ_WAIT },
      { at: ["ReadySent", "Ready"], text: "The swap is released and the seller is paid", wait: "a minute or two" },
      { at: ["Sweeping"], text: "Your XMZ arrives in your trading wallet", wait: XMZ_WAIT }
    ],
    claimer: [
      { at: ["WaitingForEvmLock"], text: "The buyer's %COIN% goes into the swap contract", wait: "a few minutes; the wallet then asks you to approve" },
      { at: ["XmzLockSent"], text: "Your XMZ is locked for the buyer", wait: XMZ_WAIT },
      { at: ["XmzLocked"], text: "The buyer releases the swap", wait: "a minute or two" },
      { at: ["ClaimSent"], text: "Your %COIN% is claimed and sent to your own wallet", wait: "a minute or two" }
    ]
  };
  // "8 of 10 confirmations", when the wallet reports it for the step that is waiting on XMZ blocks
  function counted(s) {
    var p = s.progress || {}, c = s.stage === "Sweeping" ? p.xmzSweep : (s.stage === "Locked" || s.stage === "XmzLockSent") ? p.xmzLock : null;
    if (!c || !c.needed) return "";
    var left = Math.max(0, c.needed - c.confirmations);
    return c.confirmations + " of " + c.needed + " confirmations" + (left ? " · about " + left * 2 + " to " + left * 4 + " minutes left" : "");
  }
  function stepsHTML(t) {
    var s = t.snapshot || {}, list = STEPS[s.role], stage = s.stage || "";
    if (!list || /Refund|SweepingBack/.test(stage)) return "";
    var now = -1;
    list.forEach(function (x, i) { if (x.at.indexOf(stage) >= 0) now = i; });
    if (s.done) now = list.length;
    if (now < 0) return "";
    // How long the current step has been running (this browser's clock, since the page saw it start)
    var key = (t.tradeId || "") + ":" + stage;
    if (st.stageKey !== key) { st.stageKey = key; st.stageSince = Date.now(); }
    var mins = Math.floor((Date.now() - st.stageSince) / 60000);
    return '<ol class="tp-track">' + list.map(function (x, i) {
      var words = x.text.replace("%COIN%", st.coin).replace(/XMZ/g, TK());
      // With the app: it confirmed the swap itself, and what arrives goes on to the app's wallets
      if (appMode()) words = words.replace("Approve the trade in your Monzero wallet", "You confirmed the swap in the app")
        .replace("arrives in your trading wallet", "arrives and is sent on to your XMZ wallet in the app").replace("sent to your own wallet", "sent to your wallet in the app")
        .replace("the wallet then asks you to approve", "the app goes on by itself");
      var cls = i < now ? "done" : i === now ? "now" : "next", text = esc(words), more = "";
      if (i === now && !t.awaitingApproval && x.wait) more = '<span class="tp-wait">' + esc(counted(s) || x.wait.replace(/XMZ/g, TK())) + (mins >= 1 ? " · " + mins + " min so far" : "") + "</span>";
      if (i === now && t.awaitingApproval) more = '<span class="tp-wait">waiting for you: look at your Monzero wallet</span>';
      return '<li class="' + cls + '"><span class="tp-dot" aria-hidden="true">' + (i < now ? "✓" : i === now ? "●" : "○") + "</span><span>" + text + more + "</span></li>";
    }).join("") + "</ol>";
  }
  function tradeHTML(t) {
    var s = t.snapshot || {}, o = s.offer || {}, c = chain(), buying = s.role === "owner", h = "";
    if (st.note.indexOf("Offer taken") === 0) st.note = "";   // the trade itself is on screen now
    // The private side as the trade holds it: XMZ, or XMR on a Monero pair (its own decimals)
    var priv = o.privateCoin === "XMR" ? "XMR" : "XMZ", pp = priv === "XMR" ? 12 : 11;
    var coinAmt = o.value ? fromUnits(BigInt(o.value), dec(), 8) + " " + st.coin : "", xmzAmt = o.xmzAmount != null ? fromUnits(BigInt(o.xmzAmount), pp, 6) + " " + priv : "";
    h += '<p class="tp-terms">' + (buying ? "You pay <strong>" + esc(coinAmt) + "</strong> · you receive <strong>" + esc(xmzAmt) + "</strong>"
      : "You pay <strong>" + esc(xmzAmt) + "</strong> · you receive <strong>" + esc(coinAmt) + "</strong>") + "</p>";
    if (t.awaitingApproval && appMode()) h += '<p class="tp-act">Approve this trade in the Monzero Wallet app: open it and tap Swap.</p>';
    else if (t.awaitingApproval) h += '<p class="tp-act">' + dev("Approve this trade in your Monzero wallet.", "Approve this trade in your Monzero wallet: tap its notification on this phone.") + ' The wallet shows the amounts it holds; check them there.</p>';
    else h += '<p class="tp-stage">' + esc((STAGE[s.stage] || s.stage || "Starting…").replace(/XMZ/g, priv)) + "</p>";
    h += stepsHTML(t);
    if (t.startRefusal) h += '<p class="tp-err">' + esc(t.startRefusal) + "</p>";
    if (t.error) h += '<p class="tp-err">' + esc(t.error) + "</p>";
    var need = t.awaitingFunding || {};
    if (need.missingWei && appMode()) h += '<p class="tp-act">The trade needs ' + esc(fromUnits(BigInt(need.missingWei), dec(), 8)) + " " + st.coin +
      " more for network fees. Open the Monzero Wallet app, Swap: it shows what to do.</p>";
    else if (need.missingWei) h += '<p class="tp-act">The trade account needs ' + esc(fromUnits(BigInt(need.missingWei), dec(), 8)) + " " + st.coin +
      ' more for network fees.</p><button class="button primary" type="button" data-act="topup">Send it from ' + own() + "</button>";
    var txs = s.evmTxs || {}, links = [];
    Object.keys(txs).forEach(function (k) { (txs[k] || []).forEach(function (x) { links.push('<a href="' + txLink(x) + '" rel="noopener" target="_blank">' + esc(k.replace("_", " ")) + "</a>"); }); });
    if (t.payout && t.payout.tx) links.push('<a href="' + txLink(t.payout.tx) + '" rel="noopener" target="_blank">sent back to ' + own() + "</a>");
    if (links.length) h += '<p class="tp-links">On chain: ' + links.join(" · ") + "</p>";
    if (s.done) {
      if (t.payout && t.payout.tx) h += '<p class="tp-note">' + esc(fromUnits(BigInt(t.payout.amountWei), dec(), 8)) + " " + st.coin + " went back to " + esc(short(t.payout.to)) + ".</p>";
      else if (t.payout && t.payout.sent === false) h += '<p class="tp-note">Nothing was left in the trade account to send back to ' + own() + ".</p>";
      if (appMode()) h += '<p class="tp-note">' + (s.stage === "Done(Swapped)"
        ? (buying ? "The app sends your XMZ to your XMZ wallet by itself, about 20 minutes after the swap (it has to unlock first)." : "The app sends your " + esc(st.coin) + " to your wallet in the app by itself.")
        : "The app sends what was refunded back to your wallet by itself.") + "</p>";
      else if (buying && s.stage === "Done(Swapped)") h += priv === "XMR"
        ? '<p class="tp-note">Your XMR is in your Monero trading wallet, ready for the next trade. ' +
          '<button class="tp-link" type="button" data-act="xmr-out">Send it to my Cake Wallet</button></p>'
        : '<p class="tp-note">Your XMZ is in your trading wallet, ready for the next trade. ' +
          '<button class="tp-link" type="button" data-act="xmz-return">Move it to my main balance</button></p>';
      h += '<button class="button secondary" type="button" data-act="dismiss">New trade</button>';
    } else if (!s.approved && (s.stage === "Start" || s.stage === "WaitingForEvmLock")) {
      // Nothing of yours is locked before you approve: the trade can simply be dropped
      h += '<p class="tp-note">Nothing of yours is locked yet. Changed your mind? <button class="tp-link" type="button" data-act="abandon">Cancel this trade</button></p>';
    } else h += '<p class="tp-note">' + (appMode() ? "Keep the Monzero Wallet app installed and the phone online" : dev("Keep the wallet open", "Keep the wallet's DEX link on and the phone connected")) + ' until this finishes. If the other side stops, your funds are returned after the time limit.</p>';
    return '<div class="tp-trade">' + h + "</div>";
  }
  // XMZ that reached the trading wallet but is not usable yet (10 blocks after it arrives)
  function arrivingHTML(w) {
    var total = toUnits(String(w.balance || "0"), PL()) || 0n, ready = toUnits(String(w.unlocked || "0"), PL()) || 0n;
    if (total <= ready) return "";
    return ' <span class="tp-arriving">+ ' + esc(fromUnits(total - ready, PL(), 4)) + " " + TK() + " arriving (ready in up to 40 minutes)</span>";
  }
  // Things that need the user, or that just finished: say so in the tab title and, when the
  // browser allows it, in a notification, because the wallet and the page are different windows
  var TITLE = document.title;
  function notify(key, title, text) {
    if (st.told === key) return;
    st.told = key;
    try { if (window.Notification && Notification.permission === "granted" && document.hidden) new Notification(title, { body: text, tag: "monzero-dex" }); } catch (e) {}
  }
  function attention() {
    var s = st.status, t = s && s.trade, w = s && s.wallet, mark = "";
    if (s && w && !w.keysReady) mark = "Password needed";
    else if (t && t.configured && st.dismissed !== t.tradeId) {
      var need = t.awaitingFunding || {}, snap = t.snapshot || {};
      if (t.awaitingApproval) { mark = "Approve in wallet"; notify(t.tradeId + ":approve", "Approve your trade", "Your Monzero wallet is asking you to approve the trade."); }
      else if (need.missingWei) { mark = "Top-up needed"; notify(t.tradeId + ":topup", "Your trade needs a small top-up", "Open the DEX page to send it."); }
      else if (snap.done) { mark = snap.stage === "Done(Swapped)" ? "Swap complete" : "Trade ended"; notify(t.tradeId + ":done", mark, "Open the DEX page to see the result."); }
      else mark = "Trade running";
    }
    document.title = mark ? "(" + mark + ") " + TITLE : TITLE;
  }
  function offersHTML() {
    var me = (st.status.wallet.tradeAccount || "").toLowerCase(), want = st.side === "buy" ? "sell-xmz" : "buy-xmz", rows = [], hidden = 0;
    st.listings.forEach(function (x) {
      var l = x.listing;
      if (!l || l.pair !== st.coin + "/" + TK() || Number(l.chainId) !== chain().id || l.side !== want || String(l.maker).toLowerCase() === me) return;
      if (l.minXmz != null && !canPart()) { hidden++; return; }
      var v = BigInt(l.value), z = BigInt(l.xmz);
      if (z === 0n) return;
      // A minimum of all of it is a whole offer (how a whole offer open longer than a day is written)
      var min = l.minXmz != null ? BigInt(l.minXmz) : null;
      rows.push({ id: l.id, value: v, xmz: z, price: v * ONE() / z, min: min != null && min < z ? min : null, ends: Number(l.expiresAt) });
    });
    rows.sort(function (a, b) { return st.side === "buy" ? (a.price < b.price ? -1 : 1) : (a.price > b.price ? -1 : 1); });
    var older = hidden ? '<p class="tp-note">' + hidden + (hidden === 1 ? " offer" : " offers") + " can be taken in parts; update your Monzero wallet to take " + (hidden === 1 ? "it" : "them") + ".</p>" : "";
    if (!rows.length) return '<p class="tp-note">No offers to take right now.' + (appMode() ? "" : " Post your own below.") + "</p>" + older;
    return '<ul class="tp-offers">' + rows.slice(0, 6).map(function (r) {
      // A partial offer: any amount from its smallest part, typed here (empty takes all of it)
      var part = r.min == null ? "" : '<input class="tp-part" id="tp-part-' + esc(r.id) + '" data-id="' + esc(r.id) + '" inputmode="decimal" autocomplete="off" placeholder="all" aria-label="' + TK() + ' to ' +
        (st.side === "buy" ? "buy" : "sell") + '" value="' + esc(st.parts[r.id] || "") + '">';
      var left = r.ends - Date.now() / 1000, until = left > 2 * 86400 ? Math.floor(left / 86400) + " days left" : left > 0 ? (Math.round(left / 360) / 10) + " h left" : "";
      return "<li><span><strong>" + esc(fromUnits(r.xmz, PL(), xm() ? 4 : 2)) + " " + TK() + "</strong> for " + esc(fromUnits(r.value, dec(), 8)) + " " + st.coin +
        (until ? '<small class="tp-min">' + esc(until) + "</small>" : "") +
        (r.min == null ? "" : '<small class="tp-min">any part from ' + esc(fromUnits(r.min, PL(), xm() ? 4 : 2)) + " " + TK() + "</small>") +
        '</span><span class="tp-take">' + part + '<button class="button primary" type="button" data-act="take" data-id="' + esc(r.id) + '">' + (st.side === "buy" ? "Buy" : "Sell") + "</button></span></li>";
    }).join("") + "</ul>" + older;
  }
  // How long the offer stays open: presets, and with a wallet that allows it a week, a month or a custom number of days
  function lifeHTML() {
    var opts = [["1", "1 hour"], ["6", "6 hours"], ["24", "1 day"]];
    if (canLong()) opts.push(["168", "1 week"], ["336", "2 weeks"], ["744", "1 month"], ["c", "Custom (days)"]);
    if (!opts.some(function (o) { return o[0] === st.form.life; })) st.form.life = "6";
    var h = '<div class="tp-form"><label>Open for<select id="tp-life">' + opts.map(function (o) {
      return '<option value="' + o[0] + '"' + (o[0] === st.form.life ? " selected" : "") + ">" + o[1] + "</option>";
    }).join("") + "</select></label>";
    if (st.form.life === "c") h += '<label>Days (up to 31)<input id="tp-days" inputmode="decimal" autocomplete="off" placeholder="14" value="' + esc(st.form.days) + '"></label>';
    h += "</div>";
    var hrs = lifeHours();
    if (canRenew()) h += '<label class="tp-check"><input type="checkbox" id="tp-renew"' + (st.form.renew ? " checked" : "") + "> Keep open: post it again at this price before it expires, while your wallet runs</label>";
    if (hrs > 24) h += '<p class="tp-note">Open until ' + esc(new Date(Date.now() + hrs * 3600000).toLocaleString()) + ". Keep your Monzero wallet running when you can: a taker is answered only while it runs.</p>";
    return h;
  }
  // What the app's own wallets hold, as the app tells it (names and balances; XMZ only while that wallet is open in the app)
  function appFactsHTML(s, c) {
    var aw = s.appWallets || {}, net = sol() ? "SOL" : c.gas || ((c.id === 56 || c.id === 97) ? "BNB" : "ETH"), x = aw.XMZ;
    // The app's own wallets are Ethereum, BNB Smart Chain and Solana wallets: its "ETH" wallet's
    // balance is Ethereum's, not Base's or Arbitrum's. Those chains have no app wallet (yet).
    var walletChain = sol() || [1, 56, 97, 11155111].indexOf(c.net || c.id) >= 0, o = walletChain ? aw[net] : null;
    function line(label, wl, unit) {
      if (!wl) return "<li><span>" + label + "</span><strong>no wallet in the app yet</strong></li>";
      // XMZ: the balance the app last saw; other networks: read by the app from the chain, per coin
      var bal = wl.balances ? wl.balances[st.coin] : wl.balance;
      return "<li><span>" + label + "</span><strong>" + esc(wl.name || "") + (bal ? " · " + esc(bal) + " " + unit + (wl.old ? " (when last open)" : "") : "") + "</strong></li>";
    }
    return '<ul class="relay-facts"><li><span>Monzero Wallet app</span><strong>connected' + (st.link && st.link.remote && st.remote ? " · on your phone (code " + esc(st.remote.code) + ")" : "") + "</strong></li>" +
      line("XMZ wallet", x, "XMZ") + line(esc(st.coin) + " wallet", o || null, sym()) +
      "<li><span>Network</span><strong>" + esc(c.name) + "</strong></li></ul>" +
      (o ? "" : walletChain ? '<p class="tp-note">Open the app, tap Swap and pick ' + esc(st.coin) + " there: it tells you which wallet is missing and can create it.</p>"
        : '<p class="tp-note">The Monzero Wallet app has no wallet on ' + esc(c.name) + " yet.</p>");
  }
  function render() {
    var h = "", c = chain();
    if (xm() && (!PHONE || (st.link && st.status && !canXmr()))) {
      // Monero pairs: in the desktop wallet (Linux and Windows, v1.3.8) they run in its Exchange; on a
      // phone, the Monzero app trades them through this page once it has Monero's wallet program
      h = PHONE && appMode() ? '<p class="pro-order-lede">Monero (XMR) pairs are not in the Monzero Wallet app yet. Trade them in the Monzero desktop wallet (Linux or Windows): open <em>Exchange</em> and pick the XMR pair.</p>' +
        '<div class="swap-reveal-cta"><a class="button secondary" href="/download/">Get the desktop wallet</a></div>'
        : PHONE ? '<p class="pro-order-lede">Your Monzero wallet app does not trade Monero pairs yet. Update it to the newest version (it adds a Monero trading wallet), then connect again.</p>' +
        '<div class="swap-reveal-cta"><a class="button primary" href="/download/#android">Update the app</a></div>' : '<p class="pro-order-lede">Trade XMR for ' + esc(label()) +
        ' in the <strong>Monzero wallet</strong> for Linux or Windows (v1.3.8 or later): open <em>Exchange</em> and pick the XMR pair. The wallet runs Monero\'s own wallet program for the XMR side; nobody holds your coins.</p>' +
        '<p class="tp-note">On a computer, Monero pairs are traded in the wallet itself; on a phone, from this page with the Monzero app. An XMR lock needs 10 Monero blocks and is checked by independent Monero nodes, so a trade takes about 40 to 60 minutes.</p>' +
        '<div class="swap-reveal-cta"><a class="button primary" href="/download/">Get the wallet</a><a class="button secondary" href="/swaps/">How swaps work</a></div>';
    } else if (st.remote && st.remote.state !== "connected" && c) {
      h = remoteHTML();
    } else if (!c) {
      h = '<p class="pro-order-lede">Pick ETH, BNB or SOL to trade from this page' + (PHONE ? " with the Monzero Wallet app." : " with MetaMask or Phantom.") + '</p>' +
        '<div class="swap-reveal-cta"><a class="button primary" href="' + (PHONE ? APP_GET : "/download/") + '">Get the app</a></div>';
    } else if (PHONE && !st.pairing && !(st.link && st.status) && (st.appFound || !(sol() ? solProvider() : window.ethereum))) {
      // A phone: the Monzero Wallet app is the wallet. It holds the coins, shows every swap and runs it;
      // this page is the order book. No MetaMask, no Phantom.
      var looking = st.found === undefined || st.found === null;
      h = '<p class="pro-order-lede">On a phone, trade ' + st.coin + ' for ' + TK() + ' with the <strong>Monzero Wallet app</strong>. It pays from your wallets in the app, asks you to confirm each swap there, and what you get arrives in the app. Nobody holds your coins.</p>' +
        '<ol class="tp-steps"><li>Open the Monzero Wallet app, tap <strong>Swap</strong>, and switch on <strong>Use with the DEX web page</strong>.</li>' +
        '<li>Come back here and press Connect. The app shows a code: accept it there if it is the one shown here.</li>' +
        '<li>Pick an offer here. The app shows the swap; confirm it there with your PIN.</li></ol>' +
        '<p class="tp-note" id="tp-app-state">' + (st.appFound ? "The Monzero Wallet app answered on this phone." : looking ? "Looking for the Monzero Wallet app on this phone…"
          : "The Monzero Wallet app is not answering: it is not installed, or Swap's \"Use with the DEX web page\" switch is off.") + '</p>' +
        '<div class="swap-reveal-cta">' + (st.appFound
          ? '<button class="button primary" type="button" data-act="connect"' + (st.busy ? " disabled" : "") + '>' + (st.link ? "Reconnect the app" : "Connect the app") + '</button>'
          : '<a class="button primary" href="' + esc(APP_LINK) + '" rel="noopener">Open the app</a><a class="button secondary" href="' + APP_GET + '">Get the app</a>') + '</div>' +
        (st.appFound ? "" : '<p class="tp-note">Still on the earlier Monzero wallet app (1.1.x)? It works as before from inside MetaMask or Phantom: <a href="' +
          esc(sol() ? "https://phantom.app/ul/browse/" + encodeURIComponent(location.href) + "?ref=" + encodeURIComponent(location.origin) : "https://link.metamask.io/dapp/" + location.host + location.pathname + location.search + location.hash) +
          '" rel="noopener">open this page in ' + (sol() ? "Phantom" : "MetaMask") + '</a>.</p>');
      if (st.found === undefined) { st.found = null; findWallets().then(function (f) { st.found = f.length > 0; render(); if (!st.appFound) setTimeout(function () { if (!st.appFound && !st.link) { st.found = undefined; render(); } }, 6000); }); }
    } else if (!appMode() && (sol() ? !solProvider() : !window.ethereum)) {
      if (PHONE) {
        // A phone browser has no MetaMask or Phantom inside it: the page has to be opened in that app's own browser
        var here = location.host + location.pathname + location.search + location.hash;
        var open = sol() ? "https://phantom.app/ul/browse/" + encodeURIComponent(location.href) + "?ref=" + encodeURIComponent(location.origin)
          : "https://link.metamask.io/dapp/" + here;
        h = '<p class="pro-order-lede">This browser has no <strong>' + own() + '</strong> in it. On a phone, open this page inside the <strong>' + own() +
          '</strong> app: its built-in browser is where ' + own() + ' can pay and receive ' + st.coin + '.</p>' +
          '<p class="tp-note">' + (st.found === true ? "Your Monzero wallet app answered: its DEX link is on. Only " + own() + " is missing here."
            : st.found === false ? "The Monzero wallet app did not answer. Open it, open a wallet, choose \"Trade on the DEX\" in its menu and turn the DEX link on."
            : "Looking for your Monzero wallet app…") + '</p>' +
          '<div class="swap-reveal-cta"><a class="button primary" href="' + esc(open) + '" rel="noopener">Open in ' + own() + '</a>' +
          (st.found === true ? "" : '<a class="button secondary" href="/download/#android">Get the wallet</a>') + "</div>";
        if (st.found === undefined) { st.found = null; findWallets().then(function (f) { st.found = f.length > 0; render(); if (!st.found) setTimeout(function () { if (st.found === false) { st.found = undefined; render(); } }, 6000); }); }
      } else {
        h = '<p class="pro-order-lede">To trade ' + st.coin + ' from this page you need <strong>' + own() + '</strong> in this browser and the <strong>Monzero wallet</strong> open on this computer.</p>' +
          '<div class="swap-reveal-cta"><a class="button primary" href="/download/">Get the wallet</a><a class="button secondary" href="' +
          (sol() ? "https://phantom.com/download" : "https://metamask.io/download/") + '" rel="noopener">Get ' + own() + "</a></div>" + remoteOffer();
      }
    } else if (st.pairing && appMode()) {
      h = '<p class="pro-order-lede">Open the Monzero Wallet app and tap Swap. Connect there if it shows this code:</p><p class="tp-code">' + esc(st.pairing.code) + "</p>";
    } else if (st.pairing) {
      h = '<p class="pro-order-lede">' + LOOK + '. Accept the connection there if it shows this code:</p><p class="tp-code">' + esc(st.pairing.code) + "</p>";
    } else if (st.link && st.status && !ownAccount()) {
      // Connected with the other kind of wallet only: this coin needs its own
      h = '<p class="pro-order-lede">Your Monzero wallet is connected. To trade ' + st.coin + ', connect <strong>' + own() + '</strong> too: it pays the ' + st.coin +
        ' in and receives what you are owed. The wallet will show a new code to accept.</p>' +
        '<div class="swap-reveal-cta"><button class="button primary" type="button" data-act="connect"' + (st.busy ? " disabled" : "") + ">Connect " + own() + "</button></div>";
    } else if (!st.link || !st.status) {
      h = '<p class="pro-order-lede">Trade ' + st.coin + ' for ' + TK() + ' with <strong>' + own() + '</strong>. Your <strong>Monzero wallet</strong> ' + dev("on this computer", "app on this phone") + ' runs the swap and asks you to approve each trade; nobody holds your coins.</p>' +
        '<ol class="tp-steps"><li>' + dev("Open your Monzero wallet on this computer.", "In the Monzero wallet app, open a wallet, choose \"Trade on the DEX\" in its menu and turn the DEX link on.") +
        "</li><li>" + dev("Connect here; the wallet shows a code to accept and asks for a trading password.", "Connect here; a notification from the wallet shows a code to accept, then asks for a trading password.") +
        "</li><li>Pick an offer. " + own() + " pays in, " + dev("the wallet asks you to approve.", "a notification from the wallet asks you to approve.") + "</li></ol>" +
        '<div class="swap-reveal-cta"><button class="button primary" type="button" data-act="connect"' + (st.busy ? " disabled" : "") + ">" + (st.link ? "Reconnect" : "Connect " + own() + " and wallet") + '</button><a class="button secondary" href="/download/' + dev("", "#android") + '">Get the wallet</a></div>' + remoteOffer();
    } else {
      var s = st.status, w = s.wallet, t = s.trade || {}, m = mkt(s) || {}, xw = pw(s);
      if (appMode()) h += appFactsHTML(s, c);
      else
      // The wallet holding this pair's private coin: the XMZ trading wallet, or the Monero one (in and out through Cake Wallet)
      h += '<ul class="relay-facts"><li><span>' + (xm() ? "Monero wallet" : "Wallet") + '</span><strong>connected · ' +
        (xm() && xw.state !== "ready" ? "starting…" : esc(String(xw.unlocked || "0")) + " " + TK() + " ready") + "</strong>" + arrivingHTML(xw) +
        (xm() ? '  <button class="tp-link" type="button" data-act="xmr-add">Add XMR</button>' + (Number(xw.unlocked) > 0 ? ' · <button class="tp-link" type="button" data-act="xmr-out">Send out</button>' : "")
          : '  <button class="tp-link" type="button" data-act="xmz-add">Add XMZ</button>' + (Number(w.unlocked) > 0 ? ' · <button class="tp-link" type="button" data-act="xmz-return">Move back</button>' : "")) +
        (payIn() ? ' <span class="tp-acct">· trade account ' + esc(short(payIn())) + "</span>" : "") + "</li><li><span>" + own() + "</span><strong>" + esc(short(sol() ? s.solAccount : s.account)) +
        "</strong></li><li><span>Network</span><strong>" + esc(c.name) + "</strong></li></ul>";
      if (!sol() && st.account && s.account && st.account.toLowerCase() !== s.account.toLowerCase())
        h += '<p class="tp-err">MetaMask is now on another account. Proceeds still go to ' + esc(short(s.account)) + ", the account you accepted in the wallet. Disconnect and connect again to change it.</p>";
      var live = t.configured && t.tradeId && st.dismissed !== t.tradeId;
      if (!w.keysReady && appMode()) h += '<p class="tp-act">Swap is not set up in the Monzero Wallet app yet. Open the app, tap Swap and follow it.</p>';
      else if (!w.keysReady) h += '<p class="tp-act">' + (w.keysBusy ? "Your wallet is unlocking your trading keys…" : w.keysExist ? "Your trading keys are locked. Your Monzero wallet asks for your trading password."
        : "One more step: your Monzero wallet asks you to choose a trading password.") + '</p>' +
        (w.keysBusy ? "" : '<button class="button primary" type="button" data-act="unlock">' + (w.keysExist ? "Unlock in the wallet" : "Set it up in the wallet") + "</button>");
      else if (live) h += tradeHTML(t);
      else if (!c.sponsored && (tok() || evmTok() || c.gas) && !mkt(s)) h += '<p class="tp-note">Your Monzero wallet does not trade ' + esc(label()) + ' yet.</p>';
      else if (c.sponsored && (!mkt(s) || !canUsdt())) h += '<p class="tp-note">Trading USDT needs the newest Monzero wallet (Linux v1.3.3 or Android 1.1.10). <a href="/download/">Download it</a>, then connect again.</p>';
      else {
        var lim = st.limits[st.coin];
        h += '<div class="tp-side" role="group"><button type="button" data-act="side" data-side="buy" class="' + (st.side === "buy" ? "on" : "") + '">Buy ' + TK() + '</button>' +
          '<button type="button" data-act="side" data-side="sell" class="' + (st.side === "sell" ? "on" : "") + '">Sell ' + TK() + '</button></div>';
        h += "<h3>Take an offer</h3>" + offersHTML();
        if (appMode()) h += '<p class="tp-note">Posting your own offers is done in the Monzero desktop wallet for now; with the app you take offers.</p>';
        else h += "<h3>Or post your own</h3>" + '<div class="tp-form"><label>' + TK() + '<input id="tp-xmz" inputmode="decimal" autocomplete="off" value="' + esc(st.form.xmz) + '"></label>' +
          "<label>Price (" + st.coin + " per " + TK() + ')<input id="tp-price" inputmode="decimal" autocomplete="off" value="' + esc(st.form.price) + '"></label>' +
          (canPart() ? '<label>Smallest part (' + TK() + ', optional)<input id="tp-min" inputmode="decimal" autocomplete="off" placeholder="whole offer only" value="' + esc(st.form.min) + '"></label></div>' +
          '<p class="tp-note">With a smallest part, others can take any amount from it up to the whole offer; what is left stays on offer at your price.</p>' : "</div>") +
          lifeHTML() +
          '<p class="tp-note" id="tp-total"></p><button class="button secondary" type="button" data-act="post"' + (st.busy ? " disabled" : "") + ">" + (st.side === "buy" ? "Post offer to buy " : "Post offer to sell ") + TK() + "</button>";
        if (lim && lim.open) h += '<p class="tp-note">While the DEX is new: at most ' + esc(fromUnits(lim.coin, dec(), 6)) + " " + st.coin + (xm() ? "" : " and " + esc(fromUnits(lim.xmz, 11, 0)) + " XMZ") + " per trade.</p>";
        // Our own offers only: a take of someone else's offer is listed apart (it cannot be cancelled
        // like an offer, and it must not hide the button that sends unused coin back)
        var open = (m.mine || []).filter(function (x) { return x.state === "open" && x.kind !== "take"; });
        var waiting = (m.mine || []).filter(function (x) { return x.state === "open" && x.kind === "take"; });
        if (waiting.length) h += "<h3>Waiting for the maker</h3>" + '<ul class="tp-offers">' + waiting.map(function (x) {
          return "<li><span>" + (x.side === "buy-xmz" ? "Sell " : "Buy ") + "<strong>" + esc(x.xmz) + " " + TK() + "</strong> for " + esc(x.coin) + " " + st.coin + "</span>" +
            '<button class="button secondary" type="button" data-act="stop-waiting" data-folder="' + esc(x.folder) + '" data-expires="' + esc(String(x.expiresAt || "")) + '">Stop waiting</button></li>';
        }).join("") + "</ul>";
        if (open.length) h += "<h3>Your open offers</h3>" + '<ul class="tp-offers">' + open.map(function (x) {
          return "<li><span>" + (x.side === "buy-xmz" ? "Buy " : "Sell ") + "<strong>" + esc(x.xmz) + " " + TK() + "</strong> for " + esc(x.coin) + " " + st.coin +
            (x.renew ? " · renews itself" : "") + "</span>" +
            (canRenew() ? '<button class="button secondary" type="button" data-act="renew" data-on="' + (x.renew ? "0" : "1") + '" data-folder="' + esc(x.folder) + '">' + (x.renew ? "Stop renewing" : "Keep open") + "</button>" : "") +
            '<button class="button secondary" type="button" data-act="cancel" data-folder="' + esc(x.folder) + '">Cancel</button></li>';
        }).join("") + "</ul>";
        else if (!appMode()) h += '<p class="tp-note">Paid in ' + st.coin + ' you no longer need? <button class="tp-link" type="button" data-act="return">Send it back to ' + own() + '</button></p>';
      }
      h += '<p class="tp-note"><button class="tp-link" type="button" data-act="disconnect">Disconnect this page</button></p>';
    }
    if (st.note) h += '<p class="tp-say' + (st.busy ? " tp-busy" : "") + '" role="status">' + esc(st.note) +
      (st.paying && chain() ? ' <a href="' + txLink(st.paying) + '" rel="noopener" target="_blank">See the payment</a>' : "") + "</p>";
    attention();
    if (st.error) h += '<p class="tp-err" role="alert">' + esc(st.error) + "</p>";
    // Keep what is being typed
    var active = document.activeElement && document.activeElement.id, pos = active && document.activeElement.selectionStart;
    box.innerHTML = h;
    if (active === "tp-xmz" || active === "tp-price" || active === "tp-min" || active === "tp-days" || (active && active.indexOf("tp-part-") === 0)) { var el = document.getElementById(active); if (el) { el.focus(); try { el.setSelectionRange(pos, pos); } catch (e) {} } }
    total();
  }
  function total() {
    var el = document.getElementById("tp-total");
    if (!el) return;
    var xmz = toUnits(st.form.xmz, PL()), price = toUnits(st.form.price, dec());
    el.textContent = xmz && price ? (st.side === "buy" ? "You pay " : "You receive ") + fromUnits(xmz * price / ONE(), dec(), 8) + " " + st.coin : "";
  }

  box.addEventListener("click", function (e) {
    var b = e.target.closest("[data-act]");
    if (!b) return;
    var act = b.getAttribute("data-act");
    if (act === "connect") connect();
    else if (act === "remote") remoteStart();
    else if (act === "remote-cancel") remoteCancel();
    else if (act === "disconnect") disconnect();
    else if (act === "side") { st.side = b.getAttribute("data-side"); st.error = ""; render(); }
    else if (act === "post") post();
    else if (act === "take") take(b.getAttribute("data-id"));
    else if (act === "cancel") cancel(b.getAttribute("data-folder"));
    else if (act === "stop-waiting") stopWaiting(b.getAttribute("data-folder"), Number(b.getAttribute("data-expires")) || 0);
    else if (act === "renew") {
      var on = b.getAttribute("data-on") === "1";
      api("/v1/renew", { folder: b.getAttribute("data-folder"), on: on }).then(function (r) {
        if (!r.ok) throw new Error("That could not be changed now.");
        say(on ? "This offer is kept open: your wallet posts it again before it expires, while it runs." : "This offer will now end when it expires.");
        return refresh();
      }).catch(fail);
    }
    else if (act === "return") giveBack();
    else if (act === "topup") topUp();
    else if (act === "abandon") api("/v1/abandon", {}).then(function (r) {
      if (r && r.ok) say("Trade cancelled. What you paid in is still in your trade account; you can send it back to " + own() + " below."); else fail(new Error("This trade can no longer be cancelled here: it has started."));
      return refresh();
    }).catch(fail);
    else if (act === "unlock") ask("/v1/unlock", {}, LOOK + ": it is asking for your trading password.");
    else if (act === "xmz-add") ask("/v1/xmz-add", wantedXmz(), dev("Look at your Monzero wallet: its Send page is open with your trading wallet filled in. Enter the amount and confirm there.",
      "Tap the Monzero notification on this phone: it opens your wallet's Send screen with your trading wallet filled in. Pick the wallet to pay from, enter the amount and confirm there.") +
      " New XMZ is ready to trade after about 20 minutes.");
    else if (act === "xmz-return") ask("/v1/xmz-return", {}, LOOK + ": confirm there to move your trading XMZ back to your main balance.");
    // Monero: the wallet shows its Monero trading address and opens Cake Wallet (or any Monero wallet) with it
    // filled in; sending out goes to an address typed in the wallet, never one from this page
    else if (act === "xmr-add") ask("/v1/xmr-add", wantedXmz(), "Tap the Monzero notification on this phone: it shows your Monero trading address and opens Cake Wallet with the address" +
      (wantedXmz().xmr ? " and " + wantedXmz().xmr + " XMR" : "") + " filled in. Confirm the payment in Cake Wallet. New XMR is ready to trade after about 20 minutes.");
    else if (act === "xmr-out") ask("/v1/xmr-out", {}, "Tap the Monzero notification on this phone: enter your Cake Wallet (or other Monero) address there to send your XMR to it.");
    else if (act === "dismiss") { st.dismissed = st.status.trade.tradeId; st.note = ""; render(); }
  });
  box.addEventListener("input", function (e) {
    if (e.target.id === "tp-xmz") st.form.xmz = e.target.value;
    if (e.target.id === "tp-price") st.form.price = e.target.value;
    if (e.target.id === "tp-min") st.form.min = e.target.value;
    if (e.target.id === "tp-renew") { st.form.renew = e.target.checked; return; }
    if (e.target.id === "tp-days") { st.form.days = e.target.value; render(); return; }
    if (e.target.id === "tp-life") { st.form.life = e.target.value; render(); return; }
    if (e.target.classList && e.target.classList.contains("tp-part")) st.parts[e.target.getAttribute("data-id")] = e.target.value;
    total();
  });
  document.addEventListener("monzero-dex-book", function (e) {
    var d = e.detail || {};
    var base = d.base === "XMR" ? "XMR" : "XMZ";
    if ((d.coin && d.coin !== st.coin) || base !== st.base) { st.coin = d.coin || st.coin; st.base = base; st.error = ""; st.note = ""; }
    st.listings = d.listings || [];
    loadLimits(); render();
  });
  if (window.ethereum && window.ethereum.on) window.ethereum.on("accountsChanged", function (a) { st.account = (a && a[0]) || ""; render(); });

  function tick() {
    if (st.remote && st.remote.state === "waiting") { var el = document.getElementById("tp-remote-state"); if (el) render(); }
    if (!document.hidden && st.link && !st.pairing) refresh();
  }
  st.timer = setInterval(tick, 4000);
  if (window.ethereum) eth("eth_accounts").then(function (a) { st.account = (a && a[0]) || ""; }).catch(function () {});
  loadLimits(); refresh();
})();
