// DEX stats: completed swaps and open offers for every pair, read from the open relays through
// /dex/relay.php (the same source as the DEX page). USD figures use /markets/api.php prices.
(function () {
  "use strict";
  const PAIRS = ["SOL/XMZ", "ETH/XMZ", "BNB/XMZ", "USDT/XMZ", "USDT-BSC/XMZ", "SOL/XMR", "BNB/XMR", "USDT/XMR", "USDT-BSC/XMR"];
  const ATOMS = { XMZ: 1e11, XMR: 1e12 };
  const DEC = { ETH: 18, BNB: 18, SOL: 9, USDT: 6, "USDT-BSC": 18 };
  const $ = (id) => document.getElementById(id);
  const get = (url) => fetch(url, { cache: "no-store" }).then((r) => (r.ok ? r.json() : null)).catch(() => null);
  const fmt = (n, d = 2) => n.toLocaleString("en", { maximumFractionDigits: d });
  const usdFmt = (n) => "$" + (n >= 1000 ? fmt(n, 0) : fmt(n, 2));
  const label = (p) => { const [coin, base] = p.split("/"); return `${base}/${coin.replace("USDT-BSC", "USDT (BSC)").replace(/^USDT$/, "USDT (Solana)")}`; };

  async function load() {
    const [coins, xmz] = await Promise.all([get("/markets/api.php?only=coins"), get("/markets/xmz.php")]);
    const usd = { USDT: 1, "USDT-BSC": 1 };
    (coins && coins.coins || []).forEach((c) => { usd[c.symbol] = c.usd; });
    const xmzUsd = xmz && Number(xmz.last || xmz.price || xmz.lastPrice) || null;
    if (xmzUsd) usd.XMZ = xmzUsd;
    const now = Date.now() / 1000;
    const rows = await Promise.all(PAIRS.map(async (pair) => {
      const [prints, listings] = await Promise.all([get("/dex/relay.php?what=prints&pair=" + encodeURIComponent(pair)), get("/dex/relay.php?what=listings&pair=" + encodeURIComponent(pair))]);
      const [coin, base] = pair.split("/");
      const swaps = (prints && prints.prints || []).map((p) => ({ at: p.at, base: Number(p.xmz) / ATOMS[base], coin: parseInt(String(p.value), 16) / Math.pow(10, DEC[coin] || 18) }));
      const offers = (listings && listings.listings || []).filter((l) => !(listings.stale || []).includes(l.listing && l.listing.id)).length;
      const usdOf = (s) => (usd[coin] ? s.coin * usd[coin] : 0);
      const in30 = swaps.filter((s) => now - s.at < 30 * 86400), in1 = swaps.filter((s) => now - s.at < 86400);
      return { pair, coin, base, swaps, offers, n30: in30.length, n1: in1.length, vol30: in30.reduce((a, s) => a + usdOf(s), 0),
        baseVol30: in30.reduce((a, s) => a + s.base, 0), last: swaps.reduce((a, s) => Math.max(a, s.at), 0), usdOf };
    }));
    const all = rows.flatMap((r) => r.swaps.map((s) => ({ ...s, pair: r.pair, base: s.base, baseCoin: r.base, usd: r.usdOf(s) })));
    const d30 = all.filter((s) => now - s.at < 30 * 86400);
    $("st-swaps").textContent = fmt(d30.length, 0);
    $("st-volume").textContent = usdFmt(d30.reduce((a, s) => a + s.usd, 0));
    $("st-xmz").textContent = fmt(d30.filter((s) => s.baseCoin === "XMZ").reduce((a, s) => a + s.base, 0), 0) + " XMZ";
    $("st-offers").textContent = fmt(rows.reduce((a, r) => a + r.offers, 0), 0);
    // Swaps per day, last 30 days
    const days = Array.from({ length: 30 }, (_, i) => ({ day: Math.floor(now / 86400) - 29 + i, n: 0, usd: 0 }));
    d30.forEach((s) => { const d = days.find((x) => x.day === Math.floor(s.at / 86400)); if (d) { d.n++; d.usd += s.usd; } });
    const max = Math.max(1, ...days.map((d) => d.usd));
    $("st-chart").replaceChildren(...days.map((d) => {
      const bar = document.createElement("span");
      bar.style.height = Math.max(2, Math.round((d.usd / max) * 100)) + "%";
      bar.title = `${new Date(d.day * 86400000).toISOString().slice(0, 10)}: ${d.n} swap${d.n === 1 ? "" : "s"}, ${usdFmt(d.usd)}`;
      if (!d.n) bar.className = "empty";
      return bar;
    }));
    const tbody = $("st-pairs");
    tbody.replaceChildren(...rows.sort((a, b) => b.vol30 - a.vol30).map((r) => {
      const tr = document.createElement("tr");
      const cells = [label(r.pair), fmt(r.n1, 0), fmt(r.n30, 0), r.vol30 ? usdFmt(r.vol30) : "–", fmt(r.offers, 0), r.last ? new Date(r.last * 1000).toLocaleDateString(undefined, { day: "numeric", month: "short" }) : "–"];
      cells.forEach((c, i) => { const td = document.createElement(i ? "td" : "th"); if (!i) td.scope = "row"; td.textContent = c; tr.append(td); });
      return tr;
    }));
    $("st-updated").textContent = "Updated " + new Date().toLocaleTimeString(undefined, { hour: "2-digit", minute: "2-digit" }) + " from the open DEX relays.";
  }
  load();
  setInterval(load, 60000);
})();
